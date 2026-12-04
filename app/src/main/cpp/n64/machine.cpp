#include "n64/machine.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace m64plus::n64 {

N64Machine::N64Machine() { reset(); }

bool N64Machine::bootCartridgeIpl3Hle() noexcept {
    constexpr std::size_t kBootBlockSize = 0x1000U;
    constexpr std::uint64_t kBootStatus = 0x34000000ULL;

    // IPL3 occupies ROM offsets 0x40..0xFFF. Do not copy the game payload,
    // initialize final OS boot parameters, or jump to the cartridge entry point:
    // those are responsibilities of the IPL3 that we are about to execute.
    if (bus_.cartridgeSize() < kBootBlockSize) return false;

    std::vector<std::uint8_t> bootBlock;
    try {
        bootBlock.resize(kBootBlockSize);
    } catch (...) {
        return false;
    }
    for (std::size_t i = 0; i < bootBlock.size(); ++i) {
        if (!bus_.read8(Bus::kCartridgeBase + static_cast<std::uint32_t>(i),
                        bootBlock[i])) return false;
    }

    const CicInfo cicInfo = detectCicFromIpl3(bootBlock.data(), bootBlock.size());
    const TvType tvType = detectTvType(bootBlock[0x3EU]);

    // HLE replaces the internal PIF boot ROM handoff. The inserted cartridge
    // remains present across reset; only its first 4 KiB are staged in SP DMEM.
    reset();
    for (std::uint32_t i = 0; i < kBootBlockSize; ++i) {
        if (!bus_.write8(Bus::kSpDmemBase + i, bootBlock[i])) return false;
    }

    // The VR4300 fetches the real IPL3 at A4000040 through the SP DMEM bus map.
    // Keep the boot arguments consistent with the IPL2-to-IPL3 handoff profile.
    const std::uint64_t bootPc = 0xFFFFFFFFA4000040ULL;
    cpu_.reset(bootPc);
    cpu_.setTlbEnabled(true);
    cpu_.setRegister(11U, bootPc);                  // t3: IPL3 entry
    cpu_.setRegister(19U, 0U);                      // s3: cartridge ROM
    cpu_.setRegister(20U, static_cast<std::uint64_t>(tvType)); // s4: TV type
    cpu_.setRegister(21U, 0U);                      // s5: cold reset
    cpu_.setRegister(22U, cicInfo.seed);            // s6: CIC seed
    cpu_.setRegister(23U, 0U);                      // s7: IPL2 version
    cpu_.setRegister(29U, 0xFFFFFFFFA4001FF0ULL);   // sp: SP DMEM stack
    // IPL2 configures the VR4300 cache algorithm before handing control to IPL3.
    if (!cpu_.setCp0Register(Cp0::kConfig, 0x0006E463ULL)) return false;
    return cpu_.setCp0Register(Cp0::kStatus, kBootStatus);
}

bool N64Machine::bootCartridgeHle() noexcept {
    constexpr std::uint32_t kRomPayloadOffset = 0x1000U;
    constexpr std::size_t kMaxBootPayload = 0x100000U;
    constexpr std::uint32_t kBootDmemBase = Bus::kSpDmemBase;
    constexpr std::uint64_t kBootStatus = 0x34000000ULL;

    if (bus_.cartridgeSize() < kRomPayloadOffset + 4U) return false;
    std::uint32_t entryPoint = 0;
    if (!bus_.read32(Bus::kCartridgeBase + 8U, entryPoint)) return false;
    if (entryPoint < 0x80000000U || entryPoint >= 0xA0000000U ||
        (entryPoint & 3U) != 0U) return false;

    const std::size_t available = bus_.cartridgeSize() - kRomPayloadOffset;
    const std::size_t payloadSize = std::min(available, kMaxBootPayload);
    const std::uint32_t physicalEntry = entryPoint & 0x1FFFFFFFU;
    if (payloadSize == 0U ||
        static_cast<std::uint64_t>(physicalEntry) + payloadSize > Rdram::kSize)
        return false;

    // Read the canonical ROM header + IPL3 before booting. Bus normalizes
    // .z64/.v64/.n64 inputs to big-endian bytes.
    std::vector<std::uint8_t> bootRom;
    try {
        bootRom.resize(0x1000U);
    } catch (...) {
        return false;
    }
    for (std::size_t i = 0; i < bootRom.size(); ++i) {
        if (!bus_.read8(Bus::kCartridgeBase + static_cast<std::uint32_t>(i),
                        bootRom[i])) return false;
    }
    const CicInfo cicInfo = detectCicFromIpl3(bootRom.data(), bootRom.size());
    const TvType tvType = detectTvType(bootRom[0x3EU]);

    // Reset hardware state while preserving the inserted cartridge.
    reset();

    // HLE the PIF/IPL2 handoff: make the cartridge header and IPL3 visible in DMEM.
    for (std::uint32_t i = 0; i < kRomPayloadOffset; ++i) {
        std::uint8_t byte = 0;
        if (!bus_.read8(Bus::kCartridgeBase + i, byte) ||
            !bus_.write8(kBootDmemBase + i, byte)) return false;
    }

    // HLE the common IPL3 action: copy up to 1 MiB from ROM offset 0x1000
    // to the entry point specified by the cartridge header.
    for (std::size_t i = 0; i < payloadSize; ++i) {
        std::uint8_t byte = 0;
        if (!bus_.read8(Bus::kCartridgeBase + kRomPayloadOffset +
                        static_cast<std::uint32_t>(i), byte) ||
            !bus_.rdram().write8(physicalEntry + static_cast<std::uint32_t>(i), byte))
            return false;
    }

    // Common NTSC, cartridge, cold-reset, CIC-6102-compatible boot parameters.
    const auto writeBootWord = [this](std::uint32_t address, std::uint32_t value) {
        return bus_.rdram().write32(address, value);
    };
    if (!writeBootWord(0x300U, static_cast<std::uint32_t>(tvType)) || // osTvType
        !writeBootWord(0x304U, 0U) ||       // osRomType: cartridge
        !writeBootWord(0x308U, 0xB0000000U) || // osRomBase
        !writeBootWord(0x30CU, 0U) ||       // osResetType: cold
        !writeBootWord(0x310U, cicInfo.osCicId) || // detected CIC ID; CIC-6102 fallback if unknown
        !writeBootWord(0x314U, 0U) ||       // IPL2 version
        !writeBootWord(0x318U, static_cast<std::uint32_t>(Rdram::kSize)))
        return false;

    const std::uint64_t canonicalEntry = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(entryPoint)));
    cpu_.reset(canonicalEntry);
    // Real R4300 mapped segments use the software-managed TLB after boot.
    // Keep KSEG0/KSEG1 direct-mapped; KUSEG must not silently alias RDRAM.
    cpu_.setTlbEnabled(true);
    cpu_.setRegister(11U, 0xFFFFFFFFA4000040ULL); // t3: IPL3/DMEM handoff address
    cpu_.setRegister(19U, 0U);                    // s3: cartridge ROM type
    cpu_.setRegister(20U, static_cast<std::uint64_t>(tvType)); // s4: detected TV type
    cpu_.setRegister(21U, 0U);                    // s5: cold reset
    cpu_.setRegister(22U, cicInfo.seed);          // s6: detected CIC seed or 6102 fallback
    cpu_.setRegister(23U, 0U);                    // s7: IPL2 version
    cpu_.setRegister(29U, 0xFFFFFFFFA4001FF0ULL); // sp: boot stack in DMEM
    return cpu_.setCp0Register(Cp0::kStatus, kBootStatus);
}

