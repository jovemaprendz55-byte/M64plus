#include "n64/machine.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace m64plus::n64 {

N64Machine::N64Machine() { reset(); }

bool N64Machine::bootCartridgeIpl3Hle() noexcept {
    constexpr std::size_t kIpl3ProbeSize = 0x1000U;
    constexpr std::size_t kBootCodeOffset = 0x1000U;
    constexpr std::size_t kBootCodeMaxSize = 0x100000U;
    constexpr std::uint64_t kBootStatus = 0x34000000ULL;
    constexpr std::uint32_t kKseg0Base = 0x80000000U;
    constexpr std::uint32_t kKseg1Base = 0xA0000000U;

    const std::size_t romSize = bus_.cartridgeSize();
    if (romSize < kBootCodeOffset + 4U) return false;

    // Read the IPL3 bytes only to identify the CIC variant. They are never
    // copied to SP DMEM and are never executed by the CPU.
    std::vector<std::uint8_t> ipl3Probe;
    std::vector<std::uint8_t> bootCode;
    try {
        ipl3Probe.resize(std::min(kIpl3ProbeSize, romSize));
        const std::size_t availableBootCode = romSize - kBootCodeOffset;
        bootCode.resize(std::min(kBootCodeMaxSize, availableBootCode));
    } catch (...) {
        return false;
    }

    for (std::size_t i = 0; i < ipl3Probe.size(); ++i) {
        if (!bus_.read8(Bus::kCartridgeBase + static_cast<std::uint32_t>(i),
                        ipl3Probe[i])) return false;
    }

    std::uint32_t entryPoint = 0;
    for (unsigned i = 0; i < 4U; ++i) {
        std::uint8_t byte = 0;
        if (!bus_.read8(Bus::kCartridgeBase + 8U + i, byte)) return false;
        entryPoint = (entryPoint << 8U) | byte;
    }
    if ((entryPoint & 3U) != 0U) return false;

    const CicInfo cicInfo = detectCicFromIpl3(ipl3Probe.data(), ipl3Probe.size());
    const TvType tvType = detectTvType(ipl3Probe.size() > 0x3EU
        ? ipl3Probe[0x3EU] : 0U);

    // CIC-6103 and CIC-6106 IPL3 variants adjust the header boot address
    // before transferring control. Preserve that hardware-visible result.
    if (cicInfo.type == CicType::X103) entryPoint -= 0x00100000U;
    else if (cicInfo.type == CicType::X106) entryPoint -= 0x00200000U;

    const std::uint32_t segment = entryPoint & 0xE0000000U;
    if (segment != kKseg0Base && segment != kKseg1Base) return false;
    const std::uint32_t physicalEntry = entryPoint & 0x1FFFFFFFU;
    if (physicalEntry >= Bus::kRdramBase + 0x00800000U ||
        bootCode.size() > 0x00800000U - physicalEntry) return false;

    for (std::size_t i = 0; i < bootCode.size(); ++i) {
        if (!bus_.read8(Bus::kCartridgeBase +
                            static_cast<std::uint32_t>(kBootCodeOffset + i),
                        bootCode[i])) return false;
    }

    reset();

    // HLE IPL3 work: load the cartridge's first boot segment into RDRAM.
    // A short ROM leaves the remainder zeroed by reset(), matching zero-filled
    // cartridge reads without copying or executing the ROM's IPL3 instructions.
    for (std::size_t i = 0; i < bootCode.size(); ++i) {
        if (!bus_.write8(physicalEntry + static_cast<std::uint32_t>(i),
                         bootCode[i])) return false;
    }

    const auto writeBootWord = [this](std::uint32_t address,
                                      std::uint32_t value) noexcept {
        return bus_.write32(address, value);
    };
    const std::uint32_t romBase = 0xB0000000U;
    if (!writeBootWord(0x00000300U, static_cast<std::uint32_t>(tvType)) ||
        !writeBootWord(0x00000304U, 0U) ||
        !writeBootWord(0x00000308U, romBase) ||
        !writeBootWord(0x0000030CU, 0U) ||
        !writeBootWord(0x00000310U, cicInfo.osCicId) ||
        !writeBootWord(0x00000314U, 0U) ||
        !writeBootWord(0x00000318U, static_cast<std::uint32_t>(Bus::kRdramBase + 0x00800000U)) ||
        !writeBootWord(0x000003F0U, static_cast<std::uint32_t>(Bus::kRdramBase + 0x00800000U)))
        return false;

    const std::uint64_t cpuEntry = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(entryPoint)));
    cpu_.reset(cpuEntry);
    cpu_.setTlbEnabled(false);
    if (!cpu_.setCp0Register(Cp0::kConfig, 0x0006E463ULL)) return false;
    if (!cpu_.setCp0Register(Cp0::kStatus, kBootStatus)) return false;
    cpu_.setRegister(29U, 0xFFFFFFFFA4001FF0ULL);
    cpu_.setRegister(20U, static_cast<std::uint64_t>(tvType));
    cpu_.setRegister(22U, cicInfo.seed);
    return true;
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