void N64Machine::reset() noexcept {
    bus_.reset();
    cpu_.reset();
    rsp_.reset();
    rdp_ = RdpSyncState{};
    eventScheduler_.reset();
}

void N64Machine::requestNmi() noexcept {
    cpu_.requestNmi();
}

bool N64Machine::stepCpu() noexcept {
    const bool result = cpu_.step(bus_);
    bus_.advanceViCountTicks(1U);
    return result;
}

bool N64Machine::resumeTlbRefillHandler() noexcept {
    return cpu_.resumeTlbRefillHandler();
}

std::size_t N64Machine::runCpuInstructions(std::size_t instructionBudget) noexcept {
    std::size_t executed = 0;
    std::size_t hostSteps = 0;
    while (hostSteps < instructionBudget) {
        ++hostSteps;
        const std::uint64_t countBefore = cpu_.instructionsExecuted();
        if (!stepCpu()) break;
        if (cpu_.instructionsExecuted() != countBefore) ++executed;
    }
    return executed;
}

bool N64Machine::stepRsp() noexcept {
    if (bus_.spHalted()) return false;
    if (rsp_.pc() != bus_.spProgramCounter()) {
        rsp_.setPc(bus_.spProgramCounter());
    } else if (rsp_.halted()) {
        // A fault is latched until software changes SP_PC or resets the RSP.
        // A normal BREAK may start a new task after software clears SP HALT.
        if (rsp_.faulted()) return false;
        rsp_.setPc(bus_.spProgramCounter());
    }

    std::uint32_t instruction = 0;
    if (!bus_.read32(Bus::kSpImemBase + rsp_.pc(), instruction)) return false;

    const bool executed = rsp_.step(bus_);
    if (executed) bus_.setSpProgramCounter(rsp_.pc());
    if (executed && rsp_.halted() &&
        (instruction >> 26U) == 0U && (instruction & 0x3FU) == 0x0DU) {
        bus_.signalSpBreak();
    }
    return executed;
}

std::size_t N64Machine::runRsp(std::size_t instructionBudget) noexcept {
    std::size_t executed = 0;
    while (executed < instructionBudget && stepRsp()) ++executed;
    return executed;
}

std::size_t N64Machine::runRdp(std::size_t commandBudget) noexcept {
    std::size_t consumed = 0;
    while (consumed < commandBudget) {
        const RdpProcessResult result = RdpCommandProcessor::processNext(bus_, rdp_);
        if (result == RdpProcessResult::NoCommand) break;
        ++consumed;
    }
    return consumed;
}

Bus& N64Machine::bus() noexcept { return bus_; }
const Bus& N64Machine::bus() const noexcept { return bus_; }
MipsCpu& N64Machine::cpu() noexcept { return cpu_; }
const MipsCpu& N64Machine::cpu() const noexcept { return cpu_; }
RspCpu& N64Machine::rsp() noexcept { return rsp_; }
const RspCpu& N64Machine::rsp() const noexcept { return rsp_; }
RdpSyncState& N64Machine::rdp() noexcept { return rdp_; }
const RdpSyncState& N64Machine::rdp() const noexcept { return rdp_; }
EventScheduler& N64Machine::eventScheduler() noexcept { return eventScheduler_; }
const EventScheduler& N64Machine::eventScheduler() const noexcept { return eventScheduler_; }

} // namespace m64plus::n64
