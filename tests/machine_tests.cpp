#include "n64/machine.h"
#include "n64/event_scheduler.h"
#include "n64/n64_clock.h"
#include "n64/cic.h"
#include "n64/cp0.h"
#include "n64/tlb.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

using m64plus::n64::Bus;
using m64plus::n64::N64Machine;

namespace {
void require(bool condition, const char* message);

void testCicDetectionUsesCanonicalBigEndianIpl3Words() {
    std::vector<std::uint8_t> rom(0x1000U, 0U);
    // Distribute the known CIC-X101 IPL3 word sum across big-endian words.
    std::uint64_t remaining = 0x000000D0027FDF31ULL;
    for (std::size_t i = 0; i < 0xFC0U / 4U && remaining != 0U; ++i) {
        const std::uint32_t word = remaining > 0xFFFFFFFFULL
            ? 0xFFFFFFFFU : static_cast<std::uint32_t>(remaining);
        remaining -= word;
        const std::size_t offset = 0x40U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(word >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(word >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(word >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(word);
    }
    require(remaining == 0U, "CIC-X101 checksum fits in IPL3");
    const auto cic = m64plus::n64::detectCicFromIpl3(rom.data(), rom.size());
    require(cic.recognized &&
                cic.type == m64plus::n64::CicType::X101 &&
                cic.seed == 0x3FU && cic.osCicId == 0x00023F3FU,
            "CIC detector returns the encoded CIC-6101 OS identifier");
}

void testCicDetectionRejectsIncompleteIpl3() {
    std::array<std::uint8_t, 0xFFFU> rom{};
    const auto cic = m64plus::n64::detectCicFromIpl3(rom.data(), rom.size());
    require(!cic.recognized && cic.type == m64plus::n64::CicType::Unknown,
            "CIC detector rejects incomplete IPL3 data");
}

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}


void testTlbFaultsPreservePhysicalOutputAndRejectUnsupportedMasks() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;
    Tlb tlb;
    constexpr std::uint32_t sentinel = 0xDEADBEEFU;
    std::uint32_t physical = sentinel;

    require(!tlb.writeEntry(0U, 0x00400000U, 0x12U, 0x100U, 0x101U,
                            true, true, true, true, false, 0x00002000U),
            "reject unsupported non-architectural PageMask values");
    require(tlb.writeEntry(0U, 0x00400000U, 0x12U, 0x100U, 0x101U,
                           true, false, true, false, false),
            "install valid-even and invalid-odd TLB pair");

    require(tlb.translate(0x00800000U, 0x12U, false, physical) ==
                TlbResult::Miss && physical == sentinel,
            "TLB miss leaves caller physical-address output unchanged");
    require(tlb.translate(0x00401000U, 0x12U, false, physical) ==
                TlbResult::Invalid && physical == sentinel,
            "invalid TLB page leaves caller physical-address output unchanged");

    require(tlb.writeEntry(1U, 0x00600000U, 0x12U, 0x110U, 0x111U,
                           true, true, true, false, false),
            "install clean odd page for store-permission check");
    require(tlb.translate(0x00601000U, 0x12U, true, physical) ==
                TlbResult::Modified && physical == sentinel,
            "modified TLB fault leaves caller physical-address output unchanged");

    require(tlb.translate(0x00400000U, 0x13U, false, physical) ==
                TlbResult::Miss && physical == sentinel,
            "ASID mismatch leaves caller physical-address output unchanged");
}

void testTlbPreservesEveryEntryLoCacheAttribute() {
    using m64plus::n64::Tlb;
    Tlb tlb;
    for (std::uint8_t evenCache = 0; evenCache < 8U; ++evenCache) {
        const std::uint8_t oddCache = static_cast<std::uint8_t>(7U - evenCache);
        require(tlb.writeEntryWithGlobalBits(
                    0U, 0x00400000U, 0x12U, 0x123U, 0x124U,
                    true, true, true, true, false, false, 0U, false,
                    evenCache, oddCache),
                "write TLB entry with independent cache attributes");
        m64plus::n64::TlbEntryData entry{};
        require(tlb.readEntry(0U, entry),
                "read TLB entry with independent cache attributes");
        require(entry.evenCache == evenCache && entry.oddCache == oddCache,
                "TLB preserves all three C bits independently for even and odd pages");
    }
}

void testCp0ExceptionWhileErrorLevelSetPreservesErrorEpc() {
    using m64plus::n64::Cp0;
    using m64plus::n64::ExceptionCode;

    Cp0 cp0;
    constexpr std::uint64_t errorReturnAddress = 0xFFFFFFFFBFC00000ULL;
    constexpr std::uint64_t exceptionPc = 0xFFFFFFFF80001234ULL;
    require(cp0.write(Cp0::kStatus, Cp0::kStatusErl),
            "set ERL before a general exception");
    require(cp0.write(Cp0::kErrorEpc, errorReturnAddress),
            "seed ErrorEPC before a general exception");

    const auto vector = cp0.raiseException(ExceptionCode::Syscall, exceptionPc,
                                           false, 0U, false);
    require(vector == 0xFFFFFFFF80000180ULL,
            "general exception while ERL is set uses the normal exception vector");
    require(cp0.read(Cp0::kEpc) == exceptionPc,
            "general exception records EPC when EXL was clear even if ERL was set");
    require(cp0.read(Cp0::kErrorEpc) == errorReturnAddress,
            "general exception preserves the separate ErrorEPC register");
    const std::uint64_t status = cp0.read(Cp0::kStatus);
    require((status & Cp0::kStatusExl) != 0U &&
                (status & Cp0::kStatusErl) != 0U,
            "general exception sets EXL without clearing the existing ERL state");
}

void testCp0TlbRefillVectorsRespectBevAndExceptionLevel() {
    using m64plus::n64::Cp0;
    using m64plus::n64::ExceptionCode;

    Cp0 cp0;
    require(cp0.write(Cp0::kStatus, Cp0::kStatusBev),
            "enable BEV before TLB refill exception");
    auto vector = cp0.raiseException(ExceptionCode::TlbLoad, 0xFFFFFFFF80001000ULL,
                                     false, 0x0000000000401000ULL, true);
    require(vector == 0xFFFFFFFFBFC00200ULL,
            "TLB refill with BEV set uses the bootstrap refill vector");

    cp0.reset();
    vector = cp0.raiseException(ExceptionCode::TlbStore, 0xFFFFFFFF80002000ULL,
                                false, 0x0000000000402000ULL, true);
    require(vector == 0xFFFFFFFF80000000ULL,
            "TLB refill with BEV clear uses the normal refill vector");

    cp0.reset();
    cp0.write(Cp0::kStatus, Cp0::kStatusBev);
    vector = cp0.raiseException(ExceptionCode::TlbModification, 0xFFFFFFFF80003000ULL,
                                false, 0x0000000000403000ULL, true);
    require(vector == 0xFFFFFFFFBFC00380ULL,
            "TLB modification uses the general bootstrap exception vector");

    cp0.reset();
    cp0.write(Cp0::kStatus, Cp0::kStatusExl);
    vector = cp0.raiseException(ExceptionCode::TlbLoad, 0xFFFFFFFF80004000ULL,
                                false, 0x0000000000404000ULL, true);
    require(vector == 0xFFFFFFFF80000180ULL,
            "nested TLB refill while EXL is set uses the general exception vector");

    cp0.reset();
    constexpr std::uint64_t errorReturnAddress = 0xFFFFFFFFBFC01000ULL;
    constexpr std::uint64_t tlbFaultAddress = 0x0000000000405000ULL;
    cp0.write(Cp0::kStatus, Cp0::kStatusErl);
    cp0.write(Cp0::kErrorEpc, errorReturnAddress);
    vector = cp0.raiseException(ExceptionCode::TlbLoad, 0xFFFFFFFF80005000ULL,
                                false, tlbFaultAddress, true);
    require(vector == 0xFFFFFFFF80000000ULL,
            "TLB refill while ERL is set uses the refill vector when EXL was clear");
    require(cp0.read(Cp0::kEpc) == 0xFFFFFFFF80005000ULL &&
                cp0.read(Cp0::kErrorEpc) == errorReturnAddress,
            "TLB refill while ERL is set records EPC without changing ErrorEPC");
    require(cp0.read(Cp0::kBadVAddr) == tlbFaultAddress,
            "TLB refill while ERL is set records BadVAddr");
    require((cp0.read(Cp0::kStatus) & (Cp0::kStatusExl | Cp0::kStatusErl)) ==
                (Cp0::kStatusExl | Cp0::kStatusErl),
            "TLB refill while ERL is set enters EXL and preserves ERL");

    cp0.reset();
    constexpr std::uint64_t modificationFaultAddress = 0x0000000000605000ULL;
    cp0.write(Cp0::kStatus, Cp0::kStatusErl);
    cp0.write(Cp0::kErrorEpc, errorReturnAddress);
    vector = cp0.raiseException(ExceptionCode::TlbModification,
                                0xFFFFFFFF80006000ULL, false,
                                modificationFaultAddress, true);
    require(vector == 0xFFFFFFFF80000180ULL,
            "TLB modification while ERL is set uses the general exception vector");
    require(cp0.read(Cp0::kEpc) == 0xFFFFFFFF80006000ULL &&
                cp0.read(Cp0::kErrorEpc) == errorReturnAddress,
            "TLB modification while ERL is set records EPC and preserves ErrorEPC");
    require(cp0.read(Cp0::kBadVAddr) == modificationFaultAddress,
            "TLB modification while ERL is set records BadVAddr");

    cp0.reset();
    constexpr std::uint64_t firstExceptionPc = 0xFFFFFFFF80007000ULL;
    constexpr std::uint64_t nestedFaultPc = 0xFFFFFFFF80008000ULL;
    constexpr std::uint64_t nestedFaultAddress = 0x0000000000705000ULL;
    cp0.write(Cp0::kStatus, Cp0::kStatusBev);
    cp0.raiseException(ExceptionCode::Syscall, firstExceptionPc, true);
    require(cp0.read(Cp0::kEpc) == firstExceptionPc - 4U &&
                (cp0.read(Cp0::kCause) & (1ULL << 31U)) != 0U,
            "initial delay-slot exception establishes EPC and Cause.BD");
    vector = cp0.raiseException(ExceptionCode::TlbModification, nestedFaultPc,
                                true, nestedFaultAddress, true);
    require(vector == 0xFFFFFFFFBFC00380ULL,
            "nested TLB modification with BEV set uses the general bootstrap vector");
    require(cp0.read(Cp0::kEpc) == firstExceptionPc - 4U &&
                (cp0.read(Cp0::kCause) & (1ULL << 31U)) != 0U,
            "nested TLB modification preserves the original EPC and delay-slot flag");
    require(cp0.read(Cp0::kBadVAddr) == nestedFaultAddress &&
                ((cp0.read(Cp0::kCause) >> 2U) & 0x1FULL) ==
                    static_cast<std::uint64_t>(ExceptionCode::TlbModification),
            "nested TLB modification updates BadVAddr and the exception code");
}


void testCp0ExtendedTlbRefillVectorsPreserveRegionAndFaultContext() {
    using m64plus::n64::Cp0;
    using m64plus::n64::ExceptionCode;

    Cp0 cp0;
    constexpr std::uint64_t faultAddress = 0xC000001234567000ULL;
    constexpr std::uint64_t exceptionPc = 0xFFFFFFFF80001234ULL;
    constexpr std::uint64_t initialAsid = 0x5AULL;

    require(cp0.write(Cp0::kEntryHi, initialAsid),
            "seed ASID before extended TLB refill");
    const auto normalVector = cp0.raiseException(
        ExceptionCode::TlbLoad, exceptionPc, false, faultAddress, true, true);
    require(normalVector == 0xFFFFFFFF80000080ULL,
            "64-bit XTLB refill uses the normal refill vector plus 0x80");
    require(cp0.read(Cp0::kBadVAddr) == faultAddress,
            "XTLB refill records the complete 64-bit BadVAddr");
    require(cp0.read(Cp0::kEntryHi) ==
                ((faultAddress & 0xC00000FFFFFFE000ULL) | initialAsid),
            "XTLB refill copies region and full VPN2 into EntryHi while preserving ASID");
    require((cp0.read(Cp0::kXContext) & 0x180000000ULL) ==
                (faultAddress & 0xC000000000000000ULL) >> 31U,
            "XTLB refill copies the virtual region into XContext.R");

    cp0.reset();
    require(cp0.write(Cp0::kStatus, Cp0::kStatusBev),
            "enable BEV before bootstrap XTLB refill");
    const auto bootstrapVector = cp0.raiseException(
        ExceptionCode::TlbStore, exceptionPc, false, faultAddress, true, true);
    require(bootstrapVector == 0xFFFFFFFFBFC00280ULL,
            "64-bit XTLB refill uses the bootstrap refill vector plus 0x80");

    cp0.reset();
    require(cp0.write(Cp0::kStatus, Cp0::kStatusExl),
            "enter EXL before nested XTLB refill");
    const auto nestedVector = cp0.raiseException(
        ExceptionCode::TlbLoad, exceptionPc, false, faultAddress, true, true);
    require(nestedVector == 0xFFFFFFFF80000180ULL,
            "nested XTLB miss uses the general exception vector without refill offset");
}

void testCp0TlbExceptionEntryHiPreservesVpn2Bits16To13() {
    using m64plus::n64::Cp0;
    using m64plus::n64::ExceptionCode;
    Cp0 cp0;
    constexpr std::uint64_t badAddress = 0x000000007F0B37C0ULL;
    constexpr std::uint64_t initialAsid = 0x5AULL;
    require(cp0.write(Cp0::kEntryHi, initialAsid),
            "seed ASID before TLB exception updates EntryHi");
    cp0.raiseException(ExceptionCode::TlbLoad, 0xFFFFFFFF80000000ULL,
                       false, badAddress, true);
    require(cp0.read(Cp0::kEntryHi) == 0x000000007F0B205AULL,
            "TLB exception preserves complete VPN2 including bits 16:13 and ASID");
}

void testCp0EntryHiPreservesCompleteVpn2Field() {
    using m64plus::n64::Cp0;
    Cp0 cp0;
    constexpr std::uint64_t input = 0xC00000123456FFFFULL;
    constexpr std::uint64_t expected = 0xC00000123456E0FFULL;
    require(cp0.write(Cp0::kEntryHi, input),
            "write EntryHi with region, all VPN2 bits, reserved bits and ASID");
    require(cp0.read(Cp0::kEntryHi) == expected,
            "EntryHi preserves VPN2 bits 16:13 while clearing reserved bits 12:8");
}

void testCp0ConfigLocksEarlyFieldsAfterFirstStore() {
    using m64plus::n64::Cp0;
    Cp0 cp0;
    constexpr std::uint64_t earlyMask = (0xFULL << 24U) | (1ULL << 15U);
    constexpr std::uint64_t alwaysMask = (1ULL << 3U) | 0x7ULL;
    const std::uint64_t resetConfig = cp0.read(16U);

    require(cp0.write(16U, ~0ULL), "write Config before the first store");
    const std::uint64_t initializedConfig = cp0.read(16U);
    require((initializedConfig & earlyMask) == earlyMask,
            "Config early-initialization fields are writable before the first store");
    require((initializedConfig & alwaysMask) == alwaysMask,
            "Config CU and K0 fields remain writable during initialization");
    require((initializedConfig & ~(earlyMask | alwaysMask)) ==
                (resetConfig & ~(earlyMask | alwaysMask)),
            "Config implementation-defined and fixed fields ignore software writes");

    cp0.markStoreExecuted();
    require(cp0.write(16U, 0ULL), "write Config after the first store");
    const std::uint64_t lockedConfig = cp0.read(16U);
    require((lockedConfig & earlyMask) == (initializedConfig & earlyMask),
            "Config early fields remain locked after the first store");
    require((lockedConfig & alwaysMask) == 0ULL,
            "Config CU and K0 remain writable after the first store");
}

void testCp0WatchLoReadWriteMatchingAndExlDeferral() {
    using m64plus::n64::Cp0;
    Cp0 cp0;
    constexpr std::uint64_t watchedAddress = 0x12345000ULL;
    require(cp0.write(Cp0::kWatchLo, watchedAddress | 0x3ULL),
            "program WatchLo address with read and write enables");
    require(cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress | 7ULL), false),
            "WatchLo read match compares the aligned eight-byte physical granule");
    require(cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress | 3ULL), true),
            "WatchLo write match uses the write-enable bit");
    require(!cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress + 8ULL), false),
            "WatchLo does not match a different eight-byte granule");

    require(cp0.write(Cp0::kWatchLo, watchedAddress | 0x2ULL),
            "disable WatchLo write matching while retaining read matching");
    require(cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress), false),
            "WatchLo read matching remains enabled independently");
    require(!cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress), true),
            "WatchLo write matching is disabled when W is clear");

    require(cp0.write(Cp0::kStatus, Cp0::kStatusExl),
            "enter EXL before checking Watch deferral");
    require(!cp0.watchMatches(static_cast<std::uint32_t>(watchedAddress), false),
            "WatchLo matching is deferred while EXL is set");
}

void testCp0EffectivePrivilegeControls64BitMode() {
    using m64plus::n64::Cp0;
    Cp0 cp0;

    require(!cp0.supports64BitMode(),
            "reset Kernel mode starts with 64-bit mode disabled when KX is clear");
    require(cp0.write(Cp0::kStatus, Cp0::kStatusKx),
            "enable 64-bit mode for Kernel privilege");
    require(cp0.kernelMode() && cp0.supports64BitMode(),
            "Kernel mode uses KX to enable 64-bit operations");

    require(cp0.write(Cp0::kStatus, (1ULL << 3U) | Cp0::kStatusSx),
            "select Supervisor privilege and enable SX");
    require(cp0.supervisorMode() && cp0.supports64BitMode(),
            "Supervisor mode uses SX to enable 64-bit operations");
    require(cp0.write(Cp0::kStatus, 1ULL << 3U),
            "clear SX while remaining in Supervisor privilege");
    require(!cp0.supports64BitMode(),
            "Supervisor mode remains 32-bit when SX is clear");

    require(cp0.write(Cp0::kStatus, (2ULL << 3U) | Cp0::kStatusUx),
            "select User privilege and enable UX");
    require(!cp0.kernelMode() && !cp0.supervisorMode() &&
            cp0.supports64BitMode(),
            "User mode uses UX to enable 64-bit operations");
    require(cp0.write(Cp0::kStatus, 2ULL << 3U),
            "clear UX while remaining in User privilege");
    require(!cp0.supports64BitMode(),
            "User mode remains 32-bit when UX is clear");

    require(cp0.write(Cp0::kStatus, (2ULL << 3U) | Cp0::kStatusUx |
                                      Cp0::kStatusExl),
            "set EXL while saved KSU selects User mode");
    require(cp0.kernelMode() && !cp0.supports64BitMode(),
            "EXL overrides User privilege and uses Kernel KX, not UX");
    require(cp0.write(Cp0::kStatus, (2ULL << 3U) | Cp0::kStatusKx |
                                      Cp0::kStatusErl),
            "set ERL while saved KSU selects User mode");
    require(cp0.kernelMode() && cp0.supports64BitMode(),
            "ERL overrides User privilege and uses Kernel KX");

    require(cp0.write(Cp0::kStatus, (3ULL << 3U) | Cp0::kStatusKx |
                                      Cp0::kStatusSx | Cp0::kStatusUx),
            "select reserved KSU encoding with all mode-enable bits set");
    require(!cp0.kernelMode() && !cp0.supervisorMode() &&
            !cp0.supports64BitMode(),
            "reserved KSU encoding does not grant a valid 64-bit mode");
}

void testCpuMips3InstructionModeRestrictions() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t daddi = 0x61090001U; // DADDI t1,t0,1
    require(bus.write32(0U, daddi), "write DADDI mode-check instruction");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, 0x123456789ABCDEF0ULL);
    require(machine.stepCpu(), "32-bit Kernel mode executes MIPS III DADDI");
    require(!cpu.hasLastException() &&
            cpu.reg(9U) == 0x123456789ABCDEF1ULL,
            "Kernel mode permits MIPS III instructions even when KX is clear");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
            "select 32-bit Supervisor mode with SX clear");
    require(machine.stepCpu(), "32-bit Supervisor mode handles DADDI as Reserved Instruction");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
            "DADDI raises Reserved Instruction in 32-bit Supervisor mode");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               (1ULL << 3U) | m64plus::n64::Cp0::kStatusSx),
            "enable 64-bit Supervisor mode with SX");
    cpu.setRegister(8U, 0x123456789ABCDEF0ULL);
    require(machine.stepCpu(), "64-bit Supervisor mode executes DADDI");
    require(!cpu.hasLastException() &&
            cpu.reg(9U) == 0x123456789ABCDEF1ULL,
            "Supervisor mode executes MIPS III DADDI when SX is enabled");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
            "select 32-bit User mode with UX clear");
    cpu.setRegister(8U, 0x123456789ABCDEF0ULL);
    require(machine.stepCpu(), "32-bit User mode handles DADDI as Reserved Instruction");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
            "DADDI raises Reserved Instruction in 32-bit User mode");
    require(cpu.reg(9U) == 0U,
            "rejected User-mode DADDI does not modify its destination register");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               (2ULL << 3U) | m64plus::n64::Cp0::kStatusUx),
            "enable 64-bit User mode with UX");
    cpu.setRegister(8U, 0x123456789ABCDEF0ULL);
    require(machine.stepCpu(), "64-bit User mode executes DADDI");
    require(!cpu.hasLastException() &&
            cpu.reg(9U) == 0x123456789ABCDEF1ULL,
            "User mode executes MIPS III DADDI when UX is enabled");
}


void testCpuMips3MultiplyModeRestrictions() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    constexpr std::uint32_t program[] = {
        0x0109001CU, // DMULT t0,t1
        0x00006012U  // MFLO t4
    };
    for (unsigned i = 0; i < 2U; ++i)
        require(bus.write32(i * 4U, program[i]),
                "write DMULT mode-restriction program");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
            "select 32-bit User mode for DMULT restriction");
    cpu.setRegister(8U, 0x100000002ULL);
    cpu.setRegister(9U, 3U);
    require(machine.stepCpu(), "User-mode DMULT without UX is handled as Reserved Instruction");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
            "DMULT raises Reserved Instruction when User UX is disabled");
    require(cpu.reg(12U) == 0U,
            "rejected User-mode DMULT does not expose a product in MFLO destination");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               (2ULL << 3U) | m64plus::n64::Cp0::kStatusUx),
            "enable UX for User-mode DMULT");
    cpu.setRegister(8U, 0x100000002ULL);
    cpu.setRegister(9U, 3U);
    require(machine.stepCpu(), "64-bit User mode executes DMULT");
    require(machine.stepCpu(), "64-bit User mode reads DMULT result with MFLO");
    require(!cpu.hasLastException() && cpu.reg(12U) == 0x300000006ULL,
            "DMULT executes and produces the correct 64-bit product when UX is enabled");
}

void testCpuMips3MultiplyDivideModeRestrictions() {
    struct Case {
        std::uint32_t instruction;
        std::uint64_t lhs;
        std::uint64_t rhs;
        std::uint64_t expectedLo;
        const char* name;
    };
    constexpr Case cases[] = {
        {0x0109001DU, 0x100000002ULL, 3U, 0x300000006ULL, "DMULTU"},
        {0x0109001EU, 0x100000002ULL, 3U, 0x55555556ULL, "DDIV"},
        {0x0109001FU, 0x100000002ULL, 3U, 0x55555556ULL, "DDIVU"},
    };
    for (const Case& test : cases) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        require(bus.write32(0U, test.instruction),
                "write MIPS III multiply/divide instruction");
        require(bus.write32(4U, 0x00006012U),
                "write MFLO result read");
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                "select 32-bit User mode for multiply/divide restriction");
        cpu.setRegister(8U, test.lhs);
        cpu.setRegister(9U, test.rhs);
        require(machine.stepCpu(),
                "32-bit User mode handles 64-bit multiply/divide as Reserved Instruction");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
                "64-bit multiply/divide raises Reserved Instruction without UX");
        require(cpu.reg(12U) == 0U,
                "rejected multiply/divide does not execute following MFLO");

        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   (2ULL << 3U) | m64plus::n64::Cp0::kStatusUx),
                "enable UX for 64-bit multiply/divide");
        cpu.setRegister(8U, test.lhs);
        cpu.setRegister(9U, test.rhs);
        require(machine.stepCpu(), "User UX mode executes 64-bit multiply/divide");
        require(machine.stepCpu(), "User UX mode reads 64-bit result with MFLO");
        require(!cpu.hasLastException() && cpu.reg(12U) == test.expectedLo,
                "64-bit multiply/divide produces expected LO result with UX enabled");

        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                "select 32-bit Supervisor mode with SX clear");
        cpu.setRegister(8U, test.lhs);
        cpu.setRegister(9U, test.rhs);
        require(machine.stepCpu(), "Supervisor mode rejects 64-bit operation without SX");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
                "Supervisor mode raises Reserved Instruction without SX");

        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   (1ULL << 3U) | m64plus::n64::Cp0::kStatusSx),
                "enable SX in Supervisor mode");
        cpu.setRegister(8U, test.lhs);
        cpu.setRegister(9U, test.rhs);
        require(machine.stepCpu(), "Supervisor SX mode executes 64-bit operation");
        require(machine.stepCpu(), "Supervisor SX mode reads result with MFLO");
        require(!cpu.hasLastException() && cpu.reg(12U) == test.expectedLo,
                "Supervisor SX mode produces the expected LO result");

        cpu.reset(0xFFFFFFFF80000000ULL);
        cpu.setRegister(8U, test.lhs);
        cpu.setRegister(9U, test.rhs);
        require(machine.stepCpu(), "Kernel mode executes 64-bit operation with KX clear");
        require(machine.stepCpu(), "Kernel mode reads result with MFLO");
        require(!cpu.hasLastException() && cpu.reg(12U) == test.expectedLo,
                "Kernel mode permits operation and produces expected LO when KX is clear");
    }
}

void testCpuCop0DoublewordTransfers() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    constexpr std::uint64_t value = 0x123456789ABCDEF0ULL;
    const auto cop0 = [](unsigned move, unsigned rt, unsigned rd) {
        return (0x10U << 26U) | (move << 21U) | (rt << 16U) | (rd << 11U);
    };

    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, value);
    require(bus.write32(0U, cop0(5U, 8U, m64plus::n64::Cp0::kEpc)),
            "write DMTC0 instruction");
    require(bus.write32(4U, cop0(1U, 9U, m64plus::n64::Cp0::kEpc)),
            "write DMFC0 instruction");
    require(machine.stepCpu(), "Kernel mode executes DMTC0");
    require(machine.stepCpu(), "Kernel mode executes DMFC0");
    require(!cpu.hasLastException() && cpu.reg(9U) == value,
            "DMTC0 and DMFC0 preserve the full 64-bit CP0 value");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
            "select Supervisor mode for COP0 privilege test");
    require(bus.write32(0U, cop0(1U, 9U, m64plus::n64::Cp0::kEpc)),
            "write Supervisor DMFC0 instruction");
    require(machine.stepCpu(), "Supervisor DMFC0 raises a handled exception");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
            "DMFC0 remains privileged and raises Coprocessor Unusable outside Kernel mode");
}

void testN64ClockTimebaseUsesExactIntegerRatios() {
    using namespace m64plus::n64;

    require(kMasterTicksPerSecond == 187'500'000ULL,
            "master timebase represents 187.5 MHz");
    require(kCpuTicksPerCycle == 2ULL,
            "CPU cycle maps to two master ticks");
    require(kRcpTicksPerCycle == 3ULL && kRspTicksPerCycle == 3ULL,
            "RCP and RSP cycles map to three master ticks");
    require(kCp0CountTicksPerIncrement == 4ULL,
            "CP0 Count increment maps to four master ticks");
    require(kMasterTicksPerSecond / kCpuTicksPerCycle == 93'750'000ULL,
            "master timebase derives the 93.75 MHz CPU clock");
    require(kMasterTicksPerSecond / kRcpTicksPerCycle == 62'500'000ULL,
            "master timebase derives the 62.5 MHz RCP clock");
    require(kMasterTicksPerSecond / kCp0CountTicksPerIncrement ==
                46'875'000ULL,
            "master timebase derives the 46.875 MHz CP0 Count rate");
}

void testTlbPairedPagesAsidGlobalAndPermissions() {
    m64plus::n64::Tlb tlb;
    std::uint32_t physical = 0;

    require(tlb.writeEntry(0U, 0x00400000U, 0x12U, 0x100U, 0x101U,
                           true, true, true, true, false),
            "install non-global TLB pair for ASID 0x12");
    require(tlb.translate(0x00400123U, 0x12U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00100123U,
            "TLB translates even 4 KiB page with its offset");
    require(tlb.translate(0xFFFFFFFF80400123ULL, 0x12U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00400123U,
            "TLB accepts canonical sign-extended KSEG0 direct mapping");
    require(tlb.translate(0x0000000180400123ULL, 0x12U, false, physical) ==
                m64plus::n64::TlbResult::Miss,
            "TLB rejects noncanonical upper address bits");
    require(tlb.translate(0x00401123U, 0x12U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00101123U,
            "TLB translates odd 4 KiB page with its offset");
    require(tlb.translate(0x00400123U, 0x13U, false, physical) ==
                m64plus::n64::TlbResult::Miss,
            "non-global TLB entry rejects a different ASID");

    require(tlb.writeEntry(1U, 0x00600000U, 0x12U, 0x110U, 0x111U,
                           true, true, true, true, true),
            "install global TLB pair");
    require(tlb.translate(0x00601123U, 0x34U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00111123U,
            "global TLB entry matches independently of ASID");

    require(tlb.writeEntry(2U, 0x00800000U, 0x12U, 0x120U, 0x121U,
                           true, false, true, true, false),
            "install TLB pair with invalid odd page");
    require(tlb.translate(0x00801000U, 0x12U, false, physical) ==
                m64plus::n64::TlbResult::Invalid,
            "TLB reports invalid odd page");

    require(tlb.writeEntry(3U, 0x00A00000U, 0x12U, 0x130U, 0x131U,
                           true, true, true, false, false),
            "install TLB pair with clean odd page");
    require(tlb.translate(0x00A01000U, 0x12U, true, physical) ==
                m64plus::n64::TlbResult::Modified,
            "TLB rejects store to page without dirty bit");

    require(tlb.writeEntry(4U, 0xC0000000U, 0U, 0x140U, 0x141U,
                           true, true, true, true, false),
            "install SSEG TLB pair");
    require(tlb.translate(0xC0000123U, 0U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00140123U,
            "SSEG uses TLB translation to physical memory");
    require(tlb.writeEntry(5U, 0xE0000000U, 0U, 0x150U, 0x151U,
                           true, true, true, true, false),
            "install KSEG3 TLB pair");
    require(tlb.translate(0xE0001123U, 0U, false, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x00151123U,
            "KSEG3 uses TLB translation to physical memory");
}


void testTlbLargeFourMiBPagesRespectPageMask() {
    m64plus::n64::Cp0 cp0;
    require(cp0.write(m64plus::n64::Cp0::kPageMask, 0x007FE000U) &&
                cp0.read(m64plus::n64::Cp0::kPageMask) == 0x007FE000U,
            "CP0 preserves the 4 MiB PageMask value written by software");
    m64plus::n64::Tlb tlb;
    std::uint32_t physical = 0;
    require(tlb.writeEntry(1U, 0x70000000U, 0U, 0U, 0U,
                           true, false, true, false, true, 0x007FE000U),
            "install 4 MiB even page with 8 MiB pair mask");
    require(tlb.probe(0x701EE400U, 0U) == 1,
            "large-page TLB match ignores low VPN bits within the 8 MiB pair");
    require(tlb.translate(0x701EE400U, 0U, true, physical) ==
                m64plus::n64::TlbResult::Success && physical == 0x001EE400U,
            "4 MiB even page translates address and preserves its 4 MiB offset");
    require(tlb.translate(0x70400000U, 0U, false, physical) ==
                m64plus::n64::TlbResult::Invalid,
            "4 MiB odd page validity is selected at the 4 MiB boundary");
}


void testTlbEverySupportedPairedPageSizeAndBoundary() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;
    constexpr std::uint32_t masks[] = {
        0x00000000U, 0x00006000U, 0x0001E000U, 0x0007E000U,
        0x001FE000U, 0x007FE000U, 0x01FFE000U
    };
    Tlb tlb;
    std::uint32_t physical = 0;
    constexpr std::uint32_t virtualPairBase = 0x10000000U;
    constexpr std::uint32_t evenPfn = 0x10000U;
    constexpr std::uint32_t oddPfn = 0x20000U;

    for (std::size_t i = 0; i < sizeof(masks) / sizeof(masks[0]); ++i) {
        const std::uint32_t mask = masks[i];
        const std::uint32_t offsetMask = (mask >> 1U) | 0xFFFU;
        const std::uint32_t pageBytes = offsetMask + 1U;
        const std::uint32_t pairBytes = pageBytes * 2U;
        const std::uint32_t probeOffset = pageBytes > 0x1000U
            ? pageBytes - 0x1000U : 0x321U;
        const std::uint32_t evenAddress =
            virtualPairBase + probeOffset;
        const std::uint32_t oddAddress =
            virtualPairBase + pageBytes + probeOffset;
        const std::uint32_t expectedEven =
            ((evenPfn << 12U) & ~offsetMask) | (probeOffset & offsetMask);
        const std::uint32_t expectedOdd =
            ((oddPfn << 12U) & ~offsetMask) | (probeOffset & offsetMask);

        require(tlb.writeEntry(i, virtualPairBase, 0x2AU, evenPfn, oddPfn,
                               true, true, true, true, false, mask),
                "install each architecturally supported paired-page size");
        require(tlb.translate(evenAddress, 0x2AU, false, physical) ==
                    TlbResult::Success && physical == expectedEven,
                "even page translates correctly for every supported PageMask");
        require(tlb.translate(oddAddress, 0x2AU, false, physical) ==
                    TlbResult::Success && physical == expectedOdd,
                "odd page translates correctly for every supported PageMask");
        require(tlb.probe(virtualPairBase + pairBytes, 0x2AU) == -1,
                "address immediately after each paired-page boundary misses");
    }
}

void testTlbFourMiBPagesNormalizeEntryHiAndCoverFaultAddresses() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0;
    constexpr std::uint32_t pageMask = 0x007FE000U;

    require(tlb.writeEntry(7U, 0x7F0A0000U, 0U, 0x400U, 0x800U,
                           true, true, true, true, true, pageMask),
            "install 4 MiB paired pages from an unaligned EntryHi");

    m64plus::n64::TlbEntryData entry{};
    require(tlb.readEntry(7U, entry) &&
                entry.virtualPairBase == 0x7F000000U,
            "4 MiB PageMask normalizes EntryHi 0x7F0A0000 to pair base 0x7F000000");

    require(tlb.probe(0x7F000BD0U, 0U) == 7,
            "large-page mapping matches the first reported GoldenEye fault address");
    require(tlb.translate(0x7F000BD0U, 0U, false, physical) ==
                TlbResult::Success && physical == 0x00400BD0U,
            "large-page mapping translates the first reported GoldenEye fault");

    require(tlb.probe(0x7F0B37C0U, 0U) == 7,
            "large-page mapping matches the repeated GoldenEye ERET target");
    require(tlb.translate(0x7F0B37C0U, 0U, false, physical) ==
                TlbResult::Success && physical == 0x004B37C0U,
            "large-page mapping translates the repeated GoldenEye ERET target");

    require(tlb.probe(0x7F4B37C0U, 0U) == 7 &&
                tlb.translate(0x7F4B37C0U, 0U, false, physical) ==
                    TlbResult::Success && physical == 0x008B37C0U,
            "large-page odd half selects its PFN and preserves the 4 MiB offset");

    require(tlb.probe(0x7F800000U, 0U) == -1 &&
                tlb.translate(0x7F800000U, 0U, false, physical) ==
                    TlbResult::Miss,
            "address immediately after the 8 MiB pair remains a TLB miss");
}


void testTlbSupportsSixteenMiBPagesAndNormalizesVpn() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0;

    // 0x01FFE000 describes a 16 MiB page / 32 MiB paired entry.
    constexpr std::uint32_t pageMask = 0x01FFE000U;
    constexpr std::uint32_t virtualBase = 0x13ABCDEFU;
    constexpr std::uint32_t normalizedBase = virtualBase & ~0x01FFFFFFU;

    require(tlb.writeEntry(6U, virtualBase, 0x2AU, 0x1000U, 0x2000U,
                           true, true, true, true, false, pageMask),
            "accept the largest architecturally supported 16 MiB page mask");
    require(tlb.probe(normalizedBase + 0x00FEDCBAU, 0x2AU) == 6,
            "normalize VPN bits covered by PageMask when installing an entry");
    require(tlb.translate(normalizedBase + 0x00FEDCBAU, 0x2AU, false, physical) ==
                TlbResult::Success && physical == 0x01FEDCBAU,
            "translate an address within the 16 MiB even page");
    require(tlb.translate(normalizedBase + 0x010EDCBAU, 0x2AU, false, physical) ==
                TlbResult::Success && physical == 0x020EDCBAU,
            "translate an address within the 16 MiB odd page");

    require(!tlb.writeEntry(7U, 0x20000000U, 0U, 0U, 0U,
                            true, true, true, true, false, 0x0000A000U),
            "reject a PageMask with non-contiguous page-size bits");
}



void testCpuSupervisorSsegUsesTlbForFetchLoadAndStore() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    require(bus.write32(0U, 0x42000002U), "write TLBWI for SSEG supervisor mapping");
    require(bus.write32(4U, 0x00200008U), "write JR to supervisor SSEG code");
    require(bus.write32(8U, 0U), "write JR delay slot");
    require(bus.write32(0x3000U, 0x8C220000U), "write LW instruction in translated SSEG page");
    require(bus.write32(0x3004U, 0xAC230004U), "write SW instruction in translated SSEG page");
    require(bus.write32(0x2000U, 0x12345678U), "initialize SSEG mapped physical data");
    require(bus.write32(0x2004U, 0U), "initialize SSEG store destination");

    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for SSEG supervisor mapping");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0xC0000000U),
            "set SSEG virtual pair");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (2ULL << 6U) | 6ULL),
            "set valid dirty even SSEG page");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (3ULL << 6U) | 6ULL),
            "set valid dirty odd SSEG page");
    cpu.setRegister(1U, 0xFFFFFFFFC0001000ULL);
    cpu.setRegister(3U, 0xAABBCCDDU);

    require(machine.stepCpu(), "install SSEG mapping through TLBWI");
    cpu.setTlbEnabled(true);
    require(machine.stepCpu(), "execute JR to supervisor SSEG in kernel mode");
    require(machine.stepCpu(), "execute JR delay slot in kernel mode");
    require(cpu.pc() == 0xFFFFFFFFC0001000ULL,
            "JR transfers execution into supervisor SSEG");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
            "switch to supervisor mode after entering SSEG");
    cpu.setRegister(1U, 0xFFFFFFFFC0000000ULL);
    require(machine.stepCpu(), "supervisor fetches LW through SSEG TLB mapping");
    require(cpu.reg(2U) == 0x12345678U,
            "supervisor SSEG load reads translated physical memory");
    require(machine.stepCpu(), "supervisor fetches SW through SSEG TLB mapping");
    std::uint32_t stored = 0;
    require(bus.read32(0x2004U, stored) && stored == 0xAABBCCDDU,
            "supervisor SSEG store writes translated physical memory");
}

void testCpuKseg3LoadStoreUsesTlbTranslation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x42000002U), "write TLBWI for KSEG3 mapping");
    require(bus.write32(4U, 0x8C220000U), "write LW from KSEG3");
    require(bus.write32(8U, 0xAC230004U), "write SW to KSEG3");
    require(bus.write32(0x2000U, 0x12345678U), "initialize KSEG3 mapped physical word");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for KSEG3 mapping");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0xE0000000U),
            "set KSEG3 virtual pair");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (2ULL << 6U) | 6ULL),
            "set valid dirty even KSEG3 page");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (3ULL << 6U) | 6ULL),
            "set valid dirty odd KSEG3 page");
    cpu.setRegister(1U, 0xFFFFFFFFE0000000ULL);
    cpu.setRegister(3U, 0xAABBCCDDU);
    require(machine.stepCpu(), "install KSEG3 mapping through TLBWI");
    cpu.setTlbEnabled(true);
    require(machine.stepCpu(), "load from KSEG3 translated physical page");
    require(cpu.reg(2U) == 0x12345678U,
            "KSEG3 load reads data from translated physical address");
    require(machine.stepCpu(), "store to KSEG3 translated physical page");
    std::uint32_t stored = 0;
    require(bus.read32(0x2004U, stored) && stored == 0xAABBCCDDU,
            "KSEG3 store writes data to translated physical address");
}

void testMachineRdpRunnerHonorsCommandBudget() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint64_t commands[] = {
        (0x3FULL << 56U) | (2ULL << 51U) | (7ULL << 32U) | 0x6000U,
        (0x37ULL << 56U) | 0xA1B2C3D4ULL
    };
    for (std::size_t i = 0; i < 2U; ++i) {
        require(bus.write64(0x780U + static_cast<std::uint32_t>(i * 8U), commands[i]),
                "write budgeted machine RDP command");
    }
    require(bus.write32(Bus::kDpStart, 0x780U) &&
            bus.write32(Bus::kDpEnd, 0x790U),
            "publish budgeted machine RDP command stream");

    require(machine.runRdp(1U) == 1U,
            "machine RDP runner processes no more than one command per budget");
    std::uint32_t current = 0U;
    require(bus.read32(Bus::kDpCurrent, current) && current == 0x788U,
            "RDP current advances by exactly one command after a one-command budget");
    require(machine.rdp().hasColorImage && !machine.rdp().hasFillColor,
            "one-command budget applies only the first RDP state update");

    require(machine.runRdp(1U) == 1U,
            "a subsequent RDP slice processes the next command");
    require(bus.read32(Bus::kDpCurrent, current) && current == 0x790U,
            "second RDP slice advances current to the published end");
    require(machine.rdp().hasFillColor && machine.rdp().fillColor == 0xA1B2C3D4U,
            "second RDP slice applies the fill-color state update");
    require(machine.runRdp(1U) == 0U,
            "RDP runner reports no work after the command stream is exhausted");
}

void testMachineRdpRunnerConsumesUnsupportedCommands() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint64_t commands[] = {
        (0x08ULL << 56U), // Triangle command: four-word base, not yet rasterized.
        0ULL,
        0ULL,
        0ULL,
        (0x37ULL << 56U) | 0x55667788ULL
    };
    for (std::size_t i = 0; i < 5U; ++i) {
        require(bus.write64(0x980U + static_cast<std::uint32_t>(i * 8U), commands[i]),
                "write unsupported and supported RDP commands");
    }
    require(bus.write32(Bus::kDpStart, 0x980U) &&
            bus.write32(Bus::kDpEnd, 0x9A8U),
            "publish mixed RDP command stream");

    require(machine.runRdp(2U) == 2U,
            "machine RDP runner consumes unsupported command without retrying forever");
    std::uint32_t current = 0U;
    require(bus.read32(Bus::kDpCurrent, current) && current == 0x9A8U,
            "unsupported triangle command advances DPC to following command");
    require(machine.rdp().hasFillColor &&
            machine.rdp().fillColor == 0x55667788U,
            "runner continues and processes supported command after unsupported triangle");
    require(machine.runRdp(1U) == 0U,
            "mixed RDP stream is exhausted after unsupported command was consumed");
}

void testMachineRunsRdpTextureLoadIntoTmem() {
    N64Machine machine;
    Bus& bus = machine.bus();
    for (std::uint32_t i = 0; i < 12U; ++i) {
        require(bus.write8(0x1000U + i, static_cast<std::uint8_t>(i + 1U)),
                "seed machine RDP source texture");
    }

    const std::uint64_t commands[] = {
        (0x3DULL << 56U) | (1ULL << 51U) | (3ULL << 32U) | 0x1000ULL,
        (0x35ULL << 56U) | (1ULL << 51U) | (1ULL << 41U),
        (0x34ULL << 56U) | (4ULL << 44U) | (4ULL << 32U) |
            (8ULL << 12U) | 8ULL
    };
    for (std::size_t i = 0; i < 3U; ++i) {
        require(bus.write64(0x900U + static_cast<std::uint32_t>(i * 8U), commands[i]),
                "write machine RDP texture-load command");
    }
    require(bus.write32(Bus::kDpStart, 0x900U) &&
            bus.write32(Bus::kDpEnd, 0x918U),
            "publish machine RDP texture-load stream");

    require(machine.runRdp(3U) == 3U,
            "machine RDP runner processes texture setup and LOAD_TILE");
    require(machine.rdp().hasTextureLoad &&
            machine.rdp().lastTextureLoad.kind ==
                m64plus::n64::RdpTextureLoadKind::Tile,
            "machine RDP state records the executed tile load");

    std::uint8_t value = 0U;
    require(machine.rdp().tmem.readByte(0U, value) && value == 6U,
            "machine LOAD_TILE copies first selected texel into TMEM");
    require(machine.rdp().tmem.readByte(1U, value) && value == 7U,
            "machine LOAD_TILE copies adjacent texel into TMEM");
    require(machine.rdp().tmem.readByte(12U, value) && value == 10U,
            "machine LOAD_TILE applies odd-row TMEM swizzle");
    require(machine.rdp().tmem.readByte(13U, value) && value == 11U,
            "machine LOAD_TILE preserves odd-row texel after swizzle");
    require(machine.runRdp(1U) == 0U,
            "machine RDP runner stops after texture-load stream is exhausted");
}

void testMachineRunsRdpFillIntoFramebuffer() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t base = 0x5000U;
    constexpr std::uint32_t sentinel = 0xAABBCCDDU;
    constexpr std::uint32_t color = 0x11223344U;

    for (std::uint32_t i = 0; i < 16U; ++i) {
        require(bus.write32(base + i * 4U, sentinel),
                "seed machine RDP framebuffer sentinels");
    }

    const std::uint64_t commands[] = {
        (0x3FULL << 56U) | (3ULL << 51U) | (3ULL << 32U) | base,
        (0x37ULL << 56U) | color,
        (0x2FULL << 56U) | (3ULL << 52U),
        (0x36ULL << 56U) | (8ULL << 44U) | (8ULL << 32U)
    };
    for (std::size_t i = 0; i < 4U; ++i) {
        require(bus.write64(0x700U + static_cast<std::uint32_t>(i * 8U), commands[i]),
                "write machine RDP fill command stream");
    }
    require(bus.write32(Bus::kDpStart, 0x700U) &&
            bus.write32(Bus::kDpEnd, 0x720U),
            "publish machine RDP fill command stream");

    require(machine.runRdp(4U) == 4U,
            "machine RDP runner consumes setup and fill commands");
    require(machine.runRdp(4U) == 0U,
            "machine RDP runner stops at the end of the command stream");

    for (std::uint32_t y = 0; y < 4U; ++y) {
        for (std::uint32_t x = 0; x < 4U; ++x) {
            std::uint32_t pixel = 0U;
            require(bus.read32(base + (y * 4U + x) * 4U, pixel),
                    "read machine-produced framebuffer pixel");
            const bool inside = x < 3U && y < 3U;
            require(pixel == (inside ? color : sentinel),
                    "machine RDP runner writes only the requested fill rectangle");
        }
    }
}

void testMachineOwnsAndProcessesRdpState() {
    N64Machine machine;
    Bus& bus = machine.bus();
    // SET_COLOR_IMAGE: RGBA16, width 320, address 0x2000.
    const std::uint64_t setColorImage = (0x3FULL << 56U) |
        (2ULL << 51U) | (319ULL << 32U) | 0x2000ULL;
    require(bus.write64(0x100U, setColorImage), "write RDP SET_COLOR_IMAGE command");
    require(bus.write32(Bus::kDpStart, 0x100U), "set DPC_START");
    require(bus.write32(Bus::kDpEnd, 0x108U), "set DPC_END");
    require(machine.runRdp(4U) == 1U, "machine consumes one RDP command");
    const auto& image = machine.rdp().colorImage;
    require(machine.rdp().hasColorImage, "machine retains RDP color image state");
    require(image.format == 0U && image.size == 2U && image.width == 320U &&
            image.address == 0x2000U, "machine exposes decoded color image descriptor");
    require(machine.runRdp(4U) == 0U, "RDP runner stops when command stream is empty");

    // Seed additional RDP-local state so reset covers TMEM and sync bookkeeping.
    require(machine.rdp().tmem.writeByte(0x10U, 0xA5U),
            "seed RDP TMEM before machine reset");
    machine.rdp().hasTextureLoad = true;
    machine.rdp().syncFullCount = 9U;

    // Reset must clear RDP state as well as CPU/RSP and bus state.
    machine.reset();
    require(!machine.rdp().hasColorImage, "machine reset clears RDP image state");
    require(!machine.rdp().hasTextureLoad,
            "machine reset clears pending texture-load state");
    require(machine.rdp().syncFullCount == 0U,
            "machine reset clears RDP synchronization counters");
    std::uint8_t tmemByte = 0xFFU;
    require(machine.rdp().tmem.readByte(0x10U, tmemByte) && tmemByte == 0U,
            "machine reset clears RDP texture memory");
}

void testCpuKsegDirectMappingWithoutTlb() {
    N64Machine machine;
    Bus& bus = machine.bus();

    // Execute from KSEG0 while the software-managed TLB is disabled.
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    const std::uint32_t program[] = {
        0x3C08A000U, // LUI t0,0xA000 -> KSEG1 base
        0x35080100U, // ORI t0,t0,0x0100 -> KSEG1 + 0x100
        0x240955AAU, // ADDIU t1,zero,0x55AA
        0xAD090000U  // SW t1,0(t0) -> physical 0x100
    };
    for (std::uint32_t i = 0; i < 4U; ++i)
        require(bus.write32(i * 4U, program[i]), "load KSEG direct-map test program");

    for (unsigned i = 0; i < 4U; ++i)
        require(machine.stepCpu(), "CPU executes through KSEG0 with TLB disabled");

    std::uint32_t stored = 0;
    require(bus.read32(0x100U, stored), "read physical destination after KSEG1 store");
    require(stored == 0x000055AAU, "KSEG1 store maps to the corresponding physical address");
    require(machine.cpu().pc() == 0xFFFFFFFF80000010ULL,
            "CPU PC remains in canonical KSEG0 after instruction fetches");
}

void testCpuFetchesAndExecutesFromCartridgeKseg1() {
    N64Machine machine;
    std::uint8_t rom[0x40U + 8U]{};
    rom[0] = 0x80U;
    rom[1] = 0x37U;
    rom[2] = 0x12U;
    rom[3] = 0x40U;
    // IPL3 entry point in a cartridge image: two simple MIPS instructions.
    const std::uint32_t program[] = {0x24081234U, 0x25090001U};
    for (unsigned i = 0; i < 2U; ++i) {
        const std::uint32_t instruction = program[i];
        const std::size_t offset = 0x40U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(instruction >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(instruction >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(instruction >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(instruction);
    }
    require(machine.bus().loadCartridge(rom, sizeof(rom)),
            "load test cartridge for CPU execution");

    machine.cpu().reset(0xFFFFFFFFB0000040ULL);
    require(machine.stepCpu(), "CPU fetches first instruction through KSEG1 cartridge mapping");
    require(machine.stepCpu(), "CPU fetches second instruction through KSEG1 cartridge mapping");
    require(machine.cpu().reg(8) == 0x1234U,
            "CPU executes instruction fetched from cartridge IPL3 offset");
    require(machine.cpu().reg(9) == 0x1235U,
            "CPU continues executing sequential cartridge instruction");
    require(machine.cpu().pc() == 0xFFFFFFFFB0000048ULL,
            "CPU PC advances inside KSEG1 cartridge window");
}


void testCpuRunnerExecutesExceptionVectorAndPreservesSnapshot() {
    N64Machine machine;
    require(machine.bus().write32(0U, 0x7000003FU),
            "write unsupported instruction for CPU runner");
    require(machine.bus().write32(0x180U, 0x24080001U),
            "write instruction at general exception vector");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.runCpuInstructions(2U) == 1U,
            "CPU runner enters and executes the guest exception vector");
    require(machine.cpu().instructionsExecuted() == 1U,
            "faulting instruction is not retired but vector instruction is");
    require(machine.cpu().reg(8U) == 1U &&
            machine.cpu().pc() == 0xFFFFFFFF80000184ULL,
            "guest exception vector instruction executes automatically");
    require(machine.cpu().hasLastException(), "CPU preserves the last exception");
    require(machine.cpu().lastExceptionPc() == 0xFFFFFFFF80000000ULL,
            "CPU records the address of the faulting instruction");
    require(machine.cpu().lastExceptionInstruction() == 0x7000003FU,
            "CPU records the faulting instruction word");
    require(machine.cpu().lastExceptionCode() == 10U,
            "CPU records Reserved Instruction exception code");
    require(((machine.cpu().lastExceptionCause() >> 2U) & 0x1FU) == 10U,
            "CPU snapshots Cause at the exception boundary");
    require(machine.cpu().lastExceptionEpc() == 0xFFFFFFFF80000000ULL,
            "CPU snapshots EPC at the exception boundary");
    require((machine.cpu().lastExceptionStatus() & m64plus::n64::Cp0::kStatusExl) != 0U,
            "CPU snapshots Status with EXL set");
    machine.cpu().setCp0Register(m64plus::n64::Cp0::kEpc, 0U);
    machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus, 0U);
    require(machine.cpu().lastExceptionEpc() == 0xFFFFFFFF80000000ULL &&
            (machine.cpu().lastExceptionStatus() & m64plus::n64::Cp0::kStatusExl) != 0U,
            "exception snapshot remains stable after guest CP0 changes");

    N64Machine diagnosticMachine;
    require(diagnosticMachine.bus().write32(0U, 0x7000003FU),
            "write unsupported instruction for diagnostic halt test");
    diagnosticMachine.cpu().reset(0xFFFFFFFF80000000ULL);
    diagnosticMachine.cpu().setHaltOnException(true);
    require(diagnosticMachine.runCpuInstructions(2U) == 0U &&
            diagnosticMachine.cpu().haltedOnException(),
            "explicit diagnostic mode still halts at the first exception");
}


void testCpuHiLoMultiplyDivideAndTransfers() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x2408FFF9U, // ADDIU t0,zero,-7
        0x24090003U, // ADDIU t1,zero,3
        0x01090018U, // MULT t0,t1 -> -21
        0x00005012U, // MFLO t2
        0x00005810U, // MFHI t3
        0x0109001AU, // DIV t0,t1 -> quotient -2, remainder -1
        0x00006012U, // MFLO t4
        0x00006810U, // MFHI t5
        0x240E1234U, // ADDIU t6,zero,0x1234
        0x01C00011U, // MTHI t6
        0x00007810U, // MFHI t7
        0x01C00013U, // MTLO t6
        0x00008012U, // MFLO s0
        0x01090019U, // MULTU t0,t1 -> unsigned product 0x00000002FFFFFFEB
        0x00008812U, // MFLO s1
        0x00009010U, // MFHI s2
        0x0109001BU, // DIVU t0,t1 -> quotient 0x55555553, remainder 0
        0x00009812U, // MFLO s3
        0x0000A010U, // MFHI s4
        0x0008A938U, // DSLL s5,t0,4
        0x0015B13AU, // DSRL s6,s5,4
        0x0015B93BU, // DSRA s7,s5,4
        0x0128C014U, // DSLLV t8,t0,t1
        0x24090000U, // ADDIU t1,zero,0
        0x0109001AU, // DIV t0,t1 -> quotient 1, remainder -7
        0x0000C812U, // MFLO t9
        0x0000D010U, // MFHI k0
        0x0109001BU, // DIVU t0,t1 -> quotient UINT32_MAX, remainder 0xFFFFFFF9
        0x0000D812U, // MFLO k1
        0x0000E010U  // MFHI gp
    };
    for (std::uint32_t i = 0; i < 30U; ++i)
        require(bus.write32(i * 4U, program[i]), "load HI/LO and shift program");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                           m64plus::n64::Cp0::kStatusKx),
            "enable Kernel 64-bit mode for MIPS III instruction test");
    for (unsigned i = 0; i < 30U; ++i)
        require(machine.stepCpu(), "execute HI/LO and shift instruction");
    require(machine.cpu().reg(10U) == 0xFFFFFFFFFFFFFFEBULL,
            "MULT writes sign-extended product to LO and MFLO reads it");
    require(machine.cpu().reg(11U) == 0xFFFFFFFFFFFFFFFFULL,
            "MULT writes sign-extended high word and MFHI reads it");
    require(machine.cpu().reg(12U) == 0xFFFFFFFFFFFFFFFEULL,
            "DIV writes signed quotient to LO");
    require(machine.cpu().reg(13U) == 0xFFFFFFFFFFFFFFFFULL,
            "DIV writes signed remainder to HI");
    require(machine.cpu().reg(15U) == 0x1234U,
            "MTHI writes HI and MFHI transfers it to a GPR");
    require(machine.cpu().reg(16U) == 0x1234U,
            "MTLO writes LO and MFLO transfers it to a GPR");
    require(machine.cpu().reg(17U) == 0xFFFFFFFFFFFFFFEBULL,
            "MULTU writes the low unsigned product word to LO");
    require(machine.cpu().reg(18U) == 2U,
            "MULTU writes the high unsigned product word to HI");
    require(machine.cpu().reg(19U) == 0x55555553U,
            "DIVU writes the unsigned quotient to LO");
    require(machine.cpu().reg(20U) == 0U,
            "DIVU writes the unsigned remainder to HI");
    require(machine.cpu().reg(21U) == 0xFFFFFFFFFFFFFF90ULL,
            "DSLL shifts a full 64-bit register");
    require(machine.cpu().reg(22U) == 0x0FFFFFFFFFFFFFF9ULL,
            "DSRL performs a logical 64-bit right shift");
    require(machine.cpu().reg(23U) == 0xFFFFFFFFFFFFFFF9ULL,
            "DSRA performs an arithmetic 64-bit right shift");
    require(machine.cpu().reg(24U) == 0xFFFFFFFFFFFFFFC8ULL,
            "DSLLV uses the variable 64-bit shift amount");
    require(machine.cpu().reg(25U) == 1U,
            "DIV by zero returns the architecture-defined positive quotient for a negative dividend");
    require(machine.cpu().reg(26U) == 0xFFFFFFFFFFFFFFF9ULL,
            "DIV by zero preserves the signed 32-bit dividend in HI");
    require(machine.cpu().reg(27U) == 0xFFFFFFFFFFFFFFFFULL,
            "DIVU by zero returns an all-one 32-bit quotient");
    require(machine.cpu().reg(28U) == 0xFFFFFFFFFFFFFFF9ULL,
            "DIVU by zero preserves the unsigned 32-bit dividend in HI");
}

void testCpuDoublewordMultiplyDivide() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x0109001CU, // DMULT t0,t1
        0x00006012U, // MFLO t4
        0x00006810U, // MFHI t5
        0x0109001DU, // DMULTU t0,t1
        0x00007012U, // MFLO t6
        0x00007810U, // MFHI t7
        0x0109001EU, // DDIV t0,t1
        0x00008012U, // MFLO s0
        0x00008810U, // MFHI s1
        0x0109001FU, // DDIVU t0,t1
        0x00009012U, // MFLO s2
        0x00009810U  // MFHI s3
    };
    for (std::uint32_t i = 0; i < 12U; ++i)
        require(bus.write32(i * 4U, program[i]), "load 64-bit multiply/divide program");

    machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
    machine.cpu().setRegister(8U, 0xFFFFFFFFFFFFFFFEULL);
    machine.cpu().setRegister(9U, 3U);
    for (unsigned i = 0; i < 3U; ++i)
        require(machine.stepCpu(), "execute signed 64-bit multiply and HI/LO reads");
    require(machine.cpu().reg(12U) == 0xFFFFFFFFFFFFFFFAULL,
            "DMULT stores low 64 bits of signed product in LO");
    require(machine.cpu().reg(13U) == 0xFFFFFFFFFFFFFFFFULL,
            "DMULT stores signed high 64 bits in HI");

    machine.cpu().reset(0xFFFFFFFF8000000CU);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
    machine.cpu().setRegister(8U, UINT64_MAX);
    machine.cpu().setRegister(9U, 2U);
    for (unsigned i = 0; i < 3U; ++i)
        require(machine.stepCpu(), "execute unsigned 64-bit multiply and HI/LO reads");
    require(machine.cpu().reg(14U) == 0xFFFFFFFFFFFFFFFEULL,
            "DMULTU stores low 64 bits of unsigned product in LO");
    require(machine.cpu().reg(15U) == 1U,
            "DMULTU stores high 64 bits of unsigned product in HI");

    machine.cpu().reset(0xFFFFFFFF80000018ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
    machine.cpu().setRegister(8U, UINT64_MAX - 6U); // -7
    machine.cpu().setRegister(9U, 3U);
    for (unsigned i = 0; i < 3U; ++i)
        require(machine.stepCpu(), "execute signed 64-bit divide and HI/LO reads");
    require(machine.cpu().reg(16U) == UINT64_MAX - 1U,
            "DDIV stores signed quotient -2 in LO");
    require(machine.cpu().reg(17U) == UINT64_MAX,
            "DDIV stores signed remainder -1 in HI");

    machine.cpu().reset(0xFFFFFFFF80000024ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
    machine.cpu().setRegister(8U, UINT64_MAX);
    machine.cpu().setRegister(9U, 3U);
    for (unsigned i = 0; i < 3U; ++i)
        require(machine.stepCpu(), "execute unsigned 64-bit divide and HI/LO reads");
    require(machine.cpu().reg(18U) == 0x5555555555555555ULL,
            "DDIVU stores unsigned quotient in LO");
    require(machine.cpu().reg(19U) == 0U,
            "DDIVU stores unsigned remainder in HI");
}


void testCpuDoublewordMultiplyDivideEdgeCases() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t readHiLo[] = {
        0x00006012U, // MFLO t4
        0x00006810U  // MFHI t5
    };
    auto run = [&](std::uint32_t operation, std::uint64_t left, std::uint64_t right,
                   std::uint64_t expectedLo, std::uint64_t expectedHi,
                   const char* description) {
        require(bus.write32(0x1000U, operation), "write edge-case multiply/divide instruction");
        require(bus.write32(0x1004U, readHiLo[0]), "write edge-case MFLO");
        require(bus.write32(0x1008U, readHiLo[1]), "write edge-case MFHI");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(8U, left);
        machine.cpu().setRegister(9U, right);
        require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
                "execute edge-case operation and read HI/LO");
        require(machine.cpu().reg(12U) == expectedLo, description);
        require(machine.cpu().reg(13U) == expectedHi, description);
    };

    run(0x0109001CU, 0x8000000000000000ULL, UINT64_MAX,
        0x8000000000000000ULL, 0ULL,
        "DMULT handles INT64_MIN multiplied by -1 without signed overflow");
    run(0x0109001CU, 0x8000000000000000ULL, 2ULL,
        0ULL, UINT64_MAX,
        "DMULT produces the correct high half for INT64_MIN multiplied by 2");
    run(0x0109001DU, UINT64_MAX, UINT64_MAX,
        1ULL, 0xFFFFFFFFFFFFFFFEULL,
        "DMULTU produces the full 128-bit UINT64_MAX squared product");
    run(0x0109001EU, 0x8000000000000000ULL, UINT64_MAX,
        0x8000000000000000ULL, 0ULL,
        "DDIV handles INT64_MIN divided by -1 deterministically");
    run(0x0109001EU, UINT64_MAX, 0ULL,
        1ULL, UINT64_MAX,
        "DDIV uses the documented deterministic quotient for negative divide by zero");
    run(0x0109001EU, 7ULL, 0ULL,
        UINT64_MAX, 7ULL,
        "DDIV uses the documented deterministic quotient for nonnegative divide by zero");
    run(0x0109001FU, 0xFEDCBA9876543210ULL, 0ULL,
        UINT64_MAX, 0xFEDCBA9876543210ULL,
        "DDIVU returns all-one quotient and original dividend remainder on divide by zero");
    run(0x0109001EU, static_cast<std::uint64_t>(-7LL), 3ULL,
        static_cast<std::uint64_t>(-2LL), static_cast<std::uint64_t>(-1LL),
        "DDIV truncates signed quotient toward zero and keeps remainder sign");
    run(0x0109001FU, UINT64_MAX, 1ULL,
        UINT64_MAX, 0ULL,
        "DDIVU preserves the full unsigned quotient and zero remainder");
}


void testCpuWordDivideBoundaryCases() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t signedProgram[] = {
        0x0109001AU, // DIV t0,t1
        0x00006012U, // MFLO t4
        0x00006810U  // MFHI t5
    };
    constexpr std::uint32_t unsignedProgram[] = {
        0x0109001BU, // DIVU t0,t1
        0x00006012U, // MFLO t4
        0x00006810U  // MFHI t5
    };
    auto run = [&](const std::uint32_t* program,
                   std::uint64_t dividend, std::uint64_t divisor,
                   std::uint64_t expectedLo, std::uint64_t expectedHi,
                   const char* description) {
        for (std::uint32_t i = 0; i < 3U; ++i)
            require(bus.write32(0x1100U + i * 4U, program[i]),
                    "load word divide boundary program");
        machine.cpu().reset(0xFFFFFFFF80001100ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                               m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for word divide boundary test");
        machine.cpu().setRegister(8U, dividend);
        machine.cpu().setRegister(9U, divisor);
        require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
                "execute word divide and read HI/LO boundary result");
        require(machine.cpu().reg(12U) == expectedLo, description);
        require(machine.cpu().reg(13U) == expectedHi, description);
    };

    run(signedProgram, 7U, 0U, UINT64_MAX, 7U,
        "signed DIV by zero keeps the emulator's positive-dividend quotient policy");
    run(unsignedProgram, 0x80000000U, 1U, 0xFFFFFFFF80000000ULL, 0U,
        "DIVU word result is sign-extended when its quotient has bit 31 set");
}


void testCpuWordMultiplyBoundaryCases() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t readHiLo[] = {
        0x00006012U, // MFLO t4
        0x00006810U  // MFHI t5
    };
    auto run = [&](std::uint32_t operation, std::uint64_t left, std::uint64_t right,
                   std::uint64_t expectedLo, std::uint64_t expectedHi,
                   const char* description) {
        require(bus.write32(0x1200U, operation), "write word multiply boundary instruction");
        require(bus.write32(0x1204U, readHiLo[0]), "write word multiply MFLO");
        require(bus.write32(0x1208U, readHiLo[1]), "write word multiply MFHI");
        machine.cpu().reset(0xFFFFFFFF80001200ULL);
        machine.cpu().setRegister(8U, left);
        machine.cpu().setRegister(9U, right);
        require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
                "execute word multiply and read HI/LO boundary result");
        require(machine.cpu().reg(12U) == expectedLo, description);
        require(machine.cpu().reg(13U) == expectedHi, description);
    };

    run(0x01090018U, 0x80000000U, UINT64_MAX,
        0xFFFFFFFF80000000ULL, 0ULL,
        "MULT handles INT32_MIN multiplied by -1 with sign-extended LO");
    run(0x01090018U, 0x7FFFFFFFU, 0x7FFFFFFFU,
        1ULL, 0x3FFFFFFFULL,
        "MULT produces correct HI and LO for maximum positive operands");
    run(0x01090019U, 0xFFFFFFFFU, 0xFFFFFFFFU,
        1ULL, 0xFFFFFFFFFFFFFFFEULL,
        "MULTU preserves unsigned product bits and sign-extends each word");
    run(0x01090019U, 0x80000000U, 2ULL,
        0ULL, 1ULL,
        "MULTU handles a product whose high word is one");
}

void testCpuHiLoDoublewordTransfers() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t program[] = {
        0x01000011U, // MTHI t0
        0x00000010U, // MFHI zero
        0x00000810U, // MFHI at
        0x01000013U, // MTLO t0
        0x00000012U, // MFLO zero
        0x00001012U  // MFLO v0
    };
    for (std::uint32_t i = 0; i < 6U; ++i)
        require(bus.write32(0x1300U + i * 4U, program[i]),
                "load 64-bit HI/LO transfer program");

    machine.cpu().reset(0xFFFFFFFF80001300ULL);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                           m64plus::n64::Cp0::kStatusKx),
            "enable Kernel 64-bit mode for HI/LO transfer test");
    constexpr std::uint64_t pattern = 0xFEDCBA9876543210ULL;
    machine.cpu().setRegister(8U, pattern);
    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "execute doubleword HI/LO transfer instruction");

    require(machine.cpu().reg(1U) == pattern,
            "MTHI and MFHI preserve all 64 bits of the HI register");
    require(machine.cpu().reg(2U) == pattern,
            "MTLO and MFLO preserve all 64 bits of the LO register");
}

void testCpuLoadLinkedStoreConditional() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x200U;
    constexpr std::uint32_t initial = 0x11223344U;
    const std::uint32_t program[] = {
        0xC1090000U, // LL t1,0(t0)
        0x25290001U, // ADDIU t1,t1,1
        0xE1090000U, // SC t1,0(t0)
        0xC10A0000U, // LL t2,0(t0)
        0x240B0055U, // ADDIU t3,zero,0x55
        0xAD0B0000U, // SW t3,0(t0), invalidates reservation
        0xE10A0000U  // SC t2,0(t0), must fail
    };
    for (std::uint32_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
        require(bus.write32(i * 4U, program[i]), "write LL/SC test program");
    require(bus.write32(dataAddress, initial), "initialize LL/SC target word");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL loads linked word");
    require(machine.cpu().reg(9U) == initial, "LL sign-extends loaded 32-bit word");
    require(machine.stepCpu(), "modify loaded value before SC");
    require(machine.stepCpu(), "SC succeeds with matching reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial + 1U, "successful SC writes modified value");
    require(machine.cpu().reg(9U) == 1U, "successful SC writes one to rt");
    require(machine.stepCpu(), "second LL establishes a new reservation");
    require(machine.stepCpu(), "prepare value before intervening store");
    require(machine.stepCpu(), "ordinary SW invalidates reservation");
    require(machine.stepCpu(), "SC fails after intervening store");
    require(bus.read32(dataAddress, value) && value == 0x55U, "failed SC leaves intervening store intact");
    require(machine.cpu().reg(10U) == 0U, "failed SC writes zero to rt");
}



void testCpuAddressStoreFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x330U;
    constexpr std::uint32_t initial = 0x13579BDFU;
    require(bus.write32(0x000U, 0xC1090000U), "write LL before address-store fault");
    require(bus.write32(0x004U, 0xAD0B0001U), "write misaligned SW to raise address-store exception");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at address-store exception vector");
    require(bus.write32(dataAddress, initial), "initialize address-store LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.stepCpu(), "LL establishes reservation before address-store fault");
    require(machine.stepCpu(), "misaligned SW raises address-store exception");
    require(machine.cpu().hasLastException(), "CPU records address-store exception after LL");
    require(machine.cpu().lastExceptionCode() == 5U,
            "CPU records Address Store exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to address-store exception vector");
    require(machine.stepCpu(), "SC executes at address-store vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after address-store fault does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because address-store fault invalidated reservation");
}


void testCpuBusStoreFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x340U;
    constexpr std::uint32_t unmappedAddress = 0x05000000U;
    constexpr std::uint32_t initial = 0x89ABCDEFU;
    require(bus.write32(0x000U, 0xC1090000U), "write LL before bus-store fault");
    require(bus.write32(0x004U, 0xAD4B0000U), "write SW to unmapped address");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at bus-store exception vector");
    require(bus.write32(dataAddress, initial), "initialize bus-store LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, unmappedAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.stepCpu(), "LL establishes reservation before bus-store fault");
    require(machine.stepCpu(), "SW to unmapped address raises bus-data exception");
    require(machine.cpu().hasLastException(), "CPU records bus-store exception after LL");
    require(machine.cpu().lastExceptionCode() == 7U,
            "CPU records Bus Data exception code for failed store");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to bus-store exception vector");
    require(machine.stepCpu(), "SC executes at bus-store exception vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after bus-store fault does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because bus-store fault invalidated reservation");
}



void testCpuTlbStoreFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x350U;
    constexpr std::uint64_t unmappedVirtualAddress = 0x00400000ULL;
    constexpr std::uint32_t initial = 0x76543210U;
    require(bus.write32(0x1000U, 0xC1090000U), "write LL before TLB store fault");
    require(bus.write32(0x1004U, 0xAD4B0000U), "write SW through unmapped TLB address");
    require(bus.write32(0x000U, 0xE1090000U), "write SC at TLB exception vector");
    require(bus.write32(dataAddress, initial), "initialize TLB-fault LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, unmappedVirtualAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.stepCpu(), "LL establishes reservation before TLB fault");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "SW through unmapped virtual address raises TLB exception");
    require(machine.cpu().hasLastException(), "CPU records TLB store exception after LL");
    require(machine.cpu().lastExceptionCode() == 3U,
            "CPU records TLB Store exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000000ULL,
            "CPU transfers control to TLB refill vector");
    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at TLB exception vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after TLB store fault does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because TLB store fault invalidated reservation");
}


void testCpuTlbInvalidStoreFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x360U;
    constexpr std::uint32_t initial = 0x0BADF00DU;
    constexpr std::uint64_t invalidVirtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before invalid TLB store");
    require(bus.write32(0x1004U, 0x42000002U), "write TLBWI for invalid mapping");
    require(bus.write32(0x1008U, 0xAD4B0000U), "write SW through invalid TLB mapping");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at general exception vector");
    require(bus.write32(dataAddress, initial), "initialize invalid-TLB LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, invalidVirtualAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for invalid mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryHi,
                                         invalidVirtualAddress),
            "set virtual page for invalid TLB mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo0, 0U),
            "clear even-page valid bit in TLB mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear odd-page valid bit in TLB mapping");
    require(machine.stepCpu(), "LL establishes reservation before invalid TLB store");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "TLBWI installs invalid translation");
    require(machine.stepCpu(), "SW through invalid TLB entry raises TLB store exception");
    require(machine.cpu().hasLastException(), "CPU records invalid TLB store exception");
    require(machine.cpu().lastExceptionCode() == 3U,
            "CPU records TLB Store exception code for invalid entry");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU uses general exception vector for invalid TLB entry");
    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at general exception vector without reservation");

    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after invalid TLB store does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because invalid TLB store fault invalidated reservation");
}


void testCpuTlbInvalidLoadFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x368U;
    constexpr std::uint32_t initial = 0x55AA33CCU;
    constexpr std::uint64_t virtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before invalid TLB load");
    require(bus.write32(0x1004U, 0x42000002U), "write TLBWI for invalid mapping");
    require(bus.write32(0x1008U, 0x8D490000U), "write LW through invalid TLB mapping");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at TLB invalid vector");
    require(bus.write32(dataAddress, initial), "initialize invalid-TLB LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, virtualAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for invalid mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryHi, virtualAddress),
            "set virtual page for invalid TLB mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo0, 0U),
            "install invalid even-page TLB entry");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear odd-page TLB entry");

    require(machine.stepCpu(), "LL establishes reservation before invalid TLB load");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "TLBWI installs invalid translation");
    require(machine.stepCpu(), "LW through invalid TLB entry raises invalid exception");
    require(machine.cpu().hasLastException(), "CPU records TLB invalid load exception");
    require(machine.cpu().lastExceptionCode() == 2U,
            "CPU records TLB Load exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU uses general exception vector for TLB invalid load");
    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at exception vector without reservation");

    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after TLB invalid load fault does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because TLB invalid load fault invalidated reservation");
}




void testCpuTlbLoadMissInBranchDelaySlotInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x378U;
    constexpr std::uint32_t initial = 0x1A2B3C4DU;
    constexpr std::uint64_t branchTarget = 0xFFFFFFFF80002000ULL;
    constexpr std::uint64_t unmappedAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before delay-slot TLB load miss");
    require(bus.write32(0x1004U, 0x02000008U), "write JR r16 before delay-slot TLB load miss");
    require(bus.write32(0x1008U, 0x8D490000U), "write LW in JR delay slot");
    require(bus.write32(0x000U, 0xE1090000U), "write SC at TLB refill vector");
    require(bus.write32(dataAddress, initial), "initialize delay-slot TLB LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, unmappedAddress);
    machine.cpu().setRegister(16U, branchTarget);
    require(machine.stepCpu(), "LL establishes reservation before delay-slot TLB fault");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "JR schedules branch before delay-slot TLB fault");
    require(machine.stepCpu(), "LW in branch delay slot raises TLB load miss");
    require(machine.cpu().hasLastException(), "CPU records delay-slot TLB load exception");
    require(machine.cpu().lastExceptionCode() == 2U,
            "CPU records TLB Load exception code in branch delay slot");
    require(machine.cpu().pc() == 0xFFFFFFFF80000000ULL,
            "CPU transfers to TLB refill vector after delay-slot load miss");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) == 0xFFFFFFFF80001004ULL,
            "CP0 EPC points to branch instruction for delay-slot TLB exception");
    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 31U)) != 0,
            "CP0 Cause sets branch-delay bit for delay-slot TLB exception");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kBadVAddr) == unmappedAddress,
            "CP0 BadVAddr records the unmapped delay-slot load address");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEntryHi) == unmappedAddress,
            "CP0 EntryHi records the unmapped delay-slot virtual page");

    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at refill vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after delay-slot TLB miss leaves reserved memory unchanged");
    require(machine.cpu().reg(9U) == 0U,
            "delay-slot TLB load miss invalidates LL reservation");
}

void testCpuTlbLoadMissInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x374U;
    constexpr std::uint32_t initial = 0x3C5A7E91U;
    constexpr std::uint64_t virtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before TLB load miss");
    require(bus.write32(0x1004U, 0x8D490000U), "write LW through unmapped TLB address");
    require(bus.write32(0x000U, 0xE1090000U), "write SC at TLB refill vector");
    require(bus.write32(dataAddress, initial), "initialize TLB-load-miss LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, virtualAddress);
    require(machine.stepCpu(), "LL establishes reservation before TLB load miss");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "LW through unmapped TLB entry raises refill exception");
    require(machine.cpu().hasLastException(), "CPU records TLB load-miss exception");
    require(machine.cpu().lastExceptionCode() == 2U,
            "CPU records TLB Load exception code for data access");
    require(machine.cpu().pc() == 0xFFFFFFFF80000000ULL,
            "CPU transfers to TLB refill vector after data load miss");

    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at refill vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after TLB data load miss leaves reserved memory unchanged");
    require(machine.cpu().reg(9U) == 0U,
            "TLB data load miss invalidates LL reservation");
}

void testCpuTlbFetchMissInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x36CU;
    constexpr std::uint32_t initial = 0xA55A3CC3U;
    constexpr std::uint64_t virtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before TLB instruction-fetch miss");
    require(bus.write32(0x1004U, 0x02000008U), "write JR r16 to unmapped virtual address");
    require(bus.write32(0x1008U, 0x00000000U), "write JR delay-slot NOP");
    require(bus.write32(0x000U, 0xE1090000U), "write SC at TLB refill vector");
    require(bus.write32(dataAddress, initial), "initialize TLB-fetch-miss LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(16U, virtualAddress);
    require(machine.stepCpu(), "LL establishes reservation before TLB instruction-fetch miss");
    require(machine.stepCpu(), "JR schedules branch to unmapped virtual address");
    require(machine.stepCpu(), "JR delay slot completes before TLB fetch");
    require(machine.cpu().pc() == virtualAddress,
            "CPU reaches unmapped virtual address after JR delay slot");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "instruction fetch through unmapped TLB address raises refill exception");
    require(machine.cpu().hasLastException(), "CPU records TLB instruction-fetch exception");
    require(machine.cpu().lastExceptionCode() == 2U,
            "CPU records TLB Load exception code for instruction fetch");
    require(machine.cpu().pc() == 0xFFFFFFFF80000000ULL,
            "CPU transfers to TLB refill vector after instruction-fetch miss");

    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at refill vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after TLB instruction-fetch miss leaves reserved memory unchanged");
    require(machine.cpu().reg(9U) == 0U,
            "TLB instruction-fetch exception invalidates LL reservation");
}


void testCpuTlbInvalidFetchFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x370U;
    constexpr std::uint32_t initial = 0x6A5B4C3DU;
    constexpr std::uint64_t virtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before invalid TLB fetch");
    require(bus.write32(0x1004U, 0x42000002U), "write TLBWI for invalid fetch mapping");
    require(bus.write32(0x1008U, 0x02000008U), "write JR r16 to invalid TLB page");
    require(bus.write32(0x100CU, 0x00000000U), "write JR delay-slot NOP");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at TLB invalid vector");
    require(bus.write32(dataAddress, initial), "initialize invalid-TLB-fetch LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(16U, virtualAddress);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for invalid fetch mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryHi, virtualAddress),
            "set virtual page for invalid fetch mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo0, 0U),
            "install invalid even-page fetch mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear odd-page fetch mapping");

    require(machine.stepCpu(), "LL establishes reservation before invalid TLB fetch");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "TLBWI installs invalid instruction mapping");
    require(machine.stepCpu(), "JR schedules branch to invalid TLB page");
    require(machine.stepCpu(), "JR delay slot completes before invalid TLB fetch");
    require(machine.cpu().pc() == virtualAddress,
            "CPU reaches invalid virtual address after JR delay slot");
    require(machine.stepCpu(), "instruction fetch through invalid TLB entry raises invalid exception");
    require(machine.cpu().hasLastException(), "CPU records TLB invalid instruction-fetch exception");
    require(machine.cpu().lastExceptionCode() == 2U,
            "CPU records TLB Load exception code for invalid instruction fetch");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers to general vector after invalid TLB instruction fetch");

    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at general vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after invalid TLB instruction fetch leaves reserved memory unchanged");
    require(machine.cpu().reg(9U) == 0U,
            "TLB invalid instruction-fetch exception invalidates LL reservation");
}

void testCpuTlbModifiedStoreFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x368U;
    constexpr std::uint32_t initial = 0x55AA33CCU;
    constexpr std::uint64_t virtualAddress = 0x00400000ULL;

    require(bus.write32(0x1000U, 0xC1090000U), "write LL before modified TLB store");
    require(bus.write32(0x1004U, 0x42000002U), "write TLBWI for clean mapping");
    require(bus.write32(0x1008U, 0xAD4B0000U), "write SW through clean TLB mapping");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at TLB modification vector");
    require(bus.write32(dataAddress, initial), "initialize modified-TLB LL/SC target");

    machine.cpu().reset(0xFFFFFFFF80001000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(10U, virtualAddress);
    machine.cpu().setRegister(11U, 0xA5A5A5A5U);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kIndex, 0U),
            "select TLB entry for clean mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryHi, virtualAddress),
            "set virtual page for clean TLB mapping");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo0, 2U),
            "set valid but clean even-page TLB entry");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear odd-page TLB entry");

    require(machine.stepCpu(), "LL establishes reservation before modified TLB store");
    machine.cpu().setTlbEnabled(true);
    require(machine.stepCpu(), "TLBWI installs valid clean translation");
    require(machine.stepCpu(), "SW through clean TLB entry raises modification exception");
    require(machine.cpu().hasLastException(), "CPU records TLB modification exception");
    require(machine.cpu().lastExceptionCode() == 1U,
            "CPU records TLB Modification exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU uses general exception vector for TLB modification");
    machine.cpu().setTlbEnabled(false);
    require(machine.stepCpu(), "SC executes at exception vector without reservation");

    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after TLB modification fault does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because TLB modification fault invalidated reservation");
}


void testCpuDoublewordLoadLinkedStoreConditional() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x280U;
    constexpr std::uint64_t initial = 0x1122334455667788ULL;
    const std::uint32_t program[] = {
        0xD1090000U, // LLD t1,0(t0)
        0xF1090000U, // SCD t1,0(t0)
        0xD10A0000U, // LLD t2,0(t0)
        0x240B0055U, // ADDIU t3,zero,0x55
        0xAD0B0000U, // SW t3,0(t0), invalidates reservation
        0xF10A0000U  // SCD t2,0(t0), must fail
    };
    for (std::uint32_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
        require(bus.write32(i * 4U, program[i]), "write LLD/SCD test program");
    require(bus.write64(dataAddress, initial), "initialize LLD/SCD target doubleword");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LLD loads linked doubleword");
    require(machine.cpu().reg(9U) == initial, "LLD loads full 64-bit value");
    require(machine.stepCpu(), "SCD succeeds with matching 64-bit reservation");
    std::uint64_t value = 0;
    require(bus.read64(dataAddress, value) && value == initial,
            "successful SCD writes the reserved doubleword");
    require(machine.cpu().reg(9U) == 1U, "successful SCD writes one to rt");
    require(machine.stepCpu(), "second LLD establishes a reservation");
    require(machine.stepCpu(), "prepare value before intervening store");
    require(machine.stepCpu(), "ordinary SW invalidates 64-bit reservation");
    require(machine.stepCpu(), "SCD fails after intervening store");
    require(bus.read64(dataAddress, value) && value == 0x0000005555667788ULL,
            "failed SCD leaves intervening word store intact");
    require(machine.cpu().reg(10U) == 0U, "failed SCD writes zero to rt");
}


void testCpuLoadLinkedStoreConditionalDetectsPiDmaWrite() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    std::vector<std::uint8_t> rom(0x48U, 0U);
    rom[0] = 0x80U;
    rom[1] = 0x37U;
    rom[2] = 0x12U;
    rom[3] = 0x40U;
    rom[0x40U] = 0xA1U;
    rom[0x41U] = 0xB2U;
    rom[0x42U] = 0xC3U;
    rom[0x43U] = 0xD4U;
    require(bus.loadCartridge(rom.data(), rom.size()),
            "load cartridge payload for PI DMA LL/SC test");

    constexpr std::uint32_t target = 0x300U;
    require(bus.write32(target, 0x12345678U),
            "initialize LL/SC target before PI DMA");

    // LL t1, 0(t0); SC t1, 0(t0)
    require(bus.write32(0x000U, 0xC1090000U),
            "write LL before PI DMA");
    require(bus.write32(0x004U, 0xE1090000U),
            "write SC after PI DMA");
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, target);
    require(machine.stepCpu(), "LL establishes reservation before PI DMA");

    require(bus.write32(Bus::kPiDramAddr, target),
            "set PI DMA destination to reserved granule");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "set PI DMA source to cartridge payload");
    require(bus.write32(Bus::kPiWriteLength, 3U),
            "PI DMA overwrites reserved granule between LL and SC");

    std::uint32_t dmaValue = 0U;
    require(bus.read32(target, dmaValue) && dmaValue == 0xA1B2C3D4U,
            "PI DMA changes the reserved RDRAM word");

    require(machine.stepCpu(), "SC executes after PI DMA changed its reservation");
    require(cpu.reg(9U) == 0U,
            "SC fails after PI DMA writes within the reserved 16-byte granule");
    require(bus.read32(target, dmaValue) && dmaValue == 0xA1B2C3D4U,
            "failed SC does not overwrite the PI DMA payload");
}


void testCpuLoadLinkedStoreConditionalDetectsSpDmaWrite() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    constexpr std::uint32_t target = 0x340U;
    constexpr std::uint32_t spSource = Bus::kSpDmemBase + 0x80U;

    const std::uint32_t program[] = {
        0xC1090000U, // LL t1,0(t0)
        0xE1090000U  // SC t1,0(t0)
    };
    require(bus.write32(0x000U, program[0]), "write LL before SP DMA");
    require(bus.write32(0x004U, program[1]), "write SC after SP DMA");
    require(bus.write32(target, 0x11223344U),
            "initialize LL/SC target before SP DMA");
    require(bus.write8(spSource + 0U, 0xA1U), "seed SP DMEM byte 0");
    require(bus.write8(spSource + 1U, 0xB2U), "seed SP DMEM byte 1");
    require(bus.write8(spSource + 2U, 0xC3U), "seed SP DMEM byte 2");
    require(bus.write8(spSource + 3U, 0xD4U), "seed SP DMEM byte 3");
    require(bus.write8(spSource + 4U, 0xE5U), "seed SP DMEM byte 4");
    require(bus.write8(spSource + 5U, 0xF6U), "seed SP DMEM byte 5");
    require(bus.write8(spSource + 6U, 0x17U), "seed SP DMEM byte 6");
    require(bus.write8(spSource + 7U, 0x28U), "seed SP DMEM byte 7");

    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, target);
    require(machine.stepCpu(), "LL establishes reservation before SP DMA");

    require(bus.write32(Bus::kSpMemAddr, 0x80U),
            "set SP DMA source to DMEM");
    require(bus.write32(Bus::kSpDramAddr, target),
            "set SP DMA destination to reserved RDRAM granule");
    require(bus.write32(Bus::kSpWriteLength, 0U),
            "SP DMA copies one aligned eight-byte block to RDRAM");

    std::uint32_t dmaValue = 0U;
    require(bus.read32(target, dmaValue) && dmaValue == 0xA1B2C3D4U,
            "SP DMA changes the reserved RDRAM word");

    require(machine.stepCpu(), "SC executes after SP DMA changed its reservation");
    require(cpu.reg(9U) == 0U,
            "SC fails after SP DMA writes within the reserved 16-byte granule");
    require(bus.read32(target, dmaValue) && dmaValue == 0xA1B2C3D4U,
            "failed SC does not overwrite the SP DMA payload");
}


void testCpuLoadLinkedStoreConditionalIgnoresUnrelatedBusWrites() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2C0U;
    constexpr std::uint32_t unrelatedAddress = 0x400U;
    const std::uint32_t program[] = {0xC1090000U, 0xE1090000U}; // LL / SC
    for (std::uint32_t i = 0; i < 2U; ++i)
        require(bus.write32(i * 4U, program[i]), "write unrelated-write LL/SC program");
    require(bus.write32(dataAddress, 0xAABBCCDDU), "initialize LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes reservation");
    require(bus.write32(unrelatedAddress, 0x55667788U),
            "external bus agent writes outside the reserved 16-byte granule");
    require(machine.stepCpu(), "SC executes after unrelated external write");
    std::uint32_t value = 0U;
    require(bus.read32(dataAddress, value) && value == 0xAABBCCDDU,
            "unrelated write does not alter reserved word");
    require(machine.cpu().reg(9U) == 1U,
            "SC succeeds when only an unrelated reservation granule changed");
}

void testCpuLoadLinkedStoreConditionalDetectsWritesInSameGranule() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2C0U;
    const std::uint32_t program[] = {0xC1090000U, 0xE1090000U}; // LL / SC
    for (std::uint32_t i = 0; i < 2U; ++i)
        require(bus.write32(i * 4U, program[i]), "write same-granule LL/SC program");
    require(bus.write32(dataAddress, 0xAABBCCDDU), "initialize same-granule LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes same-granule reservation");
    require(bus.write32(dataAddress + 8U, 0x55667788U),
            "external agent writes a different word in the reserved 16-byte granule");
    require(machine.stepCpu(), "SC executes after same-granule external write");
    std::uint32_t value = 0U;
    require(bus.read32(dataAddress, value) && value == 0xAABBCCDDU,
            "failed SC leaves reserved word unchanged");
    require(machine.cpu().reg(9U) == 0U,
            "SC fails when another word in the reservation granule changes");
}

void testCpuLoadLinkedStoreConditionalDetectsBusWrites() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2C0U;
    constexpr std::uint32_t initial = 0xAABBCCDDU;
    const std::uint32_t program[] = {
        0xC1090000U, // LL t1,0(t0)
        0xE1090000U  // SC t1,0(t0)
    };
    for (std::uint32_t i = 0; i < 2U; ++i)
        require(bus.write32(i * 4U, program[i]), "write external bus LL/SC program");
    require(bus.write32(dataAddress, initial), "initialize external bus LL/SC word");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes reservation before external bus write");
    require(bus.write32(dataAddress, 0x55667788U),
            "external bus agent changes reserved RDRAM word");
    require(machine.stepCpu(), "SC executes after external bus write");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == 0x55667788U,
            "SC does not overwrite data changed by external bus agent");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure after external RDRAM write epoch changes");
}

void testCpuExceptionInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2E0U;
    constexpr std::uint32_t initial = 0x12345678U;
    require(bus.write32(0x000U, 0xC1090000U), "write LL before exception");
    require(bus.write32(0x004U, 0x7000003FU), "write reserved instruction to raise exception");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at general exception vector");
    require(bus.write32(dataAddress, initial), "initialize exception LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes reservation before exception");
    require(machine.stepCpu(), "reserved instruction raises and records exception");
    require(machine.cpu().hasLastException(), "CPU records exception after LL");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to general exception vector");
    require(machine.stepCpu(), "SC executes at exception vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after exception does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because exception invalidated reservation");
}

void testCpuInterruptInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2F0U;
    constexpr std::uint32_t initial = 0x87654321U;
    require(bus.write32(0x000U, 0xC1090000U), "write LL before interrupt");
    require(bus.write32(0x004U, 0xE1090000U), "write SC after interrupt");
    require(bus.write32(0x180U, 0xE1090000U), "write SC at interrupt exception vector");
    require(bus.write32(dataAddress, initial), "initialize interrupt LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes reservation before interrupt");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus, 0x101ULL),
            "enable global and software interrupt mask in CP0 Status");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kCause, 0x100ULL),
            "assert software interrupt pending in CP0 Cause");
    require(machine.stepCpu(), "CPU accepts pending interrupt before SC");
    require(machine.cpu().lastExceptionCode() == 0U,
            "CPU records Interrupt exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to general interrupt vector");
    require(machine.stepCpu(), "SC executes at interrupt vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after interrupt does not modify reserved memory");
    require(machine.cpu().reg(9U) == 0U,
            "SC reports failure because interrupt invalidated reservation");
}

void testCpuMemoryFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x2F8U;
    constexpr std::uint32_t initial = 0xCAFEBABEU;
    require(bus.write32(0x000U, 0xC10A0000U), "write LL before memory fault");
    require(bus.write32(0x004U, 0x8D2A0000U), "write misaligned LW to raise address exception");
    require(bus.write32(0x180U, 0xE10A0000U), "write SC at memory-fault exception vector");
    require(bus.write32(dataAddress, initial), "initialize memory-fault LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(9U, dataAddress + 1U);
    require(machine.stepCpu(), "LL establishes reservation before memory fault");
    require(machine.stepCpu(), "misaligned LW raises and records address exception");
    require(machine.cpu().hasLastException(), "CPU records memory access exception after LL");
    require(machine.cpu().lastExceptionCode() == 4U,
            "CPU records Address Load exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to memory-fault exception vector");
    require(machine.stepCpu(), "SC executes at memory-fault vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after memory fault does not modify reserved memory");
    require(machine.cpu().reg(10U) == 0U,
            "SC reports failure because memory fault invalidated reservation");
}


void testCpuBusDataFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x300U;
    constexpr std::uint32_t unmappedAddress = 0x05000000U;
    constexpr std::uint32_t initial = 0x13579BDFU;
    require(bus.write32(0x000U, 0xC10A0000U), "write LL before bus data fault");
    require(bus.write32(0x004U, 0x8D2B0000U), "write LW from unmapped address");
    require(bus.write32(0x180U, 0xE10A0000U), "write SC at bus data exception vector");
    require(bus.write32(dataAddress, initial), "initialize bus-fault LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(9U, unmappedAddress);
    require(machine.stepCpu(), "LL establishes reservation before bus data fault");
    require(machine.stepCpu(), "unmapped LW raises bus data exception");
    require(machine.cpu().hasLastException(), "CPU records bus data exception after LL");
    require(machine.cpu().lastExceptionCode() == 7U,
            "CPU records Bus Data exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to bus data exception vector");
    require(machine.stepCpu(), "SC executes at bus data vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after bus data fault does not modify reserved memory");
    require(machine.cpu().reg(10U) == 0U,
            "SC reports failure because bus data fault invalidated reservation");
}

void testCpuDataAddressErrorPrecedesTlbFault() {
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        constexpr std::uint64_t badAddress = 0x00400001ULL;
        require(bus.write32(0x1000U, 0x8D490001U), "write unaligned LW to unmapped virtual page");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        machine.cpu().setRegister(10U, 0x00400000U);
        machine.cpu().setTlbEnabled(true);
        require(machine.stepCpu(), "unaligned LW raises address error before TLB lookup");
        require(machine.cpu().lastExceptionCode() == 4U,
                "unaligned LW reports Address Load instead of TLB Load");
        require(machine.cpu().cp0().read(m64plus::n64::Cp0::kBadVAddr) == badAddress,
                "unaligned LW records its effective virtual address");
    }
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        constexpr std::uint64_t badAddress = 0x00400001ULL;
        require(bus.write32(0x1000U, 0xAD4B0001U), "write unaligned SW to unmapped virtual page");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        machine.cpu().setRegister(10U, 0x00400000U);
        machine.cpu().setRegister(11U, 0xA5A5A5A5U);
        machine.cpu().setTlbEnabled(true);
        require(machine.stepCpu(), "unaligned SW raises address error before TLB lookup");
        require(machine.cpu().lastExceptionCode() == 5U,
                "unaligned SW reports Address Store instead of TLB Store");
        require(machine.cpu().cp0().read(m64plus::n64::Cp0::kBadVAddr) == badAddress,
                "unaligned SW records its effective virtual address");
    }
}


void testCpuJalrUnalignedTargetFaultsAfterDelaySlot() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint64_t target = 0xFFFFFFFF80000022ULL;
    require(bus.write32(0x000U, 0x0200F809U), "write JALR r31,r16 with unaligned target");
    require(bus.write32(0x004U, 0x24091234U), "write ADDIU in JALR delay slot");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(16U, target);

    require(machine.stepCpu(), "JALR schedules its unaligned target");
    require(!machine.cpu().hasLastException(), "JALR does not fault before its delay slot");
    require(machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
            "JALR enters its delay slot before transferring to the target");
    require(machine.cpu().reg(31U) == 0xFFFFFFFF80000008ULL,
            "JALR writes the return address before its delay slot");

    require(machine.stepCpu(), "JALR delay slot executes before target fetch");
    require(machine.cpu().reg(9U) == 0x1234U,
            "JALR delay-slot instruction completes before the address error");
    require(machine.cpu().pc() == target,
            "JALR transfers to the original unaligned target after the delay slot");
    require(machine.stepCpu(), "unaligned JALR target raises fetch Address Load");
    require(machine.cpu().lastExceptionCode() == 4U,
            "unaligned JALR target raises Address Load");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kBadVAddr) == target,
            "BadVAddr records the unaligned JALR target");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) == target,
            "EPC identifies the target fetch, not the JALR instruction");
    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 31U)) == 0U,
            "target-fetch Address Load does not set Cause.BD");
}

void testCpuNonCanonicalInstructionAddressRaisesAddressLoad() {
    N64Machine machine;
    constexpr std::uint64_t invalidPc = 0x0000000180000000ULL;
    machine.cpu().reset(invalidPc);

    require(machine.stepCpu(), "non-canonical instruction address raises an exception");
    require(machine.cpu().hasLastException(), "CPU records instruction address exception");
    require(machine.cpu().lastExceptionCode() == 4U,
            "non-canonical instruction fetch raises Address Load, not Bus Instruction");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kBadVAddr) == invalidPc,
            "BadVAddr records the non-canonical instruction address");
}

void testCpuBusInstructionFaultInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x320U;
    constexpr std::uint32_t initial = 0x2468ACE0U;
    require(bus.write32(0x000U, 0xC1080000U), "write LL before bus instruction fault");
    require(bus.write32(0x004U, 0x01200008U), "write JR to unmapped instruction address");
    require(bus.write32(0x008U, 0x00000000U), "write JR delay-slot NOP");
    require(bus.write32(0x180U, 0xE1080000U), "write SC at bus instruction exception vector");
    require(bus.write32(dataAddress, initial), "initialize bus-instruction LL/SC target");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, dataAddress);
    machine.cpu().setRegister(9U, 0xFFFFFFFF85000000ULL);
    require(machine.stepCpu(), "LL establishes reservation before bus instruction fault");
    require(machine.stepCpu(), "JR schedules unmapped instruction address");
    require(machine.stepCpu(), "JR delay slot executes before instruction fetch fault");
    require(machine.stepCpu(), "unmapped instruction fetch raises bus instruction exception");
    require(machine.cpu().hasLastException(), "CPU records bus instruction exception after LL");
    require(machine.cpu().lastExceptionCode() == 6U,
            "CPU records Bus Instruction exception code");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "CPU transfers control to bus instruction exception vector");
    require(machine.stepCpu(), "SC executes at bus instruction vector without reservation");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after bus instruction fault does not modify reserved memory");
    require(machine.cpu().reg(10U) == 0U,
            "SC reports failure because bus instruction fault invalidated reservation");
}

void testCpuSignedArithmeticAndImmediateComparisons() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x20080007U, // ADDI t0,zero,7
        0x29090008U, // SLTI t1,t0,8
        0x2D0A0008U, // SLTIU t2,t0,8
        0x610BFFFEU, // DADDI t3,t0,-2
        0x010B602CU, // DADD t4,t0,t3
        0x010B682EU  // DSUB t5,t0,t3
    };
    for (std::uint32_t i = 0; i < 6U; ++i)
        require(bus.write32(i * 4U, program[i]), "load signed arithmetic program");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                           m64plus::n64::Cp0::kStatusKx),
            "enable Kernel 64-bit mode for MIPS III instruction test");
    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "execute signed arithmetic instruction");
    require(machine.cpu().reg(8U) == 7U, "ADDI writes a signed 32-bit result");
    require(machine.cpu().reg(9U) == 1U, "SLTI compares signed operands");
    require(machine.cpu().reg(10U) == 1U, "SLTIU compares unsigned operands");
    require(machine.cpu().reg(11U) == 5U, "DADDI sign-extends its immediate");
    require(machine.cpu().reg(12U) == 12U, "DADD computes a 64-bit signed sum");
    require(machine.cpu().reg(13U) == 2U, "DSUB computes a 64-bit signed difference");

    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, 0x7FFFFFFFULL);
    require(bus.write32(0U, 0x21090001U), "write overflowing ADDI instruction");
    require(machine.stepCpu(), "ADDI overflow is handled by exception path");
    require(machine.cpu().hasLastException() &&
            machine.cpu().lastExceptionCode() == 12U,
            "ADDI overflow raises Integer Overflow exception");

    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                           m64plus::n64::Cp0::kStatusKx),
            "enable Kernel 64-bit mode for MIPS III instruction test");
    machine.cpu().setRegister(8U, 0x7FFFFFFFFFFFFFFFULL);
    require(bus.write32(0U, 0x61090001U), "write overflowing DADDI instruction");
    require(machine.stepCpu(), "DADDI overflow is handled by exception path");
    require(machine.cpu().hasLastException() &&
            machine.cpu().lastExceptionCode() == 12U,
            "DADDI overflow raises Integer Overflow exception");
}

void testCpuUnalignedWordMemoryOperations() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t initialMemory = 0x11223344U;
    const std::uint64_t initialRegister = 0xFFFFFFFFAABBCCDDULL;
    const std::uint32_t offsets[] = {0U, 1U, 2U, 3U};
    const std::uint64_t expectedLwl[] = {
        0x0000000011223344ULL, 0x00000000223344DDULL,
        0x000000003344CCDDULL, 0x0000000044BBCCDDULL
    };
    const std::uint64_t expectedLwr[] = {
        0xFFFFFFFFAABBCC11ULL, 0xFFFFFFFFAABB1122ULL,
        0xFFFFFFFFAA112233ULL, 0x0000000011223344ULL
    };
    const std::uint32_t expectedSwl[] = {
        0xAABBCCDDU, 0x11AABBCCU, 0x1122AABBU, 0x112233AAU
    };
    const std::uint32_t expectedSwr[] = {
        0xDD223344U, 0xCCDD3344U, 0xBBCCDD44U, 0xAABBCCDDU
    };

    for (std::uint32_t offset : offsets) {
        const std::uint32_t immediate = offset;
        require(bus.write32(0U, initialMemory), "initialize unaligned load memory");
        require(bus.write32(4U, 0x88090000U | immediate), "write LWL instruction");
        machine.cpu().reset(0xFFFFFFFF80000004ULL);
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute LWL for each byte offset");
        require(machine.cpu().reg(9U) == expectedLwl[offset],
                "LWL produces expected big-endian merge at every byte offset");

        require(bus.write32(4U, 0x98090000U | immediate), "write LWR instruction");
        machine.cpu().reset(0xFFFFFFFF80000004ULL);
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute LWR for each byte offset");
        require(machine.cpu().reg(9U) == expectedLwr[offset],
                "LWR produces expected big-endian merge at every byte offset");

        std::uint32_t stored = 0;
        require(bus.write32(0U, initialMemory), "reset SWL memory");
        require(bus.write32(4U, 0xA8090000U | immediate), "write SWL instruction");
        machine.cpu().reset(0xFFFFFFFF80000004ULL);
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute SWL for each byte offset");
        require(bus.read32(0U, stored) && stored == expectedSwl[offset],
                "SWL preserves untouched bytes at every byte offset");

        require(bus.write32(0U, initialMemory), "reset SWR memory");
        require(bus.write32(4U, 0xB8090000U | immediate), "write SWR instruction");
        machine.cpu().reset(0xFFFFFFFF80000004ULL);
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute SWR for each byte offset");
        require(bus.read32(0U, stored) && stored == expectedSwr[offset],
                "SWR preserves untouched bytes at every byte offset");
    }
}

 
void testCpuUnalignedDoublewordMemoryOperations() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint64_t initialMemory = 0x1122334455667788ULL;
    const std::uint64_t initialRegister = 0xA1A2A3A4A5A6A7A8ULL;
    const std::uint32_t offsets[] = {0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U};
    const std::uint64_t expectedLdl[] = {
        0x1122334455667788ULL, 0x22334455667788A8ULL,
        0x334455667788A7A8ULL, 0x4455667788A6A7A8ULL,
        0x55667788A5A6A7A8ULL, 0x667788A4A5A6A7A8ULL,
        0x7788A3A4A5A6A7A8ULL, 0x88A2A3A4A5A6A7A8ULL
    };
    const std::uint64_t expectedLdr[] = {
        0xA1A2A3A4A5A6A711ULL, 0xA1A2A3A4A5A61122ULL,
        0xA1A2A3A4A5112233ULL, 0xA1A2A3A411223344ULL,
        0xA1A2A31122334455ULL, 0xA1A2112233445566ULL,
        0xA111223344556677ULL, 0x1122334455667788ULL
    };
    const std::uint64_t expectedSdl[] = {
        0xA1A2A3A4A5A6A7A8ULL, 0x11A1A2A3A4A5A6A7ULL,
        0x1122A1A2A3A4A5A6ULL, 0x112233A1A2A3A4A5ULL,
        0x11223344A1A2A3A4ULL, 0x1122334455A1A2A3ULL,
        0x112233445566A1A2ULL, 0x11223344556677A1ULL
    };
    const std::uint64_t expectedSdr[] = {
        0xA822334455667788ULL, 0xA7A8334455667788ULL,
        0xA6A7A84455667788ULL, 0xA5A6A7A855667788ULL,
        0xA4A5A6A7A8667788ULL, 0xA3A4A5A6A7A87788ULL,
        0xA2A3A4A5A6A7A888ULL, 0xA1A2A3A4A5A6A7A8ULL
    };

    for (std::uint32_t offset : offsets) {
        std::uint64_t loaded = 0;
        require(bus.write64(0U, initialMemory), "initialize LDL/LDR memory");
        require(bus.write32(0x1000U, 0x68090000U | offset), "write LDL instruction");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute LDL at each byte offset");
        require(machine.cpu().reg(9U) == expectedLdl[offset],
                "LDL merges expected big-endian bytes at every offset");

        require(bus.write32(0x1000U, 0x6C090000U | offset), "write LDR instruction");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute LDR at each byte offset");
        require(machine.cpu().reg(9U) == expectedLdr[offset],
                "LDR merges expected big-endian bytes at every offset");

        require(bus.write64(0U, initialMemory), "reset SDL memory");
        require(bus.write32(0x1000U, 0xB0090000U | offset), "write SDL instruction");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute SDL at each byte offset");
        require(bus.read64(0U, loaded) && loaded == expectedSdl[offset],
                "SDL preserves untouched bytes at every offset");

        require(bus.write64(0U, initialMemory), "reset SDR memory");
        require(bus.write32(0x1000U, 0xB4090000U | offset), "write SDR instruction");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(9U, initialRegister);
        require(machine.stepCpu(), "execute SDR at each byte offset");
        require(bus.read64(0U, loaded) && loaded == expectedSdr[offset],
                "SDR preserves untouched bytes at every offset");
    }
}

void testCpuUnalignedMergeOperationsRespectTlbFaults() {
    struct Case {
        std::uint32_t instruction;
        std::uint8_t expectedException;
        const char* name;
    };
    constexpr Case cases[] = {
        {0x69090001U, 2U, "LDL"}, // base=$t0, target=$t1
        {0x6D090001U, 2U, "LDR"}, // base=$t0, target=$t1
        {0xB1090001U, 3U, "SDL"}, // base=$t0, source=$t1
        {0xB5090001U, 3U, "SDR"}  // base=$t0, source=$t1
    };
    for (const Case& test : cases) {
        N64Machine machine;
        require(machine.bus().write32(0x1000U, test.instruction),
                "write unaligned merge operation for TLB fault test");
        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80001000ULL);
        cpu.setRegister(8U, 0x00400000U);
        cpu.setRegister(9U, 0xA1A2A3A4A5A6A7A8ULL);
        cpu.setTlbEnabled(true);
        require(machine.stepCpu(), "execute unaligned merge operation through unmapped TLB page");
        require(cpu.hasLastException() &&
                    cpu.lastExceptionCode() == test.expectedException,
                test.name);
        require(cpu.cp0().read(m64plus::n64::Cp0::kBadVAddr) == 0x00400001U,
                "unaligned merge TLB fault records the original effective virtual address");
    }
}

void testCpuUnalignedDoublewordMemoryBoundaryFaults() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint64_t sentinel = 0xA1A2A3A4A5A6A7A8ULL;
    const std::uint32_t opcodes[] = {
        0x69090000U, // LDL base=$t0
        0x6D090000U, // LDR base=$t0
        0xB1090000U, // SDL base=$t0
        0xB5090000U  // SDR base=$t0
    };
    std::uint64_t lastValidWord = 0;
    require(bus.write64(0x007FFFF8U, 0x1122334455667788ULL),
            "initialize final valid RDRAM doubleword");
    for (std::uint32_t opcode : opcodes) {
        require(bus.write32(0x1000U, opcode), "write boundary access instruction");
        machine.cpu().reset(0xFFFFFFFF80001000ULL);
        require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                                m64plus::n64::Cp0::kStatusKx),
                "enable Kernel 64-bit mode for doubleword instruction test");
        machine.cpu().setRegister(8U, 0x00800000ULL);
        machine.cpu().setRegister(9U, sentinel);
        require(machine.stepCpu(), "boundary access raises a handled CPU exception");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 7U,
                "unaligned doubleword access beyond RDRAM reports BusData");
        require(machine.cpu().reg(9U) == sentinel,
                "failed doubleword access does not modify target register");
        require(bus.read64(0x007FFFF8U, lastValidWord) &&
                lastValidWord == 0x1122334455667788ULL,
                "failed doubleword access does not corrupt final valid RDRAM word");
    }
}

void testCpuRunnerHonorsInstructionBudgetAndStopsAtBudget() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x24080001U, // ADDIU t0,zero,1
        0x25080001U, // ADDIU t0,t0,1
        0x25080001U, // ADDIU t0,t0,1
        0x25080001U  // ADDIU t0,t0,1
    };
    for (std::uint32_t i = 0; i < 4U; ++i)
        require(bus.write32(i * 4U, program[i]), "load bounded CPU runner program");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.runCpuInstructions(0U) == 0U,
            "zero CPU instruction budget executes nothing");
    require(machine.cpu().instructionsExecuted() == 0U,
            "zero budget leaves CPU instruction counter unchanged");
    require(machine.runCpuInstructions(2U) == 2U,
            "CPU runner executes exactly the requested first slice");
    require(machine.cpu().reg(8U) == 2U &&
            machine.cpu().pc() == 0xFFFFFFFF80000008ULL,
            "first CPU slice advances state by two instructions");
    require(machine.runCpuInstructions(1U) == 1U,
            "CPU runner executes the next bounded slice");
    require(machine.cpu().reg(8U) == 3U &&
            machine.cpu().pc() == 0xFFFFFFFF8000000CULL,
            "second CPU slice continues from prior PC");
    require(machine.runCpuInstructions(1U) == 1U,
            "CPU runner can execute final instruction in a slice");
    require(machine.cpu().reg(8U) == 4U,
            "CPU runner executes final instruction without exceeding budget");
}


void testCpuRejectsInvalidCop0ReservedFields() {
    const std::uint32_t invalidInstructions[] = {
        0x40086008U, // MFC0 with reserved bit 3 set
        0x40886008U, // MTC0 with reserved bit 3 set
        0x40086009U, // MFC0 with unsupported register select 1
        0x40886009U, // MTC0 with unsupported register select 1
        0x40886001U, // MTC0 with register select 1 and no reserved bits
        0x42000048U, // TLBP with reserved bit 6 set
        0x42000058U  // ERET with reserved bit 6 set
    };
    for (const std::uint32_t instruction : invalidInstructions) {
        N64Machine machine;
        require(machine.bus().write32(0U, instruction),
                "write COP0 instruction with reserved bits set");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.runCpuInstructions(1U) == 0U,
                "invalid COP0 reserved field raises an exception");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 10U,
                "invalid COP0 reserved field raises Reserved Instruction");
        require(machine.cpu().lastExceptionInstruction() == instruction,
                "CPU records invalid COP0 encoding");
        require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                "invalid COP0 encoding enters general exception vector");
    }
}

void testCpuCop1UnusableExceptionSetsCauseCoprocessorNumber() {
    N64Machine machine;
    require(machine.bus().write32(0U, 0x46000000U),
            "write a COP1 instruction while CU1 is disabled");
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(machine.stepCpu(), "COP1 instruction raises Coprocessor Unusable");
    require(cpu.hasLastException() &&
                cpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(m64plus::n64::ExceptionCode::CoprocessorUnusable),
            "COP1 with CU1 disabled raises Coprocessor Unusable");
    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(((cause >> 2U) & 0x1FULL) == 11U,
            "COP1 unusable exception records ExcCode 11");
    require(((cause >> 28U) & 3ULL) == 1ULL,
            "COP1 unusable exception records coprocessor number 1 in Cause.CE");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "COP1 unusable exception enters the general exception vector");
}


void testCpuCop1ReservedFormatRaisesReservedInstruction() {
    N64Machine machine;
    require(machine.bus().write32(0U, 0x46C00000U),
            "write a reserved COP1 format instruction while CU1 is enabled");
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for unimplemented COP1 test");
    require(machine.stepCpu(), "unimplemented COP1 instruction raises Reserved Instruction");
    require(cpu.hasLastException() &&
                cpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(m64plus::n64::ExceptionCode::ReservedInstruction),
            "reserved COP1 format raises Reserved Instruction with CU1 enabled");
    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(((cause >> 2U) & 0x1FULL) == 10U,
            "unimplemented COP1 instruction records ExcCode 10");
    require(((cause >> 28U) & 3ULL) == 0ULL,
            "Reserved Instruction does not report a false coprocessor number");
}


void testCpuCop1DoubleToWordConversionBoundsAndRounding() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convertWord = [](unsigned fs, unsigned fd) {
        return (0x11U << 26U) | (17U << 21U) | (fs << 11U) |
               (fd << 6U) | 0x24U;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);
    const auto runCase = [&](std::uint64_t sourceBits, std::uint32_t roundingMode,
                             std::uint32_t expectedResult,
                             std::uint32_t expectedFlags,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for CVT.W.D test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, roundingMode);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load CVT.W.D double source");
        require(bus.write32(4U, transfer(6U, 9U, 31U)),
                "set CVT.W.D rounding mode");
        require(bus.write32(8U, convertWord(1U, 2U)),
                "encode CVT.W.D");
        require(bus.write32(12U, cfc1Fcr31),
                "read FCR31 after CVT.W.D");
        require(bus.write32(16U, transfer(0U, 10U, 2U)),
                "read CVT.W.D integer result");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute CVT.W.D and inspect result/flags");
        if (cpu.hasLastException() ||
            static_cast<std::uint32_t>(cpu.reg(10U)) != expectedResult ||
            static_cast<std::uint32_t>(cpu.reg(2U)) != expectedFlags) {
            std::cerr << "CVT.W.D diagnostic: source=0x" << std::hex
                      << sourceBits << " rounding=0x" << roundingMode
                      << " result=0x" << static_cast<std::uint32_t>(cpu.reg(10U))
                      << " expectedResult=0x" << expectedResult
                      << " fcr31=0x" << static_cast<std::uint32_t>(cpu.reg(2U))
                      << " expectedFcr31=0x" << expectedFlags
                      << " exception=" << cpu.hasLastException()
                      << " code=0x" << static_cast<unsigned>(cpu.lastExceptionCode())
                      << std::dec << std::endl;
        }
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expectedResult &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFlags,
                description);
    };

    runCase(0xC1E0000000000000ULL, 0U, 0x80000000U, 0U,
            "CVT.W.D accepts the exact INT32_MIN boundary");
    runCase(0x41E0000000000000ULL, 0U, 0x80000000U, 0x00010040U,
            "CVT.W.D rejects +2^31 and sets Invalid Cause/Flag");
    runCase(0x4004000000000000ULL, 0U, 2U, 0x00001004U,
            "CVT.W.D nearest-even rounding sets Inexact Cause/Flag");
    runCase(0x4004000000000000ULL, 2U, 3U, 0x00001006U,
            "CVT.W.D obeys FCR31 round-toward-positive-infinity");
    runCase(0xC1E0000000200000ULL, 0U, 0x80000000U, 0x00010040U,
            "CVT.W.D rejects values below INT32_MIN and sets Invalid Cause/Flag");
    runCase(0xFFF0000000000000ULL, 0U, 0x80000000U, 0x00010040U,
            "CVT.W.D rejects negative infinity and sets Invalid Cause/Flag");
    runCase(0x7FF8000000000000ULL, 0U, 0x80000000U, 0x00010040U,
            "CVT.W.D rejects quiet NaN and sets Invalid Cause/Flag");
}


void testCpuCop1DoubleToWordEnabledInvalidTrap() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convertWord = [](unsigned fs, unsigned fd) {
        return (0x11U << 26U) | (17U << 21U) | (fs << 11U) |
               (fd << 6U) | 0x24U;
    };

    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for CVT.W.D Invalid trap");
    cpu.setRegister(8U, 0x7FF8000000000000ULL);
    cpu.setRegister(9U, 1U << 11U);
    cpu.setRegister(11U, 0x5A5AA5A5U);
    require(bus.write32(0U, transfer(5U, 8U, 1U)),
            "load quiet NaN double operand");
    require(bus.write32(4U, transfer(6U, 9U, 31U)),
            "enable Invalid exception in FCR31");
    require(bus.write32(8U, convertWord(1U, 2U)),
            "encode CVT.W.D with NaN operand");
    require(bus.write32(12U, transfer(0U, 11U, 2U)),
            "place destination read after CVT.W.D");
    require(machine.stepCpu() && machine.stepCpu(),
            "load NaN and enable Invalid trap");
    require(machine.stepCpu(), "execute CVT.W.D with Invalid enabled");

    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U,
            "enabled Invalid conversion raises Floating Point exception");
    require(cpu.lastExceptionEpc() == 8U &&
                cpu.pc() == 0xFFFFFFFF80000180ULL,
            "CVT.W.D Invalid trap records EPC and enters general vector");
    require(cpu.reg(11U) == 0x5A5AA5A5U,
            "instruction after enabled CVT.W.D trap does not execute");
}


void testCpuCop1WordToSingleAndDoubleConversions() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runSingle = [&](std::uint32_t source, std::uint32_t expectedBits,
                               std::uint32_t expectedFcr31,
                               const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for CVT.S.W");
        cpu.setRegister(8U, source);
        require(bus.write32(0U, transfer(4U, 8U, 1U)), "write CVT.S.W source");
        require(bus.write32(4U, convert(20U, 1U, 2U, 0x20U)),
                "encode CVT.S.W");
        require(bus.write32(8U, cfc1Fcr31), "read CVT.S.W FCR31");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read CVT.S.W result");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute CVT.S.W and inspect result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFcr31,
                description);
    };

    runSingle(16777216U, 0x4B800000U, 0U,
              "CVT.S.W exactly represents 2^24 without Inexact");
    runSingle(16777217U, 0x4B800000U, 0x00001004U,
              "CVT.S.W records Inexact when 2^24+1 loses precision");
    runSingle(static_cast<std::uint32_t>(-16777217), 0xCB800000U,
              0x00001004U,
              "CVT.S.W records Inexact for a negative non-representable integer");

    const auto runDouble = [&](std::int32_t source, std::uint64_t expectedBits,
                               const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for CVT.D.W");
        cpu.setRegister(8U, static_cast<std::uint32_t>(source));
        require(bus.write32(0U, transfer(4U, 8U, 1U)), "write CVT.D.W source");
        require(bus.write32(4U, convert(20U, 1U, 2U, 0x21U)),
                "encode CVT.D.W");
        require(bus.write32(8U, transfer(1U, 10U, 2U)),
                "read CVT.D.W double result");
        require(machine.runCpuInstructions(3U) == 3U,
                "execute CVT.D.W and inspect 64-bit result");
        require(!cpu.hasLastException() && cpu.reg(10U) == expectedBits,
                description);
    };

    runDouble(2147483647, 0x41DFFFFFFFC00000ULL,
              "CVT.D.W exactly converts INT32_MAX to double");
    runDouble(-2147483647, 0xC1DFFFFFFFC00000ULL,
              "CVT.D.W exactly converts negative INT32_MAX to double");
    runDouble(INT32_MIN, 0xC1E0000000000000ULL,
              "CVT.D.W exactly converts INT32_MIN to double");
}


void testCpuCop1DoubleToSingleHonorsRoundingMode() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint64_t sourceBits, unsigned roundingMode,
                             std::uint32_t expectedBits,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR for CVT.S.D rounding test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, roundingMode);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load double source for CVT.S.D");
        require(bus.write32(4U, transfer(6U, 9U, 31U)),
                "set FCR31 rounding mode for CVT.S.D");
        require(bus.write32(8U, convert(17U, 1U, 2U, 0x20U)),
                "encode CVT.S.D rounding test");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read CVT.S.D rounded result");
        require(bus.write32(16U, cfc1Fcr31),
                "read CVT.S.D FCR31 flags");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute CVT.S.D and inspect rounding result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) ==
                        (0x00001004U | roundingMode),
                description);
    };

    // Exact halfway values between 1.0f and its next representable value.
    runCase(0x3FF0000010000000ULL, 0U, 0x3F800000U,
            "CVT.S.D positive halfway uses nearest-even");
    runCase(0x3FF0000010000000ULL, 1U, 0x3F800000U,
            "CVT.S.D positive halfway rounds toward zero");
    runCase(0x3FF0000010000000ULL, 2U, 0x3F800001U,
            "CVT.S.D positive halfway rounds toward +infinity");
    runCase(0x3FF0000010000000ULL, 3U, 0x3F800000U,
            "CVT.S.D positive halfway rounds toward -infinity");
    runCase(0xBFF0000010000000ULL, 0U, 0xBF800000U,
            "CVT.S.D negative halfway uses nearest-even");
    runCase(0xBFF0000010000000ULL, 1U, 0xBF800000U,
            "CVT.S.D negative halfway rounds toward zero");
    runCase(0xBFF0000010000000ULL, 2U, 0xBF800000U,
            "CVT.S.D negative halfway rounds toward +infinity");
    runCase(0xBFF0000010000000ULL, 3U, 0xBF800001U,
            "CVT.S.D negative halfway rounds toward -infinity");
}

void testCpuCop1DoubleToSingleUnderflowAndOverflowFlags() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint64_t sourceBits, unsigned roundingMode,
                             std::uint32_t expectedResult,
                             std::uint32_t expectedFlags,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR for CVT.S.D range test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, roundingMode);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load CVT.S.D range-test source");
        require(bus.write32(4U, transfer(6U, 9U, 31U)),
                "set CVT.S.D range-test rounding mode");
        require(bus.write32(8U, convert(17U, 1U, 2U, 0x20U)),
                "encode CVT.S.D range test");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read CVT.S.D range-test result");
        require(bus.write32(16U, cfc1Fcr31),
                "read CVT.S.D range-test flags");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute CVT.S.D range test");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expectedResult &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFlags,
                description);
    };

    // 2^-150 is exactly halfway between zero and the smallest subnormal.
    runCase(0x3690000000000000ULL, 0U, 0x00000000U, 0x0000300CU,
            "CVT.S.D halfway underflow rounds to even zero and sets Underflow/Inexact");
    runCase(0x3690000000000000ULL, 2U, 0x00000001U, 0x0000300EU,
            "CVT.S.D positive directed underflow rounds to minimum subnormal");
    runCase(0xB690000000000000ULL, 1U, 0x80000000U, 0x0000300DU,
            "CVT.S.D negative toward-zero underflow rounds to negative zero");
    runCase(0xB690000000000000ULL, 3U, 0x80000001U, 0x0000300FU,
            "CVT.S.D negative directed underflow rounds to negative minimum subnormal");

    // 2^128 exceeds the largest finite single; directed modes may return max finite.
    runCase(0x47F0000000000000ULL, 0U, 0x7F800000U, 0x00005014U,
            "CVT.S.D positive overflow to nearest produces infinity");
    runCase(0x47F0000000000000ULL, 1U, 0x7F7FFFFFU, 0x00005015U,
            "CVT.S.D positive overflow toward zero saturates at maximum finite");
    runCase(0xC7F0000000000000ULL, 2U, 0xFF7FFFFFU, 0x00005016U,
            "CVT.S.D negative overflow toward +infinity saturates at negative maximum finite");
    runCase(0xC7F0000000000000ULL, 3U, 0xFF800000U, 0x00005017U,
            "CVT.S.D negative overflow toward -infinity produces negative infinity");
}

void testCpuCop1WordToSingleHonorsRoundingMode() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::int32_t source, unsigned roundingMode,
                             std::uint32_t expectedBits,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for CVT.S.W rounding-mode test");
        cpu.setRegister(8U, static_cast<std::uint32_t>(source));
        cpu.setRegister(9U, roundingMode);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load signed integer for CVT.S.W rounding test");
        require(bus.write32(4U, transfer(6U, 9U, 31U)),
                "set FCR31 rounding mode");
        require(bus.write32(8U, convert(20U, 1U, 2U, 0x20U)),
                "encode CVT.S.W rounding test");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read rounded single result");
        require(bus.write32(16U, cfc1Fcr31),
                "read FCR31 conversion flags");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute CVT.S.W and inspect rounding result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) ==
                        (0x00001004U | roundingMode),
                description);
    };

    // 2^24+1 is exactly halfway between adjacent single-precision values.
    runCase(16777217, 0U, 0x4B800000U,
            "CVT.S.W uses nearest-even for positive halfway input");
    runCase(16777217, 1U, 0x4B800000U,
            "CVT.S.W rounds positive input toward zero");
    runCase(16777217, 2U, 0x4B800001U,
            "CVT.S.W rounds positive input toward +infinity");
    runCase(16777217, 3U, 0x4B800000U,
            "CVT.S.W rounds positive input toward -infinity");

    runCase(-16777217, 0U, 0xCB800000U,
            "CVT.S.W uses nearest-even for negative halfway input");
    runCase(-16777217, 1U, 0xCB800000U,
            "CVT.S.W rounds negative input toward zero");
    runCase(-16777217, 2U, 0xCB800000U,
            "CVT.S.W rounds negative input toward +infinity");
    runCase(-16777217, 3U, 0xCB800001U,
            "CVT.S.W rounds negative input toward -infinity");
    // These values make nearest-even land away from zero, so RM=1 must
    // advance to the adjacent representable single toward zero.
    runCase(16777219, 1U, 0x4B800001U,
            "CVT.S.W corrects positive nearest result toward zero");
    runCase(-16777219, 1U, 0xCB800001U,
            "CVT.S.W corrects negative nearest result toward zero");
}


void testCpuCop1WordToSingleEnabledInexactTrap() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };

    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for CVT.S.W enabled Inexact test");
    cpu.setRegister(8U, 16777217U);
    cpu.setRegister(9U, 1U << 7U);
    cpu.setRegister(11U, 0x5A5AA5A5U);
    require(bus.write32(0U, transfer(4U, 8U, 1U)),
            "load inexact CVT.S.W integer source");
    require(bus.write32(4U, transfer(6U, 9U, 31U)),
            "enable Inexact exception in FCR31");
    require(bus.write32(8U, convert(20U, 1U, 3U, 0x20U)),
            "encode CVT.S.W that loses integer precision");
    require(bus.write32(12U, transfer(0U, 11U, 3U)),
            "place destination read after CVT.S.W");
    require(machine.stepCpu() && machine.stepCpu(),
            "load source and enable Inexact trap");
    require(machine.stepCpu(), "execute CVT.S.W with Inexact enabled");

    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U,
            "enabled Inexact conversion raises Floating Point exception");
    require(cpu.lastExceptionEpc() == 8U &&
                cpu.pc() == 0xFFFFFFFF80000180ULL,
            "CVT.S.W Inexact trap records EPC and enters general vector");
    require(cpu.reg(11U) == 0x5A5AA5A5U,
            "instruction after enabled CVT.S.W trap does not execute");
}

void testCpuCop1WordRegisterTransfers() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    const auto cop1 = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) |
               (rt << 16U) | (fs << 11U);
    };

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for MTC1/MFC1 transfer test");
    cpu.setRegister(8U, 0xFEDCBA9876543210ULL);
    require(bus.write32(0U, cop1(4U, 8U, 3U)),
            "write MTC1 instruction");
    require(bus.write32(4U, cop1(0U, 9U, 3U)),
            "write MFC1 instruction");
    require(machine.stepCpu(), "MTC1 transfers a GPR word into an FPR");
    require(machine.stepCpu(), "MFC1 transfers an FPR word into a GPR");
    require(!cpu.hasLastException() &&
                cpu.reg(9U) == 0x0000000076543210ULL,
            "MTC1 stores the low word and MFC1 sign-extends only its 32-bit value");

    cpu.reset(0U);
    require(bus.write32(0U, cop1(0U, 9U, 3U)),
            "write MFC1 instruction for CU1-disabled check");
    require(machine.stepCpu(), "MFC1 with CU1 clear raises Coprocessor Unusable");
    require(cpu.hasLastException() &&
                cpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(
                        m64plus::n64::ExceptionCode::CoprocessorUnusable),
            "MFC1 checks CU1 before accessing FPR state");
    require(((cpu.cp0().read(m64plus::n64::Cp0::kCause) >> 28U) & 3ULL) == 1ULL,
            "MFC1 CU1-disabled exception reports CE=1");

    // FR=1 exposes each FPR as a full 64-bit register for DMFC1/DMTC1.
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for doubleword FPR transfers");
    cpu.setRegister(8U, 0xFEDCBA9876543210ULL);
    require(bus.write32(0U, cop1(5U, 8U, 6U)), "write DMTC1 instruction");
    require(bus.write32(4U, cop1(1U, 9U, 6U)), "write DMFC1 instruction");
    require(machine.stepCpu(), "DMTC1 transfers a full GPR doubleword into an FPR");
    require(machine.stepCpu(), "DMFC1 transfers a full FPR doubleword into a GPR");
    require(!cpu.hasLastException() && cpu.reg(9U) == 0xFEDCBA9876543210ULL,
            "DMTC1 and DMFC1 preserve all 64 FPR bits");

    // FR=0 does not permit the 64-bit transfer forms.
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 with FR=0");
    require(bus.write32(0U, cop1(1U, 9U, 6U)), "write DMFC1 with FR=0");
    require(machine.stepCpu(), "DMFC1 with FR=0 raises Reserved Instruction");
    require(cpu.hasLastException() &&
                cpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(
                        m64plus::n64::ExceptionCode::ReservedInstruction),
            "DMFC1 is rejected when FR=0");

    // Verify the word transfer updates only the low half of an FPR.
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable FR=1 to seed a doubleword FPR value");
    cpu.setRegister(8U, 0x1122334455667788ULL);
    require(bus.write32(0U, cop1(5U, 8U, 6U)), "write DMTC1 seed instruction");
    require(machine.stepCpu(), "seed FPR upper and lower words with DMTC1");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "switch to FR=0 for MTC1 preservation check");
    cpu.setRegister(8U, 0xAABBCCDDEEFF0011ULL);
    require(bus.write32(4U, cop1(4U, 8U, 6U)), "write MTC1 low-word update");
    require(machine.stepCpu(), "MTC1 updates FPR low word in FR=0");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "switch back to FR=1 to inspect full FPR");
    require(bus.write32(8U, cop1(1U, 9U, 6U)), "write DMFC1 verification");
    require(machine.stepCpu(), "read updated FPR with DMFC1");
    require(!cpu.hasLastException() && cpu.reg(9U) == 0x11223344EEFF0011ULL,
            "MTC1 preserves the FPR upper word while replacing its lower word");
}

void testCpuCop1ControlRegisterTransfers() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    constexpr std::uint32_t cfc1Fcr31 = (0x11U << 26U) | (0x02U << 21U) |
                                         (2U << 16U) | (31U << 11U);
    constexpr std::uint32_t ctc1Fcr31 = (0x11U << 26U) | (0x06U << 21U) |
                                         (8U << 16U) | (31U << 11U);
    constexpr std::uint32_t ctc1Fcr31FromR9 = (0x11U << 26U) | (0x06U << 21U) |
                                               (9U << 16U) | (31U << 11U);
    constexpr std::uint32_t cfc1Fcr31ToR3 = (0x11U << 26U) | (0x02U << 21U) |
                                             (3U << 16U) | (31U << 11U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for FCR31 transfer test");
    cpu.setRegister(8U, 0xFFFFFFFFU);
    cpu.setRegister(9U, 0x00800000U); // retain FCC0 while clearing Cause/Enable/Flags/RM
    require(bus.write32(0U, ctc1Fcr31), "write all defined FCR31 fields");
    require(bus.write32(4U, cfc1Fcr31), "read FCR31 defined fields");
    require(bus.write32(8U, ctc1Fcr31FromR9), "clear FCR31 cause and sticky fields");
    require(bus.write32(12U, cfc1Fcr31ToR3), "read FCR31 after clearing causes");
    require(machine.runCpuInstructions(4U) == 4U,
            "execute FCR31 write/read and cause-clear sequence");
    require(!cpu.hasLastException() &&
                cpu.reg(2U) == 0x000000000083FFFFULL &&
                cpu.reg(3U) == 0x0000000000800000ULL,
            "CTC1 writes and clears VR4300 Cause, Enable, Flag, FCC0 and RM fields");
}

void testCpuCop1InexactConversionUpdatesFcr31() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned format, unsigned ft, unsigned fs,
                               unsigned fd, unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for FCR31 inexact conversion test");
    // 16,777,217 cannot be represented exactly by an IEEE-754 single.
    cpu.setRegister(8U, 0x01000001U);
    require(bus.write32(0U, transfer(4U, 8U, 1U)),
            "load inexact signed-word conversion source");
    require(bus.write32(4U, arithmetic(20U, 0U, 1U, 3U, 0x20U)),
            "encode CVT.S.W for an inexact result");
    require(bus.write32(8U, cfc1Fcr31), "read FCR31 after CVT.S.W");
    require(machine.runCpuInstructions(3U) == 3U,
            "execute MTC1, inexact CVT.S.W and CFC1");
    constexpr std::uint64_t kInexactCauseAndFlag = (1U << 12U) | (1U << 2U);
    if (cpu.hasLastException() ||
        cpu.reg(2U) != static_cast<std::uint64_t>(kInexactCauseAndFlag)) {
        std::cerr << "CVT.S.W inexact diagnostic: GPR2=0x" << std::hex
                  << cpu.reg(2U) << " FPR1=0x" << cpu.fpr(1U)
                  << " FPR3=0x" << cpu.fpr(3U)
                  << " PC=0x" << cpu.pc()
                  << " Exception=" << std::dec << cpu.hasLastException()
                  << " Code=" << static_cast<unsigned>(cpu.lastExceptionCode())
                  << '\n';
    }
    require(!cpu.hasLastException() &&
                cpu.reg(2U) == static_cast<std::uint64_t>(kInexactCauseAndFlag),
            "inexact conversion sets FCR31 Cause and sticky Inexact Flag");
}


void testCpuCop1ArithmeticExceptionsUpdateFcr31() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned format, unsigned ft, unsigned fs,
                               unsigned fd, unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                             std::uint32_t expectedFlags, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for arithmetic exception flag test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load first arithmetic exception operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)),
                "load second arithmetic exception operand");
        require(bus.write32(8U, arithmetic(16U, 2U, 1U, 3U, 0x02U)),
                "encode MUL.S for arithmetic exception flag test");
        require(bus.write32(12U, cfc1Fcr31),
                "read FCR31 after single arithmetic");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute operands, MUL.S and FCR31 readback");
        if (cpu.hasLastException() ||
            cpu.reg(2U) != static_cast<std::uint64_t>(expectedFlags)) {
            std::cerr << "COP1 arithmetic diagnostic: left=0x" << std::hex
                      << leftBits << " right=0x" << rightBits
                      << " expected=0x" << expectedFlags
                      << " GPR2=0x" << cpu.reg(2U)
                      << " FPR1=0x" << cpu.fpr(1U)
                      << " FPR2=0x" << cpu.fpr(2U)
                      << " FPR3=0x" << cpu.fpr(3U)
                      << " PC=0x" << cpu.pc()
                      << " Exception=" << std::dec << cpu.hasLastException()
                      << " Code=" << static_cast<unsigned>(cpu.lastExceptionCode())
                      << '\n';
        }
        require(!cpu.hasLastException() &&
                    cpu.reg(2U) == static_cast<std::uint64_t>(expectedFlags),
                description);
    };

    // 0.0 * +infinity is Invalid: Cause bit 16 and sticky Flag bit 6.
    runCase(0x00000000U, 0x7F800000U, 0x00010040U,
            "invalid MUL.S sets Invalid Cause and sticky Flag");
    // Largest finite single multiplied by two overflows to infinity.
    runCase(0x7F7FFFFFU, 0x40000000U, 0x00005014U,
            "overflowing MUL.S sets Overflow Cause and sticky Flag");
    // The smallest subnormal multiplied by 0.5 rounds to zero inexactly.
    runCase(0x00800000U, 0x3E99999AU, 0x0000300CU,
            "underflowing MUL.S sets Underflow and Inexact Cause and sticky Flags");
}


void testCpuCop1DoubleToSingleEnabledExceptionsTrapBeforeWrite() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };

    const auto runCase = [&](std::uint64_t sourceBits, std::uint32_t enableMask,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR for CVT.S.D enabled-exception test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, enableMask);
        cpu.setRegister(10U, 0x5A5AA5A5U);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load double source for enabled CVT.S.D exception");
        require(bus.write32(4U, transfer(6U, 9U, 31U)),
                "enable CVT.S.D exception in FCR31");
        require(bus.write32(8U, convert(17U, 1U, 2U, 0x20U)),
                "encode enabled CVT.S.D conversion");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "place destination read after enabled conversion");
        require(machine.stepCpu() && machine.stepCpu(),
                "load source and enable CVT.S.D exception");
        require(machine.stepCpu(), "execute enabled CVT.S.D exception");
        const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                    ((cause >> 2U) & 0x1FULL) == 15U,
                description);
        require(cpu.lastExceptionEpc() == 8U &&
                    cpu.pc() == 0xFFFFFFFF80000180ULL,
                "enabled CVT.S.D exception records EPC and enters exception vector");
        require(cpu.reg(10U) == 0x5A5AA5A5U,
                "instruction after enabled CVT.S.D exception does not execute");
    };

    runCase(0x3690000000000000ULL, 1U << 8U,
            "enabled CVT.S.D Underflow raises Floating Point exception");
    runCase(0x47F0000000000000ULL, 1U << 9U,
            "enabled CVT.S.D Overflow raises Floating Point exception");
    runCase(0x3FF0000010000000ULL, 1U << 7U,
            "enabled CVT.S.D Inexact raises Floating Point exception");
}

void testCpuCop1EnabledExceptionTrapsBeforeDestinationWrite() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned format, unsigned ft, unsigned fs,
                               unsigned fd, unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };

    const auto runCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                             std::uint32_t enableMask, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for enabled FPU exception test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        cpu.setRegister(10U, enableMask);
        cpu.setRegister(11U, 0x5A5AA5A5U);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load first enabled-exception operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)),
                "load second enabled-exception operand");
        require(bus.write32(8U, transfer(6U, 10U, 31U)),
                "enable selected FCR31 exception");
        require(bus.write32(12U, arithmetic(16U, 2U, 1U, 3U, 0x02U)),
                "encode exception-generating MUL.S");
        require(bus.write32(16U, transfer(0U, 11U, 3U)),
                "place destination read after exception-generating instruction");
        require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
                "load operands and enable FCR31 exception");
        require(machine.stepCpu(), "execute enabled FPU exception");
        const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                    ((cause >> 2U) & 0x1FULL) == 15U,
                description);
        require(cpu.lastExceptionEpc() == 12U &&
                    cpu.pc() == 0xFFFFFFFF80000180ULL,
                "enabled FPU exception records EPC and enters general exception vector");
        require(cpu.reg(11U) == 0x5A5AA5A5U,
                "instruction after enabled FPU exception does not execute");
    };

    runCase(0x00000000U, 0x7F800000U, 1U << 11U,
            "enabled Invalid exception raises Floating Point exception");
    runCase(0x7F7FFFFFU, 0x40000000U, 1U << 9U,
            "enabled Overflow exception raises Floating Point exception");
}


void testCpuCop1DivisionAndSquareRootExceptionsUpdateFcr31() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned format, unsigned ft, unsigned fs,
                               unsigned fd, unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                             unsigned function, std::uint32_t expectedFlags,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for DIV.S and SQRT.S exception test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load first DIV.S or SQRT.S operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)),
                "load second DIV.S or SQRT.S operand");
        require(bus.write32(8U, arithmetic(16U, function == 0x04U ? 0U : 2U, 1U, 3U, function)),
                "encode DIV.S or SQRT.S exception case");
        require(bus.write32(12U, cfc1Fcr31),
                "read FCR31 after DIV.S or SQRT.S");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute operands, arithmetic exception case and FCR31 readback");
        require(!cpu.hasLastException() &&
                    cpu.reg(2U) == static_cast<std::uint64_t>(expectedFlags),
                description);
    };

    // 1.0 / +0.0 raises Divide-by-Zero, not Overflow or Inexact.
    runCase(0x3F800000U, 0x00000000U, 0x03U, 0x00008020U,
            "DIV.S by zero sets Divide-by-Zero Cause and sticky Flag");
    // 0.0 / 0.0 is Invalid, not Divide-by-Zero.
    runCase(0x00000000U, 0x00000000U, 0x03U, 0x00010040U,
            "zero divided by zero sets Invalid Cause and sticky Flag");
    // SQRT.S of a negative finite number is Invalid.
    runCase(0xBF800000U, 0x00000000U, 0x04U, 0x00010040U,
            "negative SQRT.S sets Invalid Cause and sticky Flag");
    // sqrt(2) is irrational in binary32 and must set Inexact Cause and Flag.
    runCase(0x40000000U, 0x00000000U, 0x04U, 0x00001004U,
            "inexact SQRT.S sets Inexact Cause and sticky Flag");
}


void testCpuCop1SinglePrecisionComparisonsUpdateFcc0() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto compare = [](unsigned ft, unsigned fs, unsigned condition) {
        return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
               (fs << 11U) | (condition & 0x3FU);
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                             unsigned condition, std::uint32_t expectedFcr31,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for single comparison test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load left comparison operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)),
                "load right comparison operand");
        require(bus.write32(8U, compare(2U, 1U, condition)),
                "encode COP1 single comparison");
        require(bus.write32(12U, cfc1Fcr31),
                "read FCR31 after comparison");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute comparison operands and FCR31 readback");
        const std::uint64_t actualFcr31 = cpu.reg(2U);
        if (cpu.hasLastException() ||
            actualFcr31 != static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(expectedFcr31)))) {
            std::cerr << "COP1 comparison diagnostic: expected=0x" << std::hex
                      << static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(expectedFcr31)))
                      << " actual=0x" << actualFcr31
                      << " pc=0x" << cpu.pc()
                      << " exception=" << std::dec << cpu.lastExceptionCode()
                      << '\n';
        }
        require(!cpu.hasLastException() &&
                    actualFcr31 == static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(expectedFcr31))),
                description);
    };

    // C.EQ.S sets FCC0 for equal finite operands.
    runCase(0x3F800000U, 0x3F800000U, 0x32U, 0x00800000U,
            "C.EQ.S sets FCC0 when operands are equal");
    // C.LT.S clears FCC0 for an ordered false comparison.
    runCase(0x40000000U, 0x3F800000U, 0x34U, 0x00000000U,
            "C.LT.S clears FCC0 when left operand is greater");
    // Quiet C.UN.S treats a quiet NaN as unordered without Invalid.
    runCase(0x7FC00000U, 0x3F800000U, 0x31U, 0x00800000U,
            "quiet C.UN.S sets FCC0 for QNaN without Invalid");
}


void testCpuCop1NaNComparisonInvalidAndEnabledTrap() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto compare = [](unsigned ft, unsigned fs, unsigned condition) {
        return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
               (fs << 11U) | (condition & 0x3FU);
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runFlagsCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                                  unsigned condition, std::uint32_t expected,
                                  const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for NaN comparison test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(4U, 8U, 1U)), "load NaN comparison left operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)), "load NaN comparison right operand");
        require(bus.write32(8U, compare(2U, 1U, condition)), "encode NaN comparison");
        require(bus.write32(12U, cfc1Fcr31), "read FCR31 after NaN comparison");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute NaN comparison and read FCR31");
        require(!cpu.hasLastException() &&
                    cpu.reg(2U) == static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(expected))),
                description);
    };

    // A signaling NaN raises Invalid even for the otherwise quiet unordered predicate.
    runFlagsCase(0x7F800001U, 0x3F800000U, 0x31U, 0x00810040U,
                 "signaling NaN raises Invalid on C.UN.S and sets FCC0");
    // A quiet NaN raises Invalid when the predicate's signaling bit is set.
    runFlagsCase(0x7FC00000U, 0x3F800000U, 0x3AU, 0x00010040U,
                 "signaling C.EQ.S predicate raises Invalid for QNaN");

    // With Invalid enabled, the comparison traps before the following instruction.
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for enabled comparison exception test");
    cpu.setRegister(8U, 0x7FC00000U);
    cpu.setRegister(9U, 0x3F800000U);
    cpu.setRegister(10U, 1U << 11U);
    cpu.setRegister(11U, 0xA55A5AA5U);
    require(bus.write32(0U, transfer(4U, 8U, 1U)), "load enabled compare left operand");
    require(bus.write32(4U, transfer(4U, 9U, 2U)), "load enabled compare right operand");
    require(bus.write32(8U, transfer(6U, 10U, 31U)), "enable Invalid exception");
    require(bus.write32(12U, compare(2U, 1U, 0x3AU)), "encode signaling C.EQ.S");
    require(bus.write32(16U, transfer(0U, 11U, 1U)), "place instruction after comparison");
    require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
            "load comparison operands and enable Invalid");
    require(machine.stepCpu(), "execute enabled NaN comparison");
    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U &&
                cpu.lastExceptionEpc() == 12U &&
                cpu.pc() == 0xFFFFFFFF80000180ULL,
            "enabled Invalid comparison raises Floating Point exception at compare PC");
    require(cpu.reg(11U) == 0xA55A5AA5U,
            "instruction after enabled comparison exception does not execute");
}


void testCpuCop1DoublePrecisionComparisonsInFr0Mode() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto compare = [](unsigned ft, unsigned fs, unsigned condition) {
        return (0x11U << 26U) | (17U << 21U) | (ft << 16U) |
               (fs << 11U) | (condition & 0x3FU);
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint64_t leftBits, std::uint64_t rightBits,
                             unsigned condition, std::uint32_t expected,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for FR=0 double comparison test");
        cpu.setRegister(8U, static_cast<std::uint32_t>(leftBits >> 32U));
        cpu.setRegister(9U, static_cast<std::uint32_t>(leftBits));
        cpu.setRegister(10U, static_cast<std::uint32_t>(rightBits >> 32U));
        cpu.setRegister(11U, static_cast<std::uint32_t>(rightBits));
        require(bus.write32(0U, transfer(4U, 8U, 2U)), "load left double high word");
        require(bus.write32(4U, transfer(4U, 9U, 3U)), "load left double low word");
        require(bus.write32(8U, transfer(4U, 10U, 4U)), "load right double high word");
        require(bus.write32(12U, transfer(4U, 11U, 5U)), "load right double low word");
        require(bus.write32(16U, compare(4U, 2U, condition)), "encode C.*.D comparison");
        require(bus.write32(20U, cfc1Fcr31), "read FCR31 after double comparison");
        require(machine.runCpuInstructions(6U) == 6U,
                "execute FR=0 double operand loads, comparison and FCR31 read");
        require(!cpu.hasLastException() &&
                    cpu.reg(2U) == static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(expected))),
                description);
    };

    runCase(0x3FF0000000000000ULL, 0x3FF0000000000000ULL,
            0x32U, 0x00800000U,
            "C.EQ.D compares equal FR=0 register pairs and sets FCC0");
    runCase(0x4000000000000000ULL, 0x3FF0000000000000ULL,
            0x34U, 0x00000000U,
            "C.LT.D compares FR=0 register pairs and clears FCC0 when false");

    // Both double operands occupy even/odd FPR pairs in FR=0 mode.
    N64Machine oddRightMachine;
    Bus& oddRightBus = oddRightMachine.bus();
    auto& oddRightCpu = oddRightMachine.cpu();
    oddRightCpu.reset(0U);
    require(oddRightCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                       m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for odd FR0 double comparison test");
    require(oddRightBus.write32(0U, compare(5U, 2U, 0x32U)),
            "encode C.EQ.D with odd ft register");
    require(oddRightMachine.runCpuInstructions(1U) == 0U,
            "reject C.EQ.D with odd FR0 right operand");
    require(oddRightCpu.hasLastException() &&
                oddRightCpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(
                        m64plus::n64::ExceptionCode::ReservedInstruction),
            "C.EQ.D with odd ft in FR0 mode raises ReservedInstruction");
}


void testCpuCop1FixedWordRoundingIgnoresFcr31Mode() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convert = [](unsigned format, unsigned fs, unsigned fd,
                            unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };
    const auto runSingle = [&](std::uint32_t sourceBits, unsigned function,
                               std::uint32_t expected, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for fixed single rounding test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, 2U); // RM=+infinity must not affect fixed operations.
        require(bus.write32(0U, transfer(4U, 8U, 1U)), "load fixed-rounding S source");
        require(bus.write32(4U, transfer(6U, 9U, 31U)), "set FCR31 RM=+infinity");
        require(bus.write32(8U, convert(16U, 1U, 2U, function)),
                "encode fixed ROUND/TRUNC/CEIL/FLOOR.W.S");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read fixed single rounded word");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute fixed single rounding and read result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expected,
                description);
    };
    const auto runDouble = [&](std::uint64_t sourceBits, unsigned function,
                               std::uint32_t expected, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for fixed double rounding test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, 2U);
        require(bus.write32(0U, transfer(5U, 8U, 1U)), "load fixed-rounding D source");
        require(bus.write32(4U, transfer(6U, 9U, 31U)), "set FCR31 RM=+infinity");
        require(bus.write32(8U, convert(17U, 1U, 2U, function)),
                "encode fixed ROUND/TRUNC/CEIL/FLOOR.W.D");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read fixed double rounded word");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute fixed double rounding and read result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expected,
                description);
    };

    // ROUND.W always uses nearest-even; the other three have fixed directions.
    runSingle(0x40200000U, 0x0CU, 2U, "ROUND.W.S rounds +2.5 to even 2");
    runSingle(0xC0200000U, 0x0CU, 0xFFFFFFFEU, "ROUND.W.S rounds -2.5 to even -2");
    runSingle(0x40200000U, 0x0DU, 2U, "TRUNC.W.S truncates +2.5 toward zero");
    runSingle(0xC0200000U, 0x0DU, 0xFFFFFFFEU, "TRUNC.W.S truncates -2.5 toward zero");
    runSingle(0x40200000U, 0x0EU, 3U, "CEIL.W.S rounds +2.5 upward");
    runSingle(0xC0200000U, 0x0EU, 0xFFFFFFFEU, "CEIL.W.S rounds -2.5 upward");
    runSingle(0x40200000U, 0x0FU, 2U, "FLOOR.W.S rounds +2.5 downward");
    runSingle(0xC0200000U, 0x0FU, 0xFFFFFFFDU, "FLOOR.W.S rounds -2.5 downward");

    runDouble(0x4004000000000000ULL, 0x0CU, 2U, "ROUND.W.D rounds +2.5 to even 2");
    runDouble(0xC004000000000000ULL, 0x0CU, 0xFFFFFFFEU, "ROUND.W.D rounds -2.5 to even -2");
    runDouble(0x4004000000000000ULL, 0x0DU, 2U, "TRUNC.W.D truncates +2.5 toward zero");
    runDouble(0xC004000000000000ULL, 0x0DU, 0xFFFFFFFEU, "TRUNC.W.D truncates -2.5 toward zero");
    runDouble(0x4004000000000000ULL, 0x0EU, 3U, "CEIL.W.D rounds +2.5 upward");
    runDouble(0xC004000000000000ULL, 0x0EU, 0xFFFFFFFEU, "CEIL.W.D rounds -2.5 upward");
    runDouble(0x4004000000000000ULL, 0x0FU, 2U, "FLOOR.W.D rounds +2.5 downward");
    runDouble(0xC004000000000000ULL, 0x0FU, 0xFFFFFFFDU, "FLOOR.W.D rounds -2.5 downward");
}

void testCpuCop1WordConversionInvalidRangeAndSpecialValues() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convertWord = [](unsigned fs, unsigned fd) {
        return (0x11U << 26U) | (16U << 21U) | (fs << 11U) |
               (fd << 6U) | 0x24U;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runInvalid = [&](std::uint32_t sourceBits,
                                const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for invalid word-conversion test");
        cpu.setRegister(8U, sourceBits);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load invalid CVT.W.S source");
        require(bus.write32(4U, convertWord(1U, 2U)),
                "encode invalid CVT.W.S");
        require(bus.write32(8U, cfc1Fcr31), "read FCR31 after invalid conversion");
        require(bus.write32(12U, transfer(0U, 10U, 2U)),
                "read invalid conversion result");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute invalid conversion and read FCR31/result");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == 0x00010040U &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == 0x80000000U,
                description);
    };

    // The negative endpoint is representable; the positive endpoint is not.
    N64Machine minimumMachine;
    Bus& minimumBus = minimumMachine.bus();
    auto& minimumCpu = minimumMachine.cpu();
    minimumCpu.reset(0U);
    require(minimumCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                      m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for signed conversion endpoint test");
    minimumCpu.setRegister(8U, 0xCF000000U); // exactly -2^31
    require(minimumBus.write32(0U, transfer(4U, 8U, 1U)), "load INT32_MIN float");
    require(minimumBus.write32(4U, convertWord(1U, 2U)), "encode endpoint CVT.W.S");
    require(minimumBus.write32(8U, cfc1Fcr31), "read endpoint FCR31");
    const std::size_t minimumExecuted = minimumMachine.runCpuInstructions(3U);
    if (minimumExecuted != 3U || minimumCpu.hasLastException()) {
        std::cerr << "CVT.W.S INT32_MIN diagnostic: executed=" << minimumExecuted
                  << " pc=0x" << std::hex << minimumCpu.pc()
                  << " exception=" << minimumCpu.hasLastException()
                  << " code=" << static_cast<unsigned>(minimumCpu.lastExceptionCode())
                  << " cause=0x" << minimumCpu.lastExceptionCause()
                  << " instruction=0x" << minimumCpu.lastExceptionInstruction()
                  << std::dec << std::endl;
        for (std::size_t eventIndex = 0; eventIndex < 4U; ++eventIndex) {
            m64plus::n64::ExceptionEventSnapshot event{};
            if (!minimumCpu.readExceptionEvent(eventIndex, event)) break;
            std::cerr << "CVT.W.S exception event[" << eventIndex << "]: code="
                      << static_cast<unsigned>(event.code)
                      << " pc=0x" << std::hex << event.pc
                      << " cause=0x" << event.cause
                      << " epc=0x" << event.epc
                      << " status=0x" << event.status
                      << " vector=0x" << event.vector
                      << std::dec << std::endl;
        }
    }
    require(minimumExecuted == 3U,
            "execute valid INT32_MIN conversion");
    require(!minimumCpu.hasLastException() &&
                static_cast<std::uint32_t>(minimumCpu.reg(2U)) == 0U,
            "CVT.W.S accepts exact INT32_MIN without Invalid flag");

    runInvalid(0x4F000000U, "CVT.W.S rejects +2^31 as Invalid");
    runInvalid(0xCF000001U, "CVT.W.S rejects value below INT32_MIN as Invalid");
    runInvalid(0x7F800000U, "CVT.W.S rejects positive infinity as Invalid");
    runInvalid(0x7FC00000U, "CVT.W.S rejects quiet NaN as Invalid");

    // With Invalid enabled, the conversion traps before the following CFC1.
    N64Machine trapMachine;
    Bus& trapBus = trapMachine.bus();
    auto& trapCpu = trapMachine.cpu();
    trapCpu.reset(0U);
    require(trapCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 for enabled conversion Invalid trap");
    trapCpu.setRegister(8U, 0x7F800000U);
    trapCpu.setRegister(9U, 1U << 11U);
    require(trapBus.write32(0U, transfer(4U, 8U, 1U)),
            "load infinity for enabled conversion trap");
    require(trapBus.write32(4U, transfer(6U, 9U, 31U)),
            "enable Invalid exception in FCR31");
    require(trapBus.write32(8U, convertWord(1U, 2U)),
            "encode trapping CVT.W.S");
    require(trapBus.write32(12U, cfc1Fcr31),
            "place FCR31 read after trapping conversion");
    require(trapMachine.stepCpu() && trapMachine.stepCpu(),
            "load source and enable Invalid exception");
    require(trapMachine.stepCpu(), "execute Invalid CVT.W.S");
    const std::uint64_t cause = trapCpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(trapCpu.hasLastException() && trapCpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U &&
                trapCpu.lastExceptionEpc() == 8U &&
                trapCpu.pc() == 0xFFFFFFFF80000180ULL,
            "enabled Invalid during CVT.W.S raises precise Floating Point exception");
}

void testCpuCop1CvtWRoundModesPositiveAndNegativeTies() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto convertWord = [](unsigned fs, unsigned fd) {
        return (0x11U << 26U) | (16U << 21U) | (fs << 11U) |
               (fd << 6U) | 0x24U;
    };

    const auto runCase = [&](std::uint32_t sourceBits, unsigned roundingMode,
                             std::uint32_t expected, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for CVT.W rounding-mode test");
        cpu.setRegister(8U, sourceBits);
        cpu.setRegister(9U, roundingMode);
        require(bus.write32(0U, transfer(4U, 8U, 1U)), "load CVT.W.S source");
        require(bus.write32(4U, transfer(6U, 9U, 31U)), "set FCR31 rounding mode");
        require(bus.write32(8U, convertWord(1U, 2U)), "encode CVT.W.S");
        require(bus.write32(12U, transfer(0U, 10U, 2U)), "read converted word");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute CVT.W.S and read converted integer");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(10U)) == expected,
                description);
    };

    // Ties-to-even, toward zero, toward +infinity and toward -infinity.
    runCase(0x40200000U, 0U, 2U, "CVT.W.S nearest-even rounds +2.5 to 2");
    runCase(0x40200000U, 1U, 2U, "CVT.W.S toward-zero rounds +2.5 to 2");
    runCase(0x40200000U, 2U, 3U, "CVT.W.S toward-positive rounds +2.5 to 3");
    runCase(0x40200000U, 3U, 2U, "CVT.W.S toward-negative rounds +2.5 to 2");
    runCase(0xC0200000U, 0U, 0xFFFFFFFEU, "CVT.W.S nearest-even rounds -2.5 to -2");
    runCase(0xC0200000U, 1U, 0xFFFFFFFEU, "CVT.W.S toward-zero rounds -2.5 to -2");
    runCase(0xC0200000U, 2U, 0xFFFFFFFEU, "CVT.W.S toward-positive rounds -2.5 to -2");
    runCase(0xC0200000U, 3U, 0xFFFFFFFDU, "CVT.W.S toward-negative rounds -2.5 to -3");
}

void testCpuCop1UnaryReservedFtField() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
            "enable CU1 for malformed unary COP1 test");

    // ABS.S is unary: the ft field (bits 20..16) must be zero.
    // A nonzero ft encoding is ReservedInstruction, not ABS.S.
    const std::uint32_t malformedAbs =
        (0x11U << 26U) | (16U << 21U) | (1U << 16U) |
        (2U << 11U) | (3U << 6U) | 0x05U;
    require(bus.write32(0U, malformedAbs),
            "write malformed ABS.S with nonzero ft");
    require(machine.stepCpu(),
            "execute malformed ABS.S encoding");
    require(cpu.hasLastException(),
            "malformed unary COP1 ft field raises ReservedInstruction");
}

void testCpuCop1LongIntegerConversions() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto fp = [](unsigned format, unsigned fs, unsigned fd,
                       unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (fs << 11U) |
               (fd << 6U) | function;
    };

    // ROUND.L.D uses nearest-even and stores the signed 64-bit result in an FPR.
    N64Machine roundMachine;
    Bus& roundBus = roundMachine.bus();
    auto& roundCpu = roundMachine.cpu();
    roundCpu.reset(0U);
    require(roundCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                    m64plus::n64::Cp0::kStatusCu1 |
                                    m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for ROUND.L.D");
    roundCpu.setRegister(8U, 0x4004000000000000ULL); // 2.5
    require(roundBus.write32(0U, transfer(5U, 8U, 1U)), "load ROUND.L.D source");
    require(roundBus.write32(4U, fp(17U, 1U, 2U, 0x08U)), "encode ROUND.L.D");
    require(roundBus.write32(8U, transfer(1U, 10U, 2U)), "read ROUND.L.D result");
    require(roundMachine.runCpuInstructions(3U) == 3U,
            "execute ROUND.L.D and read 64-bit result");
    require(!roundCpu.hasLastException() && roundCpu.reg(10U) == 2U,
            "ROUND.L.D rounds 2.5 to signed 64-bit integer 2");

    // VR4300 returns INT64_MAX for an invalid long conversion when Invalid
    // is not enabled, and records Invalid in both Cause and Flag.
    N64Machine invalidLongMachine;
    Bus& invalidLongBus = invalidLongMachine.bus();
    auto& invalidLongCpu = invalidLongMachine.cpu();
    invalidLongCpu.reset(0U);
    require(invalidLongCpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1 |
                    m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for invalid ROUND.L test");
    invalidLongCpu.setRegister(8U, 0x7FF8000000000000ULL); // quiet NaN
    require(invalidLongBus.write32(0U, transfer(5U, 8U, 1U)),
            "load invalid ROUND.L source");
    require(invalidLongBus.write32(4U, fp(17U, 1U, 2U, 0x08U)),
            "encode invalid ROUND.L");
    require(invalidLongBus.write32(8U, transfer(1U, 10U, 2U)),
            "read invalid ROUND.L result");
    require(invalidLongBus.write32(12U, transfer(2U, 11U, 31U)),
            "read invalid ROUND.L FCR31");
    require(invalidLongMachine.runCpuInstructions(4U) == 4U,
            "execute invalid ROUND.L and inspect FCR31");
    require(!invalidLongCpu.hasLastException() &&
                invalidLongCpu.reg(10U) ==
                    static_cast<std::uint64_t>(
                        std::numeric_limits<std::int64_t>::max()),
            "invalid ROUND.L returns INT64_MAX when Invalid is disabled");
    require((static_cast<std::uint32_t>(invalidLongCpu.reg(11U)) &
                ((1U << 16U) | (1U << 6U))) ==
                ((1U << 16U) | (1U << 6U)),
            "invalid ROUND.L sets Invalid Cause and Flag");

    // CVT.L.D obeys FCR31.RM (toward +infinity here).
    N64Machine cvtMachine;
    Bus& cvtBus = cvtMachine.bus();
    auto& cvtCpu = cvtMachine.cpu();
    cvtCpu.reset(0U);
    require(cvtCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                  m64plus::n64::Cp0::kStatusCu1 |
                                  m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for CVT.L.D");
    cvtCpu.setRegister(8U, 0x4004000000000000ULL); // 2.5
    cvtCpu.setRegister(9U, 2U); // round toward +infinity
    require(cvtBus.write32(0U, transfer(5U, 8U, 1U)), "load CVT.L.D source");
    require(cvtBus.write32(4U, transfer(6U, 9U, 31U)), "set CVT.L.D rounding mode");
    require(cvtBus.write32(8U, fp(17U, 1U, 2U, 0x25U)), "encode CVT.L.D");
    require(cvtBus.write32(12U, transfer(1U, 10U, 2U)), "read CVT.L.D result");
    require(cvtMachine.runCpuInstructions(4U) == 4U,
            "execute CVT.L.D and read 64-bit result");
    require(!cvtCpu.hasLastException() && cvtCpu.reg(10U) == 3U,
            "CVT.L.D follows FCR31 rounding mode and returns 3");

    // CVT.D.L reads a signed 64-bit integer from the FPR file.
    N64Machine toDoubleMachine;
    Bus& toDoubleBus = toDoubleMachine.bus();
    auto& toDoubleCpu = toDoubleMachine.cpu();
    toDoubleCpu.reset(0U);
    require(toDoubleCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                       m64plus::n64::Cp0::kStatusCu1 |
                                       m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR=1 for CVT.D.L");
    toDoubleCpu.setRegister(8U, static_cast<std::uint64_t>(-9LL));
    require(toDoubleBus.write32(0U, transfer(5U, 8U, 1U)), "load CVT.D.L integer source");
    require(toDoubleBus.write32(4U, fp(21U, 1U, 2U, 0x21U)), "encode CVT.D.L");
    require(toDoubleBus.write32(8U, transfer(1U, 10U, 2U)), "read CVT.D.L result bits");
    require(toDoubleMachine.runCpuInstructions(3U) == 3U,
            "execute CVT.D.L and read result");
    require(!toDoubleCpu.hasLastException() &&
                toDoubleCpu.reg(10U) == 0xC022000000000000ULL,
            "CVT.D.L converts signed -9 to IEEE-754 double");

    // In FR=0, the 64-bit integer source occupies an even/odd FPR pair.
    N64Machine pairMachine;
    Bus& pairBus = pairMachine.bus();
    auto& pairCpu = pairMachine.cpu();
    pairCpu.reset(0U);
    require(pairCpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                    m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 with FR=0 for CVT.D.L pair");
    pairCpu.setRegister(8U, 0xFFFFFFFFU); // high word of -1
    pairCpu.setRegister(9U, 0xFFFFFFFFU); // low word of -1
    require(pairBus.write32(0U, transfer(4U, 8U, 0U)), "write high FPR word");
    require(pairBus.write32(4U, transfer(4U, 9U, 1U)), "write low FPR word");
    require(pairBus.write32(8U, fp(21U, 0U, 2U, 0x21U)), "encode FR=0 CVT.D.L");
    require(pairBus.write32(12U, transfer(0U, 10U, 2U)),
            "read FR=0 CVT.D.L result high word");
    require(pairBus.write32(16U, transfer(0U, 11U, 3U)),
            "read FR=0 CVT.D.L result low word");
    require(pairMachine.runCpuInstructions(5U) == 5U,
            "execute FR=0 CVT.D.L pair conversion");
    require(!pairCpu.hasLastException() &&
                static_cast<std::uint32_t>(pairCpu.reg(10U)) == 0xBFF00000U &&
                static_cast<std::uint32_t>(pairCpu.reg(11U)) == 0U,
            "FR=0 CVT.D.L writes the even/odd pair as signed -1");

    // CVT.L writes a 64-bit integer destination and requires an even FPR
    // destination in FR=0 mode, just like ROUND.L/TRUNC.L/CEIL.L/FLOOR.L.
    N64Machine oddDestinationMachine;
    Bus& oddDestinationBus = oddDestinationMachine.bus();
    auto& oddDestinationCpu = oddDestinationMachine.cpu();
    oddDestinationCpu.reset(0U);
    require(oddDestinationCpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1),
            "enable CU1 with FR=0 for CVT.L destination validation");
    oddDestinationCpu.setRegister(8U, 0x3FF00000U); // high word of 1.0
    oddDestinationCpu.setRegister(9U, 0U);           // low word of 1.0
    require(oddDestinationBus.write32(0U, transfer(4U, 8U, 0U)),
            "write CVT.L source high word");
    require(oddDestinationBus.write32(4U, transfer(4U, 9U, 1U)),
            "write CVT.L source low word");
    require(oddDestinationBus.write32(8U, fp(17U, 0U, 3U, 0x25U)),
            "encode CVT.L with odd destination");
    require(oddDestinationMachine.runCpuInstructions(2U) == 2U,
            "load CVT.L source before odd-destination validation");
    require(oddDestinationMachine.stepCpu(),
            "execute CVT.L odd-destination validation");
    require(oddDestinationCpu.hasLastException() &&
                oddDestinationCpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(
                        m64plus::n64::ExceptionCode::ReservedInstruction),
            "FR=0 CVT.L rejects an odd destination FPR");

    // CVT.L is a MIPS III operation: 32-bit User mode must reject it.
    N64Machine user32Machine;
    Bus& user32Bus = user32Machine.bus();
    auto& user32Cpu = user32Machine.cpu();
    user32Cpu.reset(0U);
    require(user32Cpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1 |
                    m64plus::n64::Cp0::kStatusFr),
            "enable CU1 in kernel mode before entering User mode");
    user32Cpu.setRegister(8U, 0x3FF0000000000000ULL); // 1.0
    require(user32Bus.write32(0U, transfer(5U, 8U, 1U)),
            "encode kernel-mode CVT.L source load");
    require(user32Bus.write32(4U, fp(17U, 1U, 2U, 0x25U)),
            "encode 32-bit User CVT.L");
    require(user32Machine.runCpuInstructions(1U) == 1U,
            "load CVT.L source while still in kernel mode");
    require(user32Cpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1 |
                    m64plus::n64::Cp0::kStatusFr | (2ULL << 3U)),
            "enter 32-bit User mode before CVT.L");
    require(user32Machine.stepCpu(),
            "execute 32-bit User CVT.L privilege check");
    require(user32Cpu.hasLastException() &&
                user32Cpu.lastExceptionCode() ==
                    static_cast<std::uint8_t>(
                        m64plus::n64::ExceptionCode::ReservedInstruction),
            "32-bit User CVT.L raises Reserved Instruction");

    // The same operation is permitted in 64-bit User mode when UX is set.
    N64Machine user64Machine;
    Bus& user64Bus = user64Machine.bus();
    auto& user64Cpu = user64Machine.cpu();
    user64Cpu.reset(0U);
    require(user64Cpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1 |
                    m64plus::n64::Cp0::kStatusFr),
            "enable CU1 in kernel mode before entering 64-bit User mode");
    user64Cpu.setRegister(8U, 0x3FF0000000000000ULL); // 1.0
    require(user64Bus.write32(0U, transfer(5U, 8U, 1U)),
            "encode kernel-mode 64-bit CVT.L source load");
    require(user64Bus.write32(4U, fp(17U, 1U, 2U, 0x25U)),
            "encode 64-bit User CVT.L");
    require(user64Bus.write32(8U, transfer(0U, 10U, 2U)),
            "read 64-bit User CVT.L result");
    require(user64Machine.runCpuInstructions(1U) == 1U,
            "load CVT.L source while still in kernel mode");
    require(user64Cpu.setCp0Register(
                m64plus::n64::Cp0::kStatus,
                m64plus::n64::Cp0::kStatusCu1 |
                    m64plus::n64::Cp0::kStatusFr |
                    (2ULL << 3U) | m64plus::n64::Cp0::kStatusUx),
            "enter 64-bit User mode before CVT.L");
    require(user64Machine.stepCpu(),
            "execute 64-bit User CVT.L");
    require(user64Machine.stepCpu(),
            "read 64-bit User CVT.L result");
    require(!user64Cpu.hasLastException() && user64Cpu.reg(10U) == 1U,
            "64-bit User CVT.L succeeds when UX is enabled");
}

void testCpuCop1DoubleArithmeticUnderflowOverflowFlags() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned ft, unsigned fs, unsigned fd,
                               unsigned function) {
        return (0x11U << 26U) | (17U << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint64_t leftBits, std::uint64_t rightBits,
                             unsigned function, std::uint64_t expectedBits,
                             std::uint32_t expectedFlags,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for double arithmetic range test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load first double range operand");
        require(bus.write32(4U, transfer(5U, 9U, 2U)),
                "load second double range operand");
        require(bus.write32(8U, arithmetic(2U, 1U, 3U, function)),
                "encode double range arithmetic operation");
        require(bus.write32(12U, transfer(1U, 10U, 3U)),
                "read double range arithmetic result");
        require(bus.write32(16U, cfc1Fcr31),
                "read double range arithmetic FCR31");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute double range operation and inspect flags");
        require(!cpu.hasLastException() && cpu.reg(10U) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFlags,
                description);
    };

    // Exact subnormal results are tiny but must not raise Underflow.
    runCase(0x0010000000000000ULL, 0x3FE0000000000000ULL, 2U,
            0x0008000000000000ULL, 0U,
            "MUL.D exact subnormal result does not raise Underflow or Inexact");

    // The exact product is halfway between adjacent subnormals and rounds to even.
    runCase(0x0010000000000000ULL, 0x3FE0000000000001ULL, 2U,
            0x0008000000000000ULL, 0x0000300CU,
            "MUL.D inexact subnormal result raises Underflow and Inexact");

    // Division can also produce subnormals; exact results must stay quiet.
    runCase(0x0010000000000000ULL, 0x4000000000000000ULL, 3U,
            0x0008000000000000ULL, 0U,
            "DIV.D exact subnormal result does not raise Underflow or Inexact");
    runCase(0x0010000000000000ULL, 0x4008000000000000ULL, 3U,
            0x0005555555555555ULL, 0x0000300CU,
            "DIV.D inexact subnormal result raises Underflow and Inexact");

    runCase(0x7FEFFFFFFFFFFFFFULL, 0x4000000000000000ULL, 2U,
            0x7FF0000000000000ULL, 0x00005014U,
            "MUL.D finite operands overflowing to infinity raise Overflow and Inexact");

    runCase(0x7FEFFFFFFFFFFFFFULL, 0x0010000000000000ULL, 3U,
            0x7FF0000000000000ULL, 0x00005014U,
            "DIV.D finite operands overflowing to infinity raise Overflow and Inexact");
}


void testCpuCop1DoubleArithmeticEnabledOverflowTrapBeforeWrite() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned ft, unsigned fs, unsigned fd,
                               unsigned function) {
        return (0x11U << 26U) | (17U << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };

    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR for double arithmetic overflow trap");
    cpu.setRegister(8U, 0x7FEFFFFFFFFFFFFFULL);
    cpu.setRegister(9U, 0x4000000000000000ULL);
    cpu.setRegister(10U, 1U << 9U);
    cpu.setRegister(11U, 0x5A5AA5A5U);
    require(bus.write32(0U, transfer(5U, 8U, 1U)),
            "load first double overflow operand");
    require(bus.write32(4U, transfer(5U, 9U, 2U)),
            "load second double overflow operand");
    require(bus.write32(8U, transfer(6U, 10U, 31U)),
            "enable double Overflow exception in FCR31");
    require(bus.write32(12U, arithmetic(2U, 1U, 3U, 2U)),
            "encode overflowing MUL.D");
    require(bus.write32(16U, transfer(0U, 11U, 3U)),
            "place sentinel read after overflowing MUL.D");
    require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
            "load double operands and enable Overflow trap");
    require(machine.stepCpu(), "execute enabled double Overflow exception");
    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U,
            "enabled MUL.D Overflow raises Floating Point exception");
    require(cpu.lastExceptionEpc() == 12U &&
                cpu.pc() == 0xFFFFFFFF80000180ULL,
            "enabled MUL.D Overflow records EPC and enters exception vector");
    require(cpu.reg(11U) == 0x5A5AA5A5U,
            "instruction after enabled MUL.D Overflow does not execute");
}


void testCpuCop1DoubleArithmeticEnabledUnderflowTrapBeforeWrite() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned ft, unsigned fs, unsigned fd,
                               unsigned function) {
        return (0x11U << 26U) | (17U << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };

    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable CU1 and FR for double arithmetic Underflow trap");
    cpu.setRegister(8U, 0x0010000000000000ULL);
    cpu.setRegister(9U, 0x3FE0000000000001ULL);
    cpu.setRegister(10U, 1U << 8U);
    cpu.setRegister(11U, 0x5A5AA5A5U);
    require(bus.write32(0U, transfer(5U, 8U, 1U)),
            "load first double Underflow operand");
    require(bus.write32(4U, transfer(5U, 9U, 2U)),
            "load second double Underflow operand");
    require(bus.write32(8U, transfer(6U, 10U, 31U)),
            "enable double Underflow exception in FCR31");
    require(bus.write32(12U, arithmetic(2U, 1U, 3U, 2U)),
            "encode inexact subnormal MUL.D");
    require(bus.write32(16U, transfer(0U, 11U, 3U)),
            "place sentinel read after inexact subnormal MUL.D");
    require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
            "load double operands and enable Underflow trap");
    require(machine.stepCpu(), "execute enabled double Underflow exception");
    const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 15U &&
                ((cause >> 2U) & 0x1FULL) == 15U,
            "enabled inexact MUL.D Underflow raises Floating Point exception");
    require(cpu.lastExceptionEpc() == 12U &&
                cpu.pc() == 0xFFFFFFFF80000180ULL,
            "enabled MUL.D Underflow records EPC and enters exception vector");
    require(cpu.reg(11U) == 0x5A5AA5A5U,
            "instruction after enabled MUL.D Underflow does not execute");
}


void testCpuCop1DoubleArithmeticInexactFlags() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned ft, unsigned fs, unsigned fd,
                               unsigned function) {
        return (0x11U << 26U) | (17U << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint64_t leftBits, std::uint64_t rightBits,
                             unsigned function, std::uint64_t expectedBits,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for double arithmetic precision test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load first double arithmetic operand");
        require(bus.write32(4U, transfer(5U, 9U, 2U)),
                "load second double arithmetic operand");
        require(bus.write32(8U, arithmetic(2U, 1U, 3U, function)),
                "encode double arithmetic precision case");
        require(bus.write32(12U, transfer(1U, 10U, 3U)),
                "read double arithmetic result");
        require(bus.write32(16U, cfc1Fcr31),
                "read double arithmetic FCR31 flags");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute double arithmetic and inspect result/flags");
        require(!cpu.hasLastException() && cpu.reg(10U) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == 0x00001004U,
                description);
    };

    runCase(0x3FF0000000000000ULL, 0x3CA0000000000000ULL, 0U,
            0x3FF0000000000000ULL,
            "ADD.D halfway addition rounds to even and records Inexact");
    runCase(0x3FF0000000000000ULL, 0x3C90000000000000ULL, 1U,
            0x3FF0000000000000ULL,
            "SUB.D halfway subtraction rounds to even and records Inexact");
    runCase(0x3FF0000000000001ULL, 0x3FF0000000000001ULL, 2U,
            0x3FF0000000000002ULL,
            "MUL.D detects a nonzero exact-product residual and records Inexact");
    runCase(0x3FF0000000000000ULL, 0x4024000000000000ULL, 3U,
            0x3FB999999999999AULL,
            "DIV.D detects a non-exact quotient and records Inexact");

    const auto runDirectedCase = [&](std::uint64_t leftBits, std::uint64_t rightBits,
                                     unsigned function, unsigned roundingMode,
                                     std::uint64_t expectedBits,
                                     std::uint32_t expectedFlags,
                                     const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for directed double rounding test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        cpu.setRegister(10U, roundingMode);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load first directed-rounding operand");
        require(bus.write32(4U, transfer(5U, 9U, 2U)),
                "load second directed-rounding operand");
        require(bus.write32(8U, transfer(6U, 10U, 31U)),
                "write FCR31 rounding mode with CTC1");
        require(bus.write32(12U, arithmetic(2U, 1U, 3U, function)),
                "execute directed double arithmetic");
        require(bus.write32(16U, transfer(1U, 11U, 3U)),
                "read directed double result");
        require(bus.write32(20U, cfc1Fcr31),
                "read directed double FCR31 flags");
        for (unsigned instruction = 0U; instruction < 6U; ++instruction) {
            require(machine.stepCpu(),
                    "step directed double arithmetic and inspect result/flags");
        }
        require(!cpu.hasLastException(), description);
        require(cpu.reg(11U) == expectedBits, description);
        require(static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFlags,
                description);
    };

    runDirectedCase(0x3FF0000000000000ULL, 0x3CA0000000000000ULL,
                    0U, 2U, 0x3FF0000000000001ULL, 0x00001006U,
                    "ADD.D rounds a positive halfway result toward positive infinity");
    runDirectedCase(0x3FF0000000000000ULL, 0x3CA0000000000000ULL,
                    0U, 3U, 0x3FF0000000000000ULL, 0x00001007U,
                    "ADD.D rounds a positive halfway result toward negative infinity");
    runDirectedCase(0x3FF0000000000000ULL, 0x3C90000000000000ULL,
                    1U, 3U, 0x3FEFFFFFFFFFFFFFULL, 0x00001007U,
                    "SUB.D rounds a negative residual toward negative infinity");
    runDirectedCase(0x3FF0000000000000ULL, 0x3C90000000000000ULL,
                    1U, 2U, 0x3FF0000000000000ULL, 0x00001006U,
                    "SUB.D rounds a negative residual toward positive infinity");
    // Produce the largest subnormal as an exact product of two normal
    // operands. SUB.D with a subnormal input is an Unimplemented Operation
    // on the VR4300 and therefore cannot test gradual underflow.
    runDirectedCase(0x1FFFFFFFFFFFFFFEULL, 0x2000000000000000ULL,
                    2U, 0U, 0x000FFFFFFFFFFFFFULL, 0x00000000U,
                    "MUL.D reaches the largest subnormal exactly without Underflow");
    runDirectedCase(0x3FF0000000000000ULL, 0x3FF0000000000000ULL,
                    1U, 3U, 0x8000000000000000ULL, 0x00000003U,
                    "SUB.D exact cancellation produces negative zero toward negative infinity");
    runDirectedCase(0x3FF0000000000000ULL, 0x3FF0000000000000ULL,
                    1U, 0U, 0x0000000000000000ULL, 0x00000000U,
                    "SUB.D exact cancellation produces positive zero in nearest mode");

    const auto runSqrtDirected = [&](unsigned roundingMode,
                                     std::uint64_t expectedBits,
                                     const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for directed SQRT.D test");
        cpu.setRegister(8U, 0x4000000000000000ULL);
        cpu.setRegister(10U, roundingMode);
        require(bus.write32(0U, transfer(5U, 8U, 1U)),
                "load SQRT.D radicand");
        require(bus.write32(4U, transfer(6U, 10U, 31U)),
                "set SQRT.D rounding mode");
        require(bus.write32(8U, arithmetic(0U, 1U, 3U, 0x04U)),
                "encode SQRT.D with reserved ft zero");
        require(bus.write32(12U, transfer(1U, 11U, 3U)),
                "read SQRT.D result");
        require(bus.write32(16U, cfc1Fcr31),
                "read SQRT.D FCR31 flags");
        require(machine.runCpuInstructions(5U) == 5U,
                "execute directed SQRT.D and inspect result");
        require(!cpu.hasLastException(), description);
        require(cpu.reg(11U) == expectedBits,
                "SQRT.D directed rounding produces expected result bits");
        require(static_cast<std::uint32_t>(cpu.reg(2U)) ==
                    (0x00001004U | roundingMode),
                "SQRT.D directed rounding preserves RM and sets only Inexact");
    };
    runSqrtDirected(2U, 0x3FF6A09E667F3BCDU,
                    "SQRT.D toward positive infinity keeps the upper rounded sqrt(2)");
    runSqrtDirected(3U, 0x3FF6A09E667F3BCCULL,
                    "SQRT.D toward negative infinity steps below the upper rounded sqrt(2)");
}


void testCpuCop1SingleArithmeticDirectedRounding() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned ft, unsigned fs, unsigned fd,
                               unsigned function) {
        return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };
    constexpr std::uint32_t cfc1Fcr31 =
        (0x11U << 26U) | (0x02U << 21U) | (2U << 16U) | (31U << 11U);

    const auto runCase = [&](std::uint32_t leftBits, std::uint32_t rightBits,
                             unsigned function, unsigned roundingMode,
                             std::uint32_t expectedBits,
                             std::uint32_t expectedFlags,
                             const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for directed single rounding test");
        cpu.setRegister(8U, leftBits);
        cpu.setRegister(9U, rightBits);
        cpu.setRegister(10U, roundingMode);
        require(bus.write32(0U, transfer(4U, 8U, 1U)),
                "load first single directed-rounding operand");
        require(bus.write32(4U, transfer(4U, 9U, 2U)),
                "load second single directed-rounding operand");
        require(bus.write32(8U, transfer(6U, 10U, 31U)),
                "write FCR31 single rounding mode");
        require(bus.write32(12U, arithmetic(2U, 1U, 3U, function)),
                "execute directed ADD.S or SUB.S");
        require(bus.write32(16U, transfer(0U, 11U, 3U)),
                "read directed single result");
        require(bus.write32(20U, cfc1Fcr31),
                "read directed single FCR31 flags");
        require(machine.runCpuInstructions(6U) == 6U,
                "execute single directed rounding case");
        require(!cpu.hasLastException() &&
                    static_cast<std::uint32_t>(cpu.reg(11U)) == expectedBits &&
                    static_cast<std::uint32_t>(cpu.reg(2U)) == expectedFlags,
                description);
    };

    runCase(0x3F800000U, 0x33800000U, 0U, 2U,
            0x3F800001U, 0x00001006U,
            "ADD.S rounds positive halfway toward positive infinity");
    runCase(0x3F800000U, 0x33800000U, 0U, 3U,
            0x3F800000U, 0x00001007U,
            "ADD.S rounds positive halfway toward negative infinity");
    runCase(0x3F800000U, 0x33000000U, 1U, 3U,
            0x3F7FFFFFU, 0x00001007U,
            "SUB.S rounds negative residual toward negative infinity");
    runCase(0x3F800000U, 0x33000000U, 1U, 2U,
            0x3F800000U, 0x00001006U,
            "SUB.S rounds negative residual toward positive infinity");
    runCase(0x3F800001U, 0x3F800001U, 2U, 2U,
            0x3F800003U, 0x00001006U,
            "MUL.S rounds a positive inexact product toward positive infinity");
    runCase(0x3F800000U, 0x40400000U, 3U, 1U,
            0x3EAAAAAAU, 0x00001005U,
            "DIV.S rounds a positive inexact quotient toward zero");
    runCase(0x3F800000U, 0x40400000U, 3U, 2U,
            0x3EAAAAABU, 0x00001006U,
            "DIV.S rounds a positive inexact quotient toward positive infinity");
    runCase(0x7F7FFFFFU, 0x7F7FFFFFU, 0U, 1U,
            0x7F7FFFFFU, 0x00005015U,
            "ADD.S positive overflow rounds to largest finite toward zero");
    runCase(0x7F7FFFFFU, 0x7F7FFFFFU, 0U, 3U,
            0x7F7FFFFFU, 0x00005017U,
            "ADD.S positive overflow rounds to largest finite toward negative infinity");
    runCase(0xFF7FFFFFU, 0xFF7FFFFFU, 0U, 2U,
            0xFF7FFFFFU, 0x00005016U,
            "ADD.S negative overflow rounds to largest finite toward positive infinity");
}

void testCpuCop1SingleAndDoubleArithmetic() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto arithmetic = [](unsigned format, unsigned ft, unsigned fs,
                               unsigned fd, unsigned function) {
        return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
               (fs << 11U) | (fd << 6U) | function;
    };

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable COP1 for single-precision arithmetic");
    cpu.setRegister(8U, 0x3FC00000U); // 1.5f
    cpu.setRegister(9U, 0x40100000U); // 2.25f
    require(bus.write32(0U, transfer(4U, 8U, 1U)), "load first single FPR");
    require(bus.write32(4U, transfer(4U, 9U, 2U)), "load second single FPR");
    require(bus.write32(8U, arithmetic(16U, 2U, 1U, 3U, 0U)),
            "encode ADD.S");
    require(bus.write32(12U, transfer(0U, 10U, 3U)), "read ADD.S result");
    require(machine.runCpuInstructions(4U) == 4U,
            "execute MTC1, MTC1, ADD.S and MFC1");
    require(!cpu.hasLastException() && cpu.reg(10U) == 0x40700000U,
            "ADD.S computes 1.5 + 2.25 = 3.75");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable COP1 FR=1 for double-precision arithmetic");
    cpu.setRegister(8U, 0x3FF8000000000000ULL); // 1.5
    cpu.setRegister(9U, 0x4002000000000000ULL); // 2.25
    require(bus.write32(0U, transfer(5U, 8U, 1U)), "load first double FPR");
    require(bus.write32(4U, transfer(5U, 9U, 2U)), "load second double FPR");
    require(bus.write32(8U, arithmetic(17U, 2U, 1U, 3U, 0U)),
            "encode ADD.D");
    require(bus.write32(12U, transfer(1U, 10U, 3U)), "read ADD.D result");
    require(machine.runCpuInstructions(4U) == 4U,
            "execute DMTC1, DMTC1, ADD.D and DMFC1");
    require(!cpu.hasLastException() && cpu.reg(10U) == 0x400E000000000000ULL,
            "ADD.D computes 1.5 + 2.25 = 3.75");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable COP1 conversions with FR=1");
    cpu.setRegister(8U, 0x400E000000000000ULL); // 3.75 double
    cpu.setRegister(9U, 0x40700000U); // 3.75 single
    require(bus.write32(0U, transfer(5U, 8U, 1U)), "load CVT.S.D source");
    require(bus.write32(4U, arithmetic(17U, 0U, 1U, 3U, 0x20U)),
            "encode CVT.S.D");
    require(bus.write32(8U, transfer(0U, 10U, 3U)), "read CVT.S.D result");
    require(bus.write32(12U, transfer(4U, 9U, 5U)), "load CVT.D.S source");
    require(bus.write32(16U, arithmetic(16U, 0U, 5U, 6U, 0x21U)),
            "encode CVT.D.S");
    require(bus.write32(20U, transfer(1U, 11U, 6U)), "read CVT.D.S result");
    require(machine.runCpuInstructions(6U) == 6U,
            "execute both COP1 precision conversions and transfers");
    require(!cpu.hasLastException() && cpu.reg(10U) == 0x40700000U &&
                cpu.reg(11U) == 0x400E000000000000ULL,
            "CVT.S.D and CVT.D.S preserve the value 3.75");

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1 |
                               m64plus::n64::Cp0::kStatusFr),
            "enable COP1 word conversions");
    cpu.setRegister(8U, static_cast<std::uint64_t>(static_cast<std::int64_t>(-42)));
    require(bus.write32(0U, transfer(4U, 8U, 1U)), "load signed word source");
    require(bus.write32(4U, arithmetic(20U, 0U, 1U, 2U, 0x20U)),
            "encode CVT.S.W");
    require(bus.write32(8U, transfer(0U, 10U, 2U)), "read CVT.S.W result");
    require(bus.write32(12U, arithmetic(20U, 0U, 1U, 4U, 0x21U)),
            "encode CVT.D.W");
    require(bus.write32(16U, transfer(1U, 11U, 4U)), "read CVT.D.W result");
    std::array<std::uint64_t, 5> dmfc1StepValues{};
    for (std::size_t step = 0; step < dmfc1StepValues.size(); ++step) {
        require(machine.stepCpu(), "execute one signed word conversion instruction");
        dmfc1StepValues[step] = cpu.reg(11U);
    }
    require(!cpu.hasLastException(),
            "CVT.S.W and CVT.D.W raise no unexpected exception");
    require(cpu.reg(10U) == 0xFFFFFFFFC2280000ULL,
            "CVT.S.W result is read through sign-extending MFC1");
    if (cpu.reg(11U) != 0xC045000000000000ULL) {
        std::uint32_t dmfc1Instruction = 0;
        const bool dmfc1Read = bus.read32(16U, dmfc1Instruction);
        std::cerr << "CVT.D.W diagnostic: DMFC1InstructionRead=" << dmfc1Read
                  << " DMFC1Instruction=0x" << std::hex << dmfc1Instruction
                  << " Kernel=" << cpu.cp0().kernelMode()
                  << " Supports64=" << cpu.cp0().supports64BitMode()
                  << " FPR1=0x"
                  << cpu.fpr(1U) << " FPR2=0x" << cpu.fpr(2U)
                  << " FPR4=0x" << cpu.fpr(4U)
                  << " DMFC1=0x" << cpu.reg(11U)
                  << " Status=0x" << cpu.cp0().read(m64plus::n64::Cp0::kStatus)
                  << " Exception=" << cpu.hasLastException()
                  << " ExceptionCode=" << static_cast<unsigned>(cpu.lastExceptionCode())
                  << " ExceptionInstruction=0x" << cpu.lastExceptionInstruction()
                  << " PC=0x" << cpu.pc() << '\n';
        for (std::size_t step = 0; step < dmfc1StepValues.size(); ++step) {
            std::cerr << "DMFC1Step" << std::dec << (step + 1U)
                      << " GPR11=0x" << std::hex << dmfc1StepValues[step]
                      << '\n';
        }
        for (std::size_t index = 0; index < 8U; ++index) {
            m64plus::n64::InstructionSnapshot snapshot{};
            if (!cpu.readInstruction(index, snapshot)) break;
            std::cerr << "InstructionHistory" << std::dec << index
                      << " PC=0x" << std::hex << snapshot.pc
                      << " Instruction=0x" << snapshot.instruction << '\n';
        }
    }
    require(cpu.reg(11U) == 0xC045000000000000ULL,
            "CVT.D.W converts signed word -42 correctly");
}

void testCpuCop1MovePreservesFcr31CauseAndFlags() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto moveSingle = [](unsigned fs, unsigned fd) {
        return (0x11U << 26U) | (16U << 21U) |
               (fs << 11U) | (fd << 6U) | 0x06U;
    };

    cpu.reset(0U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusCu1),
            "enable COP1 for MOV FCR31 preservation test");
    cpu.setRegister(8U, 0x1004U); // Cause.Inexact and Flag.Inexact.
    cpu.setRegister(9U, 0x3FC00000U); // 1.5f.
    require(bus.write32(0U, transfer(6U, 8U, 31U)),
            "write CTC1 to seed FCR31 Cause and Flag");
    require(bus.write32(4U, transfer(4U, 9U, 1U)),
            "write MTC1 source for MOV.S");
    require(bus.write32(8U, moveSingle(1U, 2U)), "write MOV.S");
    require(bus.write32(12U, transfer(2U, 10U, 31U)),
            "write CFC1 to read FCR31 after MOV.S");
    require(bus.write32(16U, transfer(0U, 11U, 2U)),
            "write MFC1 to read the MOV.S destination");
    require(machine.runCpuInstructions(5U) == 5U,
            "execute CTC1, MTC1, MOV.S, CFC1 and MFC1");
    require(!cpu.hasLastException() && cpu.reg(10U) == 0x1004U,
            "MOV.S preserves the prior FCR31 Cause and Flag fields");
    require(cpu.reg(11U) == 0x3FC00000U,
            "MOV.S copies the source bits to the destination FPR");
}

void testCpuCop1InstructionClassesHaveCorrectExceptionBehavior() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();
    const std::vector<unsigned> cop1Formats = {
        0U, 1U, 4U, 5U, 8U, 16U, 17U, 20U, 21U, 22U
    };

    for (const unsigned format : cop1Formats) {
        const std::uint32_t instruction =
            (0x11U << 26U) | (format << 21U);
        require(bus.write32(0U, instruction),
                "write COP1 instruction class for CU1-disabled test");
        cpu.reset(0U);
        require(machine.stepCpu(),
                "COP1 instruction with CU1 disabled raises an exception");
        require(cpu.hasLastException() &&
                    cpu.lastExceptionCode() ==
                        static_cast<std::uint8_t>(
                            m64plus::n64::ExceptionCode::CoprocessorUnusable),
                "all COP1 instruction classes trap as Coprocessor Unusable when CU1 is clear");
        const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
        require(((cause >> 28U) & 3ULL) == 1ULL,
                "all CU1-disabled COP1 classes report CE=1");

        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for COP1 instruction class test");
        const bool stepResult = machine.stepCpu();
        if (format == 0U || format == 4U || format == 8U ||
            format == 16U || format == 17U) {
            require(stepResult && !cpu.hasLastException(),
                    "implemented MFC1/MTC1 transfers execute when CU1 is set");
        } else {
            require(stepResult &&
                        cpu.hasLastException() &&
                        cpu.lastExceptionCode() ==
                            static_cast<std::uint8_t>(
                                m64plus::n64::ExceptionCode::ReservedInstruction),
                    "unimplemented COP1 instruction classes raise Reserved Instruction when CU1 is set");
        }
    }
}

void testCpuCop0RequiresKernelPrivilege() {
    const auto runCase = [](std::uint64_t status, bool shouldExecute,
                            const char* message) {
        N64Machine machine;
        require(machine.bus().write32(0U, 0x40086000U),
                "write MFC0 instruction for privilege test");
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, status),
                "set CP0 privilege mode for test");
        const std::uint64_t executed = machine.runCpuInstructions(1U);
        if (shouldExecute) {
            require(executed == 1U && !cpu.hasLastException(),
                    message);
            require(cpu.pc() == 4U,
                    "privileged override continues after MFC0");
        } else {
            require(executed == 0U && cpu.hasLastException() &&
                    cpu.lastExceptionCode() == 11U,
                    message);
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "user-mode COP0 access enters general exception vector");
            require(((cpu.cp0().read(m64plus::n64::Cp0::kCause) >> 2U) & 0x1FULL) == 11U,
                    "user-mode COP0 access records Coprocessor Unusable");
        }
    };

    runCase(2ULL << 3U, false,
            "user mode cannot execute MFC0");
    runCase(1ULL << 3U, false,
            "supervisor mode cannot execute MFC0");
    runCase((2ULL << 3U) | m64plus::n64::Cp0::kStatusExl, true,
            "EXL forces kernel privilege for MFC0");
    runCase((2ULL << 3U) | m64plus::n64::Cp0::kStatusErl, true,
            "ERL forces kernel privilege for MFC0");
}

void testCpuCop0PrivilegedOperationsRequireKernelPrivilege() {
    const std::uint32_t instructions[] = {
        0x42000008U, // TLBP
        0x42000001U, // TLBR
        0x42000002U, // TLBWI
        0x42000006U, // TLBWR
        0x42000018U  // ERET
    };
    const std::uint64_t userAndSupervisorModes[] = {
        2ULL << 3U,
        1ULL << 3U
    };
    for (const std::uint32_t instruction : instructions) {
        for (const std::uint64_t status : userAndSupervisorModes) {
            N64Machine machine;
            require(machine.bus().write32(0U, instruction),
                    "write privileged COP0 operation");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, status),
                    "set non-kernel mode for privileged COP0 operation");
            require(machine.runCpuInstructions(1U) == 0U,
                    "non-kernel COP0 operation is not executed");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
                    "non-kernel COP0 operation raises Coprocessor Unusable");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "non-kernel COP0 operation enters general exception vector");
            require(((cpu.cp0().read(m64plus::n64::Cp0::kCause) >> 2U) & 0x1FULL) == 11U,
                    "non-kernel COP0 operation records exception code 11");
        }
    }
}

void testCpuUserModeCannotFetchFromKseg0OrKseg1() {
    const std::uint64_t addresses[] = {
        0xFFFFFFFF80000000ULL,
        0xFFFFFFFFA0000000ULL
    };
    for (const std::uint64_t address : addresses) {
        N64Machine machine;
        auto& cpu = machine.cpu();
        cpu.reset(address);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                "set user mode before KSEG instruction fetch");
        require(machine.stepCpu(), "user KSEG instruction fetch raises exception");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                "user KSEG instruction fetch raises Address Load");
        require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                "user KSEG instruction fetch enters general exception vector");
    }
}

void testCpuUserModeCannotLoadOrStoreKseg0OrKseg1() {
    const std::uint64_t addresses[] = {
        0xFFFFFFFF80000000ULL,
        0xFFFFFFFFA0000000ULL
    };
    for (const std::uint64_t address : addresses) {
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, 0x8C220000U),
                    "write LW from KSEG test instruction");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                    "set user mode before KSEG load");
            require(machine.stepCpu(), "user KSEG load raises exception");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                    "user KSEG load raises Address Load");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "user KSEG load enters general exception vector");
        }
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, 0xAC220000U),
                    "write SW to KSEG test instruction");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            cpu.setRegister(2U, 0x12345678U);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                    "set user mode before KSEG store");
            require(machine.stepCpu(), "user KSEG store raises exception");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 5U,
                    "user KSEG store raises Address Store");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "user KSEG store enters general exception vector");
        }
    }
}


void testCpuSupervisorModeCannotAccessKseg0OrKseg1() {
    const std::uint64_t addresses[] = {
        0xFFFFFFFF80000000ULL,
        0xFFFFFFFFA0000000ULL
    };
    for (const std::uint64_t address : addresses) {
        {
            N64Machine machine;
            auto& cpu = machine.cpu();
            cpu.reset(address);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                    "set supervisor mode before KSEG instruction fetch");
            require(machine.stepCpu(), "supervisor KSEG instruction fetch raises exception");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                    "supervisor KSEG0/KSEG1 instruction fetch raises Address Load");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "supervisor KSEG instruction fetch enters general exception vector");
        }
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, 0x8C220000U),
                    "write LW from supervisor KSEG test instruction");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                    "set supervisor mode before KSEG load");
            require(machine.stepCpu(), "supervisor KSEG load raises exception");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                    "supervisor KSEG0/KSEG1 load raises Address Load");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "supervisor KSEG load enters general exception vector");
        }
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, 0xAC220000U),
                    "write SW to supervisor KSEG test instruction");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            cpu.setRegister(2U, 0x12345678U);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                    "set supervisor mode before KSEG store");
            require(machine.stepCpu(), "supervisor KSEG store raises exception");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 5U,
                    "supervisor KSEG0/KSEG1 store raises Address Store");
            require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                    "supervisor KSEG store enters general exception vector");
        }
    }
}


void testCpuPrivilegeChecksForSsegAndKseg3() {
    const std::uint64_t sseg = 0xFFFFFFFFC0000000ULL;
    const std::uint64_t kseg3 = 0xFFFFFFFFE0000000ULL;
    const std::uint32_t loadInstruction = 0x8C220000U; // LW v0,0(at)
    const std::uint32_t storeInstruction = 0xAC220000U; // SW v0,0(at)

    // User mode cannot fetch, load, or store in SSEG or KSEG3.
    for (const std::uint64_t address : {sseg, kseg3}) {
        {
            N64Machine machine;
            auto& cpu = machine.cpu();
            cpu.reset(address);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                    "set user mode for privileged segment fetch");
            require(machine.stepCpu(), "user privileged segment fetch faults");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                    "user privileged segment fetch raises Address Load");
        }
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, loadInstruction), "write user privileged segment LW");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                    "set user mode for privileged segment load");
            require(machine.stepCpu(), "user privileged segment load faults");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                    "user privileged segment load raises Address Load");
        }
        {
            N64Machine machine;
            Bus& bus = machine.bus();
            require(bus.write32(0U, storeInstruction), "write user privileged segment SW");
            auto& cpu = machine.cpu();
            cpu.reset(0U);
            cpu.setRegister(1U, address);
            cpu.setRegister(2U, 0x12345678U);
            require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                    "set user mode for privileged segment store");
            require(machine.stepCpu(), "user privileged segment store faults");
            require(cpu.hasLastException() && cpu.lastExceptionCode() == 5U,
                    "user privileged segment store raises Address Store");
        }
    }

    // Supervisor mode may access SSEG, but not KSEG3.
    {
        N64Machine machine;
        auto& cpu = machine.cpu();
        cpu.reset(sseg);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                "set supervisor mode for SSEG fetch");
        require(machine.stepCpu(), "supervisor SSEG fetch proceeds to memory");
        require(!cpu.hasLastException() || cpu.lastExceptionCode() != 4U,
                "supervisor SSEG fetch is not rejected by privilege checks");
    }
    {
        N64Machine machine;
        auto& cpu = machine.cpu();
        cpu.reset(kseg3);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 3U),
                "set supervisor mode for KSEG3 fetch");
        require(machine.stepCpu(), "supervisor KSEG3 fetch raises exception");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 4U,
                "supervisor KSEG3 fetch raises Address Load");
    }
}

void testCpuEretPrioritizesErrorEpcWhenErlAndExlAreSet() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x40886000U),
            "write MTC0 Status with ERL and EXL set");
    require(bus.write32(4U, 0x408AF000U),
            "write MTC0 ErrorEPC");
    require(bus.write32(8U, 0x408B7000U),
            "write MTC0 EPC");
    require(bus.write32(12U, 0x42000018U),
            "write ERET with ERL and EXL set");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, (2ULL << 3U) |
                         m64plus::n64::Cp0::kStatusErl |
                         m64plus::n64::Cp0::kStatusExl);
    cpu.setRegister(10U, 0x20U);
    cpu.setRegister(11U, 0x40U);

    require(machine.stepCpu(), "MTC0 sets both ERL and EXL");
    require(machine.stepCpu(), "MTC0 writes ErrorEPC");
    require(machine.stepCpu(), "MTC0 writes distinct EPC");
    require(machine.stepCpu(), "ERET executes with ERL and EXL both set");
    require(cpu.pc() == 0x20U,
            "ERET uses ErrorEPC when ERL and EXL are both set");
    const std::uint64_t status = cpu.cp0().read(m64plus::n64::Cp0::kStatus);
    require((status & m64plus::n64::Cp0::kStatusErl) == 0,
            "ERET clears ERL when both level bits are set");
    require((status & m64plus::n64::Cp0::kStatusExl) != 0,
            "ERET leaves EXL set when returning through ErrorEPC");
    require((status & (3ULL << 3U)) == (2ULL << 3U),
            "ERET preserves KSU while clearing only ERL");
}
void testCpuEretUsesErrorEpcWhenErlIsSet() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x40886000U),
            "write MTC0 Status with ERL set");
    require(bus.write32(4U, 0x408AF000U),
            "write MTC0 ErrorEPC");
    require(bus.write32(8U, 0x408B7000U),
            "write MTC0 EPC");
    require(bus.write32(12U, 0x42000018U),
            "write ERET for ERL return");
    require(bus.write32(0x20U, 0x40096000U),
            "write user-mode MFC0 at ErrorEPC target");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, (2ULL << 3U) | m64plus::n64::Cp0::kStatusErl);
    cpu.setRegister(10U, 0x20U);
    cpu.setRegister(11U, 0x40U);

    require(machine.stepCpu(), "MTC0 sets ERL and user KSU");
    require(machine.stepCpu(), "MTC0 writes ErrorEPC");
    require(machine.stepCpu(), "MTC0 writes distinct EPC");
    require(machine.stepCpu(), "ERET executes while ERL is set");
    require(cpu.pc() == 0x20U,
            "ERET selects ErrorEPC instead of EPC when ERL is set");
    const std::uint64_t status = cpu.cp0().read(m64plus::n64::Cp0::kStatus);
    require((status & m64plus::n64::Cp0::kStatusErl) == 0,
            "ERET clears ERL on ErrorEPC return");
    require((status & m64plus::n64::Cp0::kStatusExl) == 0,
            "ERET does not set EXL on ErrorEPC return");
    require((status & (3ULL << 3U)) == (2ULL << 3U),
            "ERET restores user privilege after clearing ERL");

    require(machine.runCpuInstructions(1U) == 0U,
            "user-mode MFC0 remains blocked after ErrorEPC return");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
            "MFC0 after ErrorEPC return raises Coprocessor Unusable");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "post-ERL-return MFC0 enters general exception vector");
}
void testCpuEretRestoresUserPrivilegeFromStatus() {
    N64Machine machine;
    Bus& bus = machine.bus();
    // Enter user mode, raise SYSCALL, then return from the handler to user code.
    require(bus.write32(0U, 0x40886000U),
            "write MTC0 Status to enter user mode");
    require(bus.write32(4U, 0x0000000CU),
            "write SYSCALL in user mode");
    require(bus.write32(8U, 0x40096000U),
            "write MFC0 Status after ERET");
    require(bus.write32(0x180U, 0x408A7000U),
            "write MTC0 EPC in exception handler");
    require(bus.write32(0x184U, 0x42000018U),
            "write ERET in exception handler");

    auto& cpu = machine.cpu();
    cpu.reset(0U);
    cpu.setRegister(8U, 2ULL << 3U); // KSU=user.
    cpu.setRegister(10U, 8U); // Resume after the SYSCALL instruction.

    require(machine.stepCpu(), "kernel enters user mode through MTC0 Status");
    require(machine.stepCpu(), "user-mode SYSCALL raises an exception");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 8U,
            "user-mode SYSCALL records Syscall exception");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "SYSCALL enters the general exception handler");
    require((cpu.cp0().read(m64plus::n64::Cp0::kStatus) &
             (3ULL << 3U)) == (2ULL << 3U),
            "exception entry preserves the previous user KSU field");

    require(machine.stepCpu(), "exception handler updates EPC");
    require(machine.stepCpu(), "exception handler executes ERET");
    require(cpu.pc() == 8U,
            "ERET returns to the requested user instruction in kuseg");
    require(!cpu.cp0().exceptionLevel(),
            "ERET clears EXL after exception return");
    require((cpu.cp0().read(m64plus::n64::Cp0::kStatus) &
             (3ULL << 3U)) == (2ULL << 3U),
            "ERET preserves user KSU privilege mode");

    require(machine.runCpuInstructions(1U) == 0U,
            "user-mode MFC0 remains blocked after ERET");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
            "MFC0 after ERET raises Coprocessor Unusable");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "post-ERET user-mode MFC0 enters general exception vector");
}

void testCpuMtc0StatusChangesPrivilegeForNextInstruction() {
    N64Machine machine;
    Bus& bus = machine.bus();
    // MTC0 r8, Status; followed by MFC0 r9, Status.
    require(bus.write32(0U, 0x40886000U),
            "write MTC0 Status instruction");
    require(bus.write32(4U, 0x40096000U),
            "write MFC0 Status instruction after privilege change");
    auto& cpu = machine.cpu();
    cpu.reset(0U);
    cpu.setRegister(8U, 2ULL << 3U); // User mode.
    require(machine.stepCpu(), "kernel MTC0 changes Status to user mode");
    require(!cpu.hasLastException(),
            "kernel MTC0 Status completes without exception");
    require((cpu.cp0().read(m64plus::n64::Cp0::kStatus) &
             (3ULL << 3U)) == (2ULL << 3U),
            "MTC0 Status changes KSU to user mode");
    require(machine.runCpuInstructions(1U) == 0U,
            "following MFC0 is blocked after entering user mode");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
            "following MFC0 raises Coprocessor Unusable");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "following MFC0 enters general exception vector");
}

void testCpuMtc0WorksInKernelMode() {
    // MTC0 r8, Wired: kernel code may update CP0 state.
    N64Machine machine;
    require(machine.bus().write32(0U, 0x40883000U),
            "write kernel MTC0 Wired instruction");
    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, 17U);
    require(cpu.cp0().read(m64plus::n64::Cp0::kWired) == 0U,
            "Wired starts at zero before kernel MTC0");
    require(machine.stepCpu(), "kernel MTC0 Wired executes");
    require(!cpu.hasLastException(),
            "kernel MTC0 does not raise an exception");
    require(cpu.cp0().read(m64plus::n64::Cp0::kWired) == 17U,
            "kernel MTC0 writes the value into Wired");
    require(cpu.cp0().read(m64plus::n64::Cp0::kRandom) == 30U,
            "Wired write resets Random and CP0 advances it after the instruction");
}

void testCpuMtc0RequiresKernelPrivilege() {
    // MTC0 r8, Wired: non-kernel code must not modify CP0 state.
    constexpr std::uint32_t mtc0Wired = 0x40883000U;
    const std::uint64_t modes[] = {2ULL << 3U, 1ULL << 3U};
    for (const std::uint64_t status : modes) {
        N64Machine machine;
        require(machine.bus().write32(0U, mtc0Wired),
                "write MTC0 Wired instruction");
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setRegister(8U, 17U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, status),
                "set non-kernel privilege for MTC0");
        require(cpu.cp0().read(m64plus::n64::Cp0::kWired) == 0U,
                "Wired starts at zero before non-kernel MTC0");
        require(machine.runCpuInstructions(1U) == 0U,
                "non-kernel MTC0 is not executed");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
                "non-kernel MTC0 raises Coprocessor Unusable");
        require(cpu.pc() == 0xFFFFFFFF80000180ULL,
                "non-kernel MTC0 enters general exception vector");
        require(cpu.cp0().read(m64plus::n64::Cp0::kWired) == 0U,
                "non-kernel MTC0 leaves Wired unchanged");
        require(((cpu.cp0().read(m64plus::n64::Cp0::kCause) >> 2U) & 0x1FULL) == 11U,
                "non-kernel MTC0 records exception code 11");
    }
}


void testCpuNestedTlbExceptionUpdatesFaultAddressRegisters() {
    m64plus::n64::Cp0 cp0;
    constexpr std::uint64_t initialAsid = 0x5AU;
    constexpr std::uint64_t firstPc = 0xFFFFFFFF80001000ULL;
    constexpr std::uint64_t nestedPc = 0xFFFFFFFF80002000ULL;
    constexpr std::uint64_t badAddress = 0xC000123456789ABCULL;
    require(cp0.write(m64plus::n64::Cp0::kEntryHi, initialAsid),
            "set initial EntryHi ASID before nested exception");
    require(cp0.write(m64plus::n64::Cp0::kXContext, 0xFFFFFFFFFFFFFFFFULL),
            "seed XContext PTEBase before nested exception");
    cp0.raiseException(m64plus::n64::ExceptionCode::Syscall, firstPc, true);
    const std::uint64_t firstEpc = cp0.read(m64plus::n64::Cp0::kEpc);
    const std::uint64_t firstCause = cp0.read(m64plus::n64::Cp0::kCause);
    const std::uint64_t expectedContext = (badAddress >> 9U) & 0x7FFFF0ULL;
    const std::uint64_t expectedXContext = 0xFFFFFFFE00000000ULL |
        ((badAddress >> 9U) & 0x7FFFFFF0ULL) |
        ((badAddress >> 31U) & 0x180000000ULL);

    cp0.raiseException(m64plus::n64::ExceptionCode::TlbLoad, nestedPc,
                       false, badAddress, true);
    require(cp0.read(m64plus::n64::Cp0::kContext) == expectedContext,
            "nested TLB exception updates Context despite EXL already being set");
    require(cp0.read(m64plus::n64::Cp0::kXContext) == expectedXContext,
            "nested TLB exception updates XContext despite EXL already being set");
    require(cp0.read(m64plus::n64::Cp0::kEntryHi) ==
                ((badAddress & 0xC00000FFFFFFE000ULL) | initialAsid),
            "nested TLB exception updates EntryHi and preserves ASID");
    require(cp0.read(m64plus::n64::Cp0::kBadVAddr) == badAddress,
            "nested TLB exception updates BadVAddr");
    require(cp0.read(m64plus::n64::Cp0::kEpc) == firstEpc,
            "nested TLB exception preserves the first EPC");
    require((cp0.read(m64plus::n64::Cp0::kCause) & (1ULL << 31U)) ==
                (firstCause & (1ULL << 31U)),
            "nested TLB exception preserves the first Cause.BD state");
    require(((cp0.read(m64plus::n64::Cp0::kCause) >> 2U) & 0x1FULL) ==
                static_cast<std::uint64_t>(m64plus::n64::ExceptionCode::TlbLoad),
            "nested TLB exception updates Cause.ExcCode while preserving first EPC and BD");
}

void testCpuXContextWritesOnlyPteBaseField() {
    m64plus::n64::Cp0 cp0;
    require(cp0.write(m64plus::n64::Cp0::kXContext, 0xFFFFFFFFFFFFFFFFULL),
            "write XContext PTEBase");
    require(cp0.read(m64plus::n64::Cp0::kXContext) == 0xFFFFFFFE00000000ULL,
            "XContext writes only the PTEBase field and preserves reserved/BadVPN2 fields");

    constexpr std::uint64_t badAddress = 0xC000123456789ABCULL;
    const std::uint64_t expectedFaultFields =
        ((badAddress >> 9U) & 0x7FFFFFF0ULL) |
        ((badAddress >> 31U) & 0x180000000ULL);
    cp0.raiseException(m64plus::n64::ExceptionCode::TlbLoad, 0xFFFFFFFF80001000ULL,
                       false, badAddress, true);
    require(cp0.read(m64plus::n64::Cp0::kXContext) ==
                (0xFFFFFFFE00000000ULL | expectedFaultFields),
            "TLB exception updates XContext R and BadVPN2 while preserving PTEBase");
}

void testCpuCop0TlbInstructionsWriteProbeAndReadEntry() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x42000002U, // TLBWI
        0x42000008U, // TLBP (ASID mismatch)
        0x42000008U, // TLBP (ASID match)
        0x42000001U  // TLBR
    };
    for (std::uint32_t i = 0; i < 4U; ++i)
        require(bus.write32(i * 4U, program[i]), "write COP0 TLB instruction program");

    auto& cpu = machine.cpu();
    require(cpu.setCp0Register(m64plus::n64::Cp0::kIndex, 7U),
            "set Index before TLBWI");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x00400012U),
            "set EntryHi before TLBWI");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (0x123ULL << 6U) | 0x2EULL),
            "set even EntryLo before TLBWI");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (0x124ULL << 6U) | 0x16ULL),
            "set odd EntryLo before TLBWI");
    cpu.reset(0xFFFFFFFF80000000ULL);
    // Reset the CPU first, then restore the CP0 values used by the instruction.
    require(cpu.setCp0Register(m64plus::n64::Cp0::kIndex, 7U),
            "restore Index after CPU reset");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x00400012U),
            "restore EntryHi after CPU reset");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (0x123ULL << 6U) | 0x2EULL),
            "restore even EntryLo after CPU reset");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (0x124ULL << 6U) | 0x16ULL),
            "restore odd EntryLo after CPU reset");
    require(machine.stepCpu(), "CPU executes TLBWI");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x00400013U),
            "change ASID before TLBP mismatch");
    require(machine.stepCpu(), "CPU executes TLBP for mismatched ASID");
    require((cpu.cp0().read(m64plus::n64::Cp0::kIndex) & 0x80000000ULL) != 0U,
            "TLBP sets Index probe-failure bit for non-global ASID mismatch");

    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x00400012U),
            "restore matching ASID before TLBP");
    require(machine.stepCpu(), "CPU executes TLBP for matching ASID");
    require(cpu.cp0().read(m64plus::n64::Cp0::kIndex) == 7U,
            "TLBP returns the matching TLB entry index");

    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0U),
            "clear EntryHi before TLBR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0, 0U),
            "clear even EntryLo before TLBR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear odd EntryLo before TLBR");
    require(machine.stepCpu(), "CPU executes TLBR");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEntryHi) == 0x00400012U,
            "TLBR restores EntryHi and ASID from selected entry");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEntryLo0) ==
                ((0x123ULL << 6U) | 0x2EULL) &&
            cpu.cp0().read(m64plus::n64::Cp0::kEntryLo1) ==
                ((0x124ULL << 6U) | 0x16ULL),
            "TLBR restores both EntryLo PFNs, cache attributes, and permission bits");
}


void testCpuCop0TlbProbeDuplicateMatchSetsShutdownFlag() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x42000002U, // TLBWI entry 2
        0x42000002U, // TLBWI entry 3
        0x42000008U  // TLBP: duplicate match must set Status.TS
    };
    for (std::uint32_t i = 0; i < 3U; ++i)
        require(bus.write32(i * 4U, program[i]),
                "write duplicate-match TLB probe program");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t entryHi = 0x00400012ULL;
    constexpr std::uint64_t entryLo0 = (0x123ULL << 6U) | 7ULL;
    constexpr std::uint64_t entryLo1 = (0x124ULL << 6U) | 7ULL;
    require(cpu.setCp0Register(Cp0::kIndex, 2U),
            "select first duplicate TLB entry");
    require(cpu.setCp0Register(Cp0::kEntryHi, entryHi),
            "set duplicate TLB virtual tag");
    require(cpu.setCp0Register(Cp0::kEntryLo0, entryLo0),
            "set duplicate TLB even page");
    require(cpu.setCp0Register(Cp0::kEntryLo1, entryLo1),
            "set duplicate TLB odd page");
    require(machine.stepCpu(), "execute first duplicate TLBWI");

    require(cpu.setCp0Register(Cp0::kIndex, 3U),
            "select second duplicate TLB entry");
    require(machine.stepCpu(), "execute second duplicate TLBWI");
    require((cpu.cp0().read(Cp0::kStatus) & (1ULL << 21U)) == 0U,
            "installing duplicate tags alone does not set TLB shutdown");

    require(machine.stepCpu(), "execute TLBP against duplicate tags");
    require((cpu.cp0().read(Cp0::kStatus) & (1ULL << 21U)) != 0U,
            "TLBP detects multiple matching entries and sets hardware Status.TS");
    require(!machine.stepCpu(),
            "VR4300 remains shut down after duplicate TLBP until hardware reset");
}


void testCpuTlbLoadDuplicateMatchSetsShutdownFlag() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x42000002U, // TLBWI entry 2
        0x42000002U, // TLBWI entry 3
        0x8D090000U  // LW t1, 0(t0): duplicate translation sets Status.TS
    };
    for (std::uint32_t i = 0; i < 3U; ++i)
        require(bus.write32(i * 4U, program[i]),
                "write duplicate-match load program");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setTlbEnabled(true);
    constexpr std::uint64_t entryHi = 0x00400012ULL;
    constexpr std::uint64_t entryLo0 = (0x123ULL << 6U) | 7ULL;
    constexpr std::uint64_t entryLo1 = (0x124ULL << 6U) | 7ULL;
    require(cpu.setCp0Register(Cp0::kIndex, 2U),
            "select first duplicate mapping for load");
    require(cpu.setCp0Register(Cp0::kEntryHi, entryHi),
            "set duplicate virtual tag for load");
    require(cpu.setCp0Register(Cp0::kEntryLo0, entryLo0),
            "set even page for first duplicate load mapping");
    require(cpu.setCp0Register(Cp0::kEntryLo1, entryLo1),
            "set odd page for first duplicate load mapping");
    cpu.setRegister(8U, 0x00400000U);
    cpu.setRegister(9U, 0xA5A5A5A5U);

    require(machine.stepCpu(), "install first duplicate mapping before load");
    require(cpu.setCp0Register(Cp0::kIndex, 3U),
            "select second duplicate mapping for load");
    require(machine.stepCpu(), "install second duplicate mapping before load");
    require((cpu.cp0().read(Cp0::kStatus) & (1ULL << 21U)) == 0U,
            "duplicate mappings alone leave TLB shutdown clear");

    require(!machine.stepCpu(), "duplicate TLB load triggers terminal VR4300 shutdown");
    require((cpu.cp0().read(Cp0::kStatus) & (1ULL << 21U)) != 0U,
            "data load detects multiple TLB matches and sets hardware Status.TS");
    require(cpu.reg(9U) == 0xA5A5A5A5U,
            "load does not consume an arbitrary translation after duplicate matches");
    require(!machine.stepCpu(),
            "VR4300 does not resume execution after TLB shutdown");
}

void testCpuCop0TlbInstructionsRoundTripSixteenMiBPageMask() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x42000002U), "write TLBWI for 16 MiB CP0 round trip");
    require(bus.write32(4U, 0x42000001U), "write TLBR for 16 MiB CP0 round trip");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t pageMask = 0x01FFE000ULL;
    constexpr std::uint32_t virtualBase = 0x13ABC000U;
    constexpr std::uint32_t normalizedBase = virtualBase & ~0x01FFFFFFU;
    constexpr std::uint8_t asid = 0x2AU;
    constexpr std::uint32_t evenPfn = 0x12345U;
    constexpr std::uint32_t oddPfn = 0x23456U;
    require(cpu.setCp0Register(m64plus::n64::Cp0::kIndex, 6U),
            "select TLB index for 16 MiB CP0 round trip");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kPageMask, pageMask),
            "write 16 MiB PageMask to CP0");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi,
                               static_cast<std::uint64_t>(virtualBase) | asid),
            "write unnormalized EntryHi to CP0");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (static_cast<std::uint64_t>(evenPfn) << 6U) | 7ULL),
            "write even EntryLo for 16 MiB mapping");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (static_cast<std::uint64_t>(oddPfn) << 6U) | 7ULL),
            "write odd EntryLo for 16 MiB mapping");

    require(machine.stepCpu(), "CPU executes 16 MiB TLBWI");
    m64plus::n64::TlbEntryData installed{};
    require(cpu.readTlbEntry(6U, installed) && installed.occupied,
            "TLBWI installs the selected 16 MiB entry");
    require(installed.pageMask == pageMask &&
            installed.virtualPairBase == normalizedBase,
            "TLBWI stores the supported PageMask and normalized VPN");
    require(installed.evenPfn == evenPfn && installed.oddPfn == oddPfn,
            "TLBWI stores both 16 MiB page frame numbers");

    require(cpu.setCp0Register(m64plus::n64::Cp0::kPageMask, 0U),
            "clear PageMask before TLBR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0U),
            "clear EntryHi before TLBR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0, 0U),
            "clear EntryLo0 before TLBR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1, 0U),
            "clear EntryLo1 before TLBR");
    require(machine.stepCpu(), "CPU executes 16 MiB TLBR");
    require(cpu.cp0().read(m64plus::n64::Cp0::kPageMask) == pageMask,
            "TLBR restores the 16 MiB PageMask to CP0");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEntryHi) ==
                (static_cast<std::uint64_t>(normalizedBase) | asid),
            "TLBR restores the normalized VPN and ASID");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEntryLo0) ==
                ((static_cast<std::uint64_t>(evenPfn) << 6U) | 7ULL) &&
            cpu.cp0().read(m64plus::n64::Cp0::kEntryLo1) ==
                ((static_cast<std::uint64_t>(oddPfn) << 6U) | 7ULL),
            "TLBR restores both EntryLo values for the large mapping");
}

void testCpuCop0TlbWriteIndexCanReplaceWiredEntry() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x42000002U), "write TLBWI for wired-entry test");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(Cp0::kWired, 31U),
            "reserve every TLB slot from random replacement");
    require(cpu.setCp0Register(Cp0::kIndex, 0U),
            "select wired TLB index zero for TLBWI");
    constexpr std::uint64_t entryHi = 0x0060002AU;
    constexpr std::uint64_t evenLo = (0x211ULL << 6U) | 7ULL;
    constexpr std::uint64_t oddLo = (0x212ULL << 6U) | 7ULL;
    require(cpu.setCp0Register(Cp0::kEntryHi, entryHi),
            "set EntryHi for wired TLBWI");
    require(cpu.setCp0Register(Cp0::kEntryLo0, evenLo),
            "set even EntryLo for wired TLBWI");
    require(cpu.setCp0Register(Cp0::kEntryLo1, oddLo),
            "set odd EntryLo for wired TLBWI");

    require(machine.stepCpu(), "execute TLBWI at an index below Wired");
    m64plus::n64::TlbEntryData entry{};
    require(cpu.readTlbEntry(0U, entry) && entry.occupied,
            "TLBWI writes the selected wired entry instead of rejecting it");
    require(entry.virtualPairBase == (entryHi & ~0x1FFFULL) &&
                entry.evenPfn == 0x211U && entry.oddPfn == 0x212U,
            "TLBWI replaces the wired slot with the requested tag and PFNs");
}

void testCpuCop0TlbWriteRandomHonorsWiredBoundary() {
    N64Machine machine;
    Bus& bus = machine.bus();
    const std::uint32_t program[] = {
        0x42000006U, // TLBWR
        0x42000008U  // TLBP
    };
    for (std::uint32_t i = 0; i < 2U; ++i)
        require(bus.write32(i * 4U, program[i]), "write TLBWR program");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kWired, 30U),
            "set Wired boundary to reserve entries 0 through 30");
    require(cpu.cp0().read(m64plus::n64::Cp0::kRandom) == 31U,
            "writing Wired resets Random to the first non-wired entry");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x0123402AU),
            "configure EntryHi for TLBWR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0,
                               (0x155ULL << 6U) | 6ULL),
            "configure even EntryLo for TLBWR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1,
                               (0x156ULL << 6U) | 6ULL),
            "configure odd EntryLo for TLBWR");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kRandom, 0x3FU),
            "set Random bit 5 while keeping the random index at 31");
    require(cpu.cp0().read(m64plus::n64::Cp0::kRandom) == 0x3FU,
            "Random exposes its software-controlled bit 5");

    require(machine.stepCpu(), "CPU executes TLBWR with Random bit 5 set");
    require(cpu.cp0().read(m64plus::n64::Cp0::kRandom) == 0x3EU,
            "TLBWR uses Random low five bits and preserves bit 5 while advancing");

    require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0x0123402AU),
            "restore matching EntryHi before probing TLBWR result");
    require(machine.stepCpu(), "CPU probes the entry installed by TLBWR");
    require(cpu.cp0().read(m64plus::n64::Cp0::kIndex) == 31U,
            "TLBWR ignores Random bit 5 and installs at low-five-bit index 31 above Wired");
}

void testMachineDoesNotRetryUnsupportedRspInstruction() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(Bus::kSpImemBase, 0xFFFFFFFFU),
            "write unsupported RSP instruction");
    require(bus.write32(Bus::kSpPc, 0U), "set faulting RSP PC");
    require(bus.write32(Bus::kSpStatus, 1U), "release RSP HALT");
    require(!machine.stepRsp(), "unsupported RSP instruction fails");
    require(machine.rsp().faulted(), "machine preserves RSP fault state");
    require(!machine.stepRsp(), "machine does not restart faulting instruction");
    require(machine.rsp().instructionsExecuted() == 0U,
            "faulting instruction is not repeatedly executed");
    require(bus.write32(Bus::kSpPc, 4U), "move SP_PC to a new task location");
    require(bus.write32(Bus::kSpImemBase + 4U, 0x0000000DU),
            "write BREAK at new task location");
    require(machine.stepRsp(), "new SP_PC permits a new RSP task");
    require(bus.spHalted() && bus.spBroke(), "new task BREAK halts normally");
}

void testSharedCpuRspBusAndSpBreak() {
    N64Machine machine;
    Bus& bus = machine.bus();

    // The RSP starts halted until software clears SP_STATUS.HALT.
    require(bus.spHalted(), "SP starts halted after reset");
    require(!machine.stepRsp(), "RSP does not run while SP is halted");

    const std::uint32_t rspProgram[] = {
        0x24011234U, // ADDIU r1,zero,0x1234
        0xAC010000U, // SW r1,0(zero) -> SP DMEM
        0x0000000DU  // BREAK
    };
    for (std::uint32_t i = 0; i < 3U; ++i) {
        require(bus.write32(Bus::kSpImemBase + 0x20U + i * 4U, rspProgram[i]),
                "load RSP program into IMEM");
    }

    // Enable the SP interrupt mask and request an interrupt on RSP BREAK.
    require(bus.write32(Bus::kSpPc, 0x20U), "set RSP start PC through SP_PC");
    require(bus.spProgramCounter() == 0x20U, "SP_PC register stores aligned PC");
    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "enable MI SP interrupt");
    require(bus.write32(Bus::kSpStatus, Bus::kSpSetInterruptOnBreak | 1U),
            "configure SP interrupt-on-break and clear HALT");
    require(!bus.spHalted(), "SP HALT clears through MMIO command");

    require(machine.runRsp(8U) == 3U, "RSP executes task within instruction budget");
    require(bus.spProgramCounter() == 0x2CU, "SP_PC tracks RSP instruction progress");
    require(machine.rsp().reg(1) == 0x1234U, "RSP scalar result");
    require(bus.spHalted() && bus.spBroke(), "BREAK sets SP HALT and BROKE");
    require(bus.miInterruptPending(), "BREAK asserts masked MI SP interrupt");

    // The main CPU observes data written by the RSP through the same physical bus.
    require(bus.write32(0x00000000U, 0x3C080400U), "write CPU LUI instruction");
    require(bus.write32(0x00000004U, 0x8D090000U), "write CPU LW instruction");
    require(machine.stepCpu(), "main CPU executes LUI");
    require(machine.stepCpu(), "main CPU reads SP DMEM");
    require(machine.cpu().reg(9) == 0x1234U,
            "main CPU sees the RSP result in shared SP DMEM");

    // The main CPU programs SP_PC and releases HALT through MMIO.
    const std::uint32_t startRsp[] = {
        0x3C080408U, // LUI t0,0x0408 -> SP_PC
        0x24090040U, // ADDIU t1,zero,0x40
        0xAD090000U, // SW t1,0(t0) -> SP_PC
        0x3C0A0404U, // LUI t2,0x0404 -> SP registers
        0x240B0005U, // ADDIU t3,zero,clear HALT + clear BROKE
        0xAD4B0010U  // SW t3,0x10(t2) -> SP_STATUS
    };
    for (std::uint32_t i = 0; i < 6U; ++i)
        require(bus.write32(8U + i * 4U, startRsp[i]), "write CPU RSP-start program");
    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "CPU programs SP_PC and SP_STATUS");
    require(bus.spProgramCounter() == 0x40U && !bus.spHalted(),
            "CPU starts RSP task through MMIO");

    const std::uint32_t vectorTask[] = {
        0x24017530U, // ADDIU r1,zero,30000
        0x48810800U, // MTC2 r1,v1[e0]
        0x24012710U, // ADDIU r1,zero,10000
        0x48811000U, // MTC2 r1,v2[e0]
        0x4A0208D0U, // VADD v3,v1,v2
        0x0000000DU  // BREAK
    };
    for (std::uint32_t i = 0; i < 6U; ++i)
        require(bus.write32(Bus::kSpImemBase + 0x40U + i * 4U, vectorTask[i]),
                "load vector RSP task");
    require(machine.runRsp(8U) == 6U, "RSP runs COP2 vector task");
    require(machine.rsp().vectorLane(3, 0) == 32767U,
            "integrated RSP executes saturated VADD");
    require(bus.spHalted() && bus.spBroke(), "second task also signals BREAK");
}

void testCpuProgramsPiDmaAndExecutesCartridgePayload() {
    N64Machine machine;
    Bus& bus = machine.bus();

    std::uint8_t rom[0x48U]{};
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    const std::uint32_t payload[] = {0x24081234U, 0x25090001U};
    for (unsigned i = 0; i < 2U; ++i) {
        const std::uint32_t instruction = payload[i];
        const std::size_t offset = 0x40U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(instruction >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(instruction >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(instruction >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(instruction);
    }
    require(bus.loadCartridge(rom, sizeof(rom)),
            "load cartridge for CPU-driven PI DMA integration");

    // The emulated CPU programs PI through its KSEG1 MMIO address.
    const std::uint32_t dmaProgram[] = {
        0x3C08A460U, // LUI t0,0xA460 -> PI registers
        0x24090200U, // ADDIU t1,zero,0x200 -> RDRAM destination
        0xAD090000U, // SW t1,PI_DRAM_ADDR(t0)
        0x3C091000U, // LUI t1,0x1000
        0x35290040U, // ORI t1,t1,0x40 -> cartridge source
        0xAD090004U, // SW t1,PI_CART_ADDR(t0)
        0x24090007U, // ADDIU t1,zero,7 -> eight bytes
        0xAD09000CU  // SW t1,PI_WR_LEN(t0), starts cart-to-RDRAM DMA
    };
    for (std::uint32_t i = 0; i < 8U; ++i)
        require(bus.write32(i * 4U, dmaProgram[i]),
                "write CPU program that configures PI DMA");
    for (unsigned i = 0; i < 8U; ++i)
        require(machine.stepCpu(), "CPU executes PI DMA setup instruction");

    std::uint32_t copied = 0;
    require(bus.read32(0x200U, copied) && copied == payload[0],
            "CPU-triggered PI DMA copies first instruction into RDRAM");
    require(bus.read32(0x204U, copied) && copied == payload[1],
            "CPU-triggered PI DMA copies second instruction into RDRAM");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusInterrupt) != 0U,
            "CPU-triggered PI DMA completes and raises PI interrupt");

    machine.cpu().reset(0xFFFFFFFF80000200ULL);
    require(machine.stepCpu(), "CPU fetches first cartridge payload instruction from RDRAM");
    require(machine.stepCpu(), "CPU fetches second cartridge payload instruction from RDRAM");
    require(machine.cpu().reg(8) == 0x1234U,
            "CPU executes first instruction copied from cartridge");
    require(machine.cpu().reg(9) == 0x1235U,
            "CPU executes second instruction copied from cartridge");
}


void testSiStatusRegisterIsMappedAndAcknowledged() {
    Bus bus;
    std::uint32_t status = 0xFFFFFFFFU;
    require(bus.region(Bus::kSiStatus) == m64plus::n64::BusRegion::SiRegisters,
            "SI status address is decoded as SI registers");
    require(bus.read32(Bus::kSiStatus, status) && status == 0U,
            "idle SI status register is readable and reports no pending work");
    require(bus.write32(Bus::kSiStatus, 0xFFFFFFFFU),
            "writing SI status acknowledges SI interrupt/error flags");
    require(bus.read32(Bus::kSiStatus, status) && status == 0U,
            "SI status write does not store arbitrary written bits");
}


void testPifRamWindowIsMappedForHleAccess() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t pifStatusWord = Bus::kPifRamBase + 0x3CU;
    std::uint32_t value = 0xFFFFFFFFU;

    require(bus.region(pifStatusWord) == m64plus::n64::BusRegion::PifRam,
            "PIF RAM status word address is decoded as PIF RAM");
    require(bus.read32(pifStatusWord, value) && value == 0U,
            "reset PIF RAM status word is readable and initialized to zero");
    require(bus.write32(pifStatusWord, 0x12345678U),
            "PIF RAM status word accepts a 32-bit write");
    require(bus.read32(pifStatusWord, value) && value == 0x12345678U,
            "PIF RAM status word preserves written bytes");

    const std::uint32_t program[] = {
        0x3C0FBFC0U, // LUI t7,0xBFC0
        0x35EF07FCU, // ORI t7,t7,0x07FC
        0x8DF80000U  // LW t8,0(t7)
    };
    for (std::size_t i = 0; i < 3U; ++i)
        require(bus.write32(static_cast<std::uint32_t>(i * 4U), program[i]),
                "write CPU program that reads the PIF RAM status word");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
            "CPU executes LUI, ORI, and LW from PIF RAM through KSEG1");
    require(!machine.cpu().hasLastException() &&
                machine.cpu().reg(24U) == 0x12345678U,
            "CPU reads the exact PIF RAM word without a data bus exception");
}


void testHleBootRejectsInvalidEntryWithoutResettingMachine() {
    N64Machine machine;
    std::vector<std::uint8_t> rom(0x1008U, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    // The cartridge header entry point is deliberately unaligned.
    rom[8] = 0x80U; rom[9] = 0x00U; rom[10] = 0x04U; rom[11] = 0x02U;
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load cartridge with invalid HLE entry point");
    require(machine.bus().rdram().write32(0x200U, 0xA1B2C3D4U),
            "seed RDRAM before rejected HLE boot");
    machine.cpu().reset(0xFFFFFFFF80001234ULL);

    require(!machine.bootCartridgeHle(),
            "HLE rejects an unaligned cartridge entry point");

    std::uint32_t value = 0U;
    require(machine.bus().rdram().read32(0x200U, value) && value == 0xA1B2C3D4U,
            "rejected HLE boot leaves existing RDRAM untouched");
    require(machine.cpu().pc() == 0xFFFFFFFF80001234ULL,
            "rejected HLE boot leaves CPU execution state untouched");
    require(machine.bus().read32(Bus::kCartridgeBase + 8U, value) &&
                value == 0x80000402U,
            "rejected HLE boot preserves the inserted cartridge header");
}

void testHleBootRejectsPayloadBeyondRdramWithoutResettingMachine() {
    N64Machine machine;
    // The HLE copy starts at 0x1FF000; a 0x2000-byte payload crosses 8 MiB.
    std::vector<std::uint8_t> rom(0x1000U + 0x2000U, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    rom[8] = 0x81U; rom[9] = 0xFFU; rom[10] = 0xF0U; rom[11] = 0x00U;
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load cartridge whose HLE payload exceeds RDRAM");
    require(machine.bus().rdram().write32(0x200U, 0x5A6B7C8DU),
            "seed RDRAM before oversized HLE boot");
    machine.cpu().reset(0xFFFFFFFF80005678ULL);

    require(!machine.bootCartridgeHle(),
            "HLE rejects payload extending beyond physical RDRAM");

    std::uint32_t value = 0U;
    require(machine.bus().rdram().read32(0x200U, value) && value == 0x5A6B7C8DU,
            "oversized HLE payload leaves existing RDRAM untouched");
    require(machine.cpu().pc() == 0xFFFFFFFF80005678ULL,
            "oversized HLE payload leaves CPU execution state untouched");
    require(machine.bus().cartridgeSize() == rom.size(),
            "oversized HLE rejection preserves the inserted cartridge");
}


void testHleBootAcceptsPayloadEndingExactlyAtRdramBoundary() {
    N64Machine machine;
    constexpr std::size_t kPayloadSize = 0x100000U;
    constexpr std::uint32_t kPhysicalEntry = 0x00700000U;
    std::vector<std::uint8_t> rom(0x1000U + kPayloadSize, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    // KSEG0 virtual entry maps to physical 0x700000; 1 MiB ends at 8 MiB.
    rom[8] = 0x80U; rom[9] = 0x70U; rom[10] = 0x00U; rom[11] = 0x00U;
    rom[0x1000U] = 0x12U;
    rom[0x1001U] = 0x34U;
    rom[0x1002U] = 0x56U;
    rom[0x1003U] = 0x78U;
    rom.back() = 0xA5U;
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load cartridge whose HLE payload ends exactly at RDRAM boundary");
    require(machine.bootCartridgeHle(),
            "HLE accepts a payload whose final byte is exactly at the RDRAM limit");

    std::uint32_t value = 0U;
    require(machine.bus().rdram().read32(kPhysicalEntry, value) &&
                value == 0x12345678U,
            "exact-boundary HLE boot copies the first payload word");
    std::uint8_t lastByte = 0U;
    require(machine.bus().rdram().read8(0x007FFFFFU, lastByte) && lastByte == 0xA5U,
            "exact-boundary HLE boot copies the final byte at the 8 MiB limit");
    require(machine.cpu().pc() == 0xFFFFFFFF80700000ULL,
            "HLE preserves the KSEG0 virtual entry point while copying to physical RDRAM");
}

void testCartridgeHleBootInitializesRdramDmemAndCpuState() {
    N64Machine machine;
    std::vector<std::uint8_t> rom(0x1008U, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    rom[8] = 0x80U; rom[9] = 0x00U; rom[10] = 0x04U; rom[11] = 0x00U;
    const std::uint32_t program[] = {0x24081234U, 0x25090001U};
    for (unsigned i = 0; i < 2U; ++i) {
        const std::uint32_t instruction = program[i];
        const std::size_t offset = 0x1000U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(instruction >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(instruction >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(instruction >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(instruction);
    }
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load synthetic cartridge for HLE boot");
    require(machine.bootCartridgeHle(), "HLE boot accepts valid cartridge entry point");

    std::uint32_t value = 0;
    require(machine.bus().read32(0x400U, value) && value == program[0],
            "HLE copies cartridge payload to header entry point in RDRAM");
    require(machine.bus().read32(0x404U, value) && value == program[1],
            "HLE copies following payload instruction to RDRAM");
    require(machine.bus().read32(Bus::kSpDmemBase, value) && value == 0x80371240U,
            "legacy HLE handoff copies cartridge header into SP DMEM");
    require(machine.bus().read32(Bus::kSpImemBase, value) && value == 0U,
            "legacy HLE handoff leaves SP IMEM reset");
    require(machine.bus().read32(0x300U, value) && value == 1U,
            "HLE publishes NTSC TV boot parameter");
    require(machine.bus().read32(0x308U, value) && value == 0xB0000000U,
            "HLE publishes cartridge ROM base");
    require(machine.bus().read32(0x310U, value) && value == 0x00063F3FU,
            "unknown CIC uses the encoded CIC-6102 OS identifier fallback");
    require(machine.bus().read32(0x318U, value) && value == 0x00800000U,
            "HLE publishes 8 MiB RDRAM size");
    require(machine.cpu().pc() == 0xFFFFFFFF80000400ULL,
            "HLE sets CPU PC to ROM header entry point");
    require(machine.cpu().reg(20U) == 1U && machine.cpu().reg(22U) == 0x3FU,
            "HLE sets NTSC and CIC-6102 boot arguments");
    require(machine.cpu().reg(29U) == 0xFFFFFFFFA4001FF0ULL,
            "HLE initializes boot stack in SP DMEM");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kStatus) == 0x34000000ULL,
            "HLE initializes CPU CP0 status");
    require(machine.stepCpu() && machine.stepCpu(),
            "CPU executes instructions loaded by HLE boot");
    m64plus::n64::InstructionSnapshot initialInstruction{};
    require(machine.cpu().initialInstructionTraceCount() == 2U &&
                machine.cpu().readInitialInstruction(0U, initialInstruction) &&
                initialInstruction.pc == 0xFFFFFFFF80000400ULL &&
                initialInstruction.instruction == program[0],
            "initial CPU trace preserves the first HLE boot instruction");
    require(machine.cpu().reg(8U) == 0x1234U && machine.cpu().reg(9U) == 0x1235U,
            "HLE-booted CPU executes cartridge entry code");
}


void testCartridgeIpl3HleExecutesRealDmemBootBlockWithoutPreloadingPayload() {
    N64Machine machine;
    std::vector<std::uint8_t> rom(0x1008U, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    rom[8] = 0x80U; rom[9] = 0x00U; rom[10] = 0x04U; rom[11] = 0x00U;

    // Synthetic IPL3 entry instruction: addiu t0, zero, 0x1234.
    const std::uint32_t ipl3Instruction = 0x24081234U;
    rom[0x40U] = static_cast<std::uint8_t>(ipl3Instruction >> 24U);
    rom[0x41U] = static_cast<std::uint8_t>(ipl3Instruction >> 16U);
    rom[0x42U] = static_cast<std::uint8_t>(ipl3Instruction >> 8U);
    rom[0x43U] = static_cast<std::uint8_t>(ipl3Instruction);

    // Distinct game payload at ROM 0x1000 must not be copied by the HLE.
    const std::uint32_t payloadInstruction = 0x24095678U;
    rom[0x1000U] = static_cast<std::uint8_t>(payloadInstruction >> 24U);
    rom[0x1001U] = static_cast<std::uint8_t>(payloadInstruction >> 16U);
    rom[0x1002U] = static_cast<std::uint8_t>(payloadInstruction >> 8U);
    rom[0x1003U] = static_cast<std::uint8_t>(payloadInstruction);

    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load synthetic cartridge for real IPL3 handoff test");
    require(machine.bootCartridgeIpl3Hle(),
            "HLE prepares the machine to execute cartridge IPL3");

    std::uint32_t value = 0;
    require(machine.bus().read32(Bus::kSpDmemBase + 0x40U, value) &&
                value == ipl3Instruction,
            "the actual IPL3 entry word is staged at SP DMEM offset 0x40");
    require(machine.bus().read32(0x400U, value) && value == 0U,
            "IPL3 HLE does not preload the game payload into RDRAM");
    require(machine.cpu().pc() == 0xFFFFFFFFA4000040ULL,
            "CPU starts at the real IPL3 entry address");
    require(machine.cpu().reg(11U) == 0xFFFFFFFFA4000040ULL &&
                machine.cpu().reg(29U) == 0xFFFFFFFFA4001FF0ULL,
            "IPL3 handoff provides entry pointer and DMEM stack");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kRandom) == 0x1FU,
            "VR4300 CP0 Random starts at the IPL3 reset value");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kPrId) == 0x00000B00ULL,
            "VR4300 CP0 PRId identifies the expected CPU implementation");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kStatus) == 0x34000000ULL,
            "IPL3 begins with the expected CP0 Status profile");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kConfig) == 0x7006E463ULL,
            "IPL3 begins with the expected VR4300 CP0 Config profile");
    require(machine.stepCpu(),
            "CPU fetches and executes the instruction from SP DMEM");
    require(machine.cpu().reg(8U) == 0x1234U,
            "executed IPL3 instruction updates the CPU register");
    require(machine.cpu().pc() == 0xFFFFFFFFA4000044ULL,
            "CPU advances from the first IPL3 instruction");
}

void testHleBootEnablesKusegTlbTranslation() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    std::vector<std::uint8_t> rom(0x100CU, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    rom[8] = 0x80U; rom[9] = 0x00U; rom[10] = 0x04U; rom[11] = 0x00U;

    // KSEG0 boot code jumps into KUSEG. The target instruction is present
    // at physical 0x2000 and will become visible only after the handler maps it.
    const std::uint32_t program[] = {
        0x3C080040U, // LUI t0, 0x0040
        0x01000008U, // JR t0
        0x00000000U  // delay-slot NOP
    };
    for (unsigned i = 0; i < 3U; ++i) {
        const std::uint32_t instruction = program[i];
        const std::size_t offset = 0x1000U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(instruction >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(instruction >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(instruction >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(instruction);
    }
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load synthetic cartridge for KUSEG TLB boot test");
    require(machine.bootCartridgeHle(),
            "HLE boots cartridge before testing mapped KUSEG access");

    const auto mtc0 = [](unsigned rt, unsigned rd) {
        return (0x10U << 26U) | (0x04U << 21U) | (rt << 16U) | (rd << 11U);
    };
    const std::uint32_t handler[] = {
        mtc0(12U, Cp0::kEntryHi),
        mtc0(13U, Cp0::kEntryLo0),
        mtc0(14U, Cp0::kEntryLo1),
        mtc0(15U, Cp0::kIndex),
        0x42000002U, // TLBWI
        0x42000018U  // ERET
    };
    for (std::size_t i = 0; i < sizeof(handler) / sizeof(handler[0]); ++i)
        require(machine.bus().write32(static_cast<std::uint32_t>(i * 4U), handler[i]),
                "install synthetic refill handler after HLE reset");

    require(machine.bus().write32(0x2000U, 0x24091234U),
            "place target instruction in physical RDRAM page");

    require(machine.stepCpu() && machine.stepCpu() && machine.stepCpu(),
            "execute KSEG0 jump and its delay slot");
    require(machine.cpu().pc() == 0x00400000U,
            "control flow reaches the unmapped KUSEG target");
    require(machine.stepCpu(),
            "unmapped KUSEG fetch raises a TLB miss after HLE boot");
    require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 2U &&
                machine.cpu().pc() == 0xFFFFFFFF80000000ULL &&
                machine.cpu().cp0().read(Cp0::kBadVAddr) == 0x00400000U,
            "HLE runtime routes KUSEG fetch through TLB and enters refill vector");

    machine.cpu().setRegister(12U, 0x00400000U); // EntryHi: faulting VPN2
    machine.cpu().setRegister(13U, 0x00000087U); // PFN 2, valid, dirty, global
    machine.cpu().setRegister(14U, 0x000000C7U); // PFN 3, valid, dirty, global
    machine.cpu().setRegister(15U, 0U);          // Index 0
    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "execute HLE-booted refill handler through ERET");

    require(machine.cpu().pc() == 0x00400000U &&
                (machine.cpu().cp0().read(Cp0::kStatus) & Cp0::kStatusExl) == 0U,
            "ERET returns to the original KUSEG fetch and clears EXL");
    require(machine.stepCpu() && machine.cpu().reg(9U) == 0x1234U,
            "TLB-mapped instruction fetch succeeds after ERET retry");
}




void testHleBootUsesDetectedCicAndTvProfile() {
    N64Machine machine;
    std::vector<std::uint8_t> rom(0x1008U, 0U);
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    rom[8] = 0x80U; rom[9] = 0x00U; rom[10] = 0x04U; rom[11] = 0x00U;
    rom[0x3EU] = static_cast<std::uint8_t>('P'); // PAL region
    // Build canonical big-endian IPL3 words whose sum identifies CIC-X103.
    std::uint64_t remaining = 0x000000D6497E414BULL;
    for (std::size_t i = 0; i < 0xFC0U / 4U && remaining != 0U; ++i) {
        const std::uint32_t word = remaining > 0xFFFFFFFFULL
            ? 0xFFFFFFFFU : static_cast<std::uint32_t>(remaining);
        remaining -= word;
        const std::size_t offset = 0x40U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(word >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(word >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(word >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(word);
    }
    require(remaining == 0U, "synthetic IPL3 checksum fits the bootcode area");
    const std::uint32_t program[] = {0x24081234U, 0x25090001U};
    for (unsigned i = 0; i < 2U; ++i) {
        const std::uint32_t instruction = program[i];
        const std::size_t offset = 0x1000U + i * 4U;
        rom[offset] = static_cast<std::uint8_t>(instruction >> 24U);
        rom[offset + 1U] = static_cast<std::uint8_t>(instruction >> 16U);
        rom[offset + 2U] = static_cast<std::uint8_t>(instruction >> 8U);
        rom[offset + 3U] = static_cast<std::uint8_t>(instruction);
    }
    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load synthetic CIC-X103 PAL cartridge");
    require(machine.bootCartridgeHle(), "HLE boots with detected CIC-X103 and PAL");
    std::uint32_t value = 0;
    require(machine.cpu().reg(20U) == 0U,
            "HLE passes detected PAL TV type in s4");
    require(machine.cpu().reg(22U) == 0x78U,
            "HLE passes detected CIC-X103 seed in s6");
    require(machine.bus().read32(0x300U, value) && value == 0U,
            "HLE publishes detected PAL TV type");
    require(machine.bus().read32(0x310U, value) && value == 0x0002783FU,
            "HLE publishes detected CIC-X103 OS ID");
}


void testCp0RandomCyclesWithinWiredBoundary() {
    m64plus::n64::Cp0 cp0;
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 31U,
            "CP0 reset initializes Random to entry 31");

    require(cp0.write(m64plus::n64::Cp0::kWired, 29U),
            "set Wired to reserve entries 0 through 29");
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 31U,
            "Wired write restarts Random at entry 31");
    cp0.tick();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 30U,
            "Random decrements from 31 to 30");
    cp0.tick();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 29U,
            "Random reaches the Wired boundary before wrapping");
    cp0.tick();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 31U,
            "Random wraps to 31 on the tick after reaching Wired");

    require(cp0.write(m64plus::n64::Cp0::kWired, 0U),
            "set Wired to zero");
    for (unsigned i = 0; i < 32U; ++i) cp0.tick();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 31U,
            "Random cycles through entries 31 to 1 when Wired is zero");

    require(cp0.write(m64plus::n64::Cp0::kWired, 31U),
            "set Wired to the final TLB entry");
    cp0.tick();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 31U,
            "Random remains at 31 when all lower entries are wired");

    require(cp0.write(m64plus::n64::Cp0::kWired, 0U),
            "clear Wired before testing Random software bit");
    require(cp0.write(m64plus::n64::Cp0::kRandom, 0x20U),
            "software can write the VR4300 Random bit 5");
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 0x3FU,
            "Random bit 5 is writable while hardware-owned low bits are preserved");
    cp0.tickRandom();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 0x3EU,
            "Random tick preserves bit 5 while decrementing the low index");
    require(cp0.write(m64plus::n64::Cp0::kRandom, 0x07U),
            "software can clear Random bit 5");
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 30U,
            "writes to Random cannot alter the hardware-owned TLB index bits");
    cp0.tickRandom();
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 29U,
            "Random low bits continue cycling after bit 5 is cleared");
}


void testCp0RandomWiredBoundaryEdgeValuesAndSoftwareBit() {
    using m64plus::n64::Cp0;
    Cp0 cp0;
    const struct Case { std::uint64_t wired; std::uint64_t first; std::uint64_t second; } cases[] = {
        {0U, 30U, 29U},
        {1U, 30U, 29U},
        {30U, 30U, 31U},
        {31U, 31U, 31U},
    };
    for (const auto& item : cases) {
        require(cp0.write(Cp0::kWired, item.wired), "set Wired boundary edge value");
        require(cp0.read(Cp0::kRandom) == 31U,
                "every Wired write resets Random low bits to 31");
        cp0.tickRandom();
        require((cp0.read(Cp0::kRandom) & 0x1FULL) == item.first,
                "Random first transition respects each Wired boundary");
        cp0.tickRandom();
        require((cp0.read(Cp0::kRandom) & 0x1FULL) == item.second,
                "Random second transition respects each Wired boundary");
    }

    require(cp0.write(Cp0::kWired, 0x21U),
            "Wired accepts software-visible bit 5 independently of low boundary");
    require(cp0.read(Cp0::kWired) == 0x21U,
            "Wired reads back bit 5 and low boundary");
    require(cp0.read(Cp0::kRandom) == 31U,
            "writing Wired bit 5 still resets Random");
    require(cp0.write(Cp0::kRandom, 0x20U),
            "set Random software-visible bit 5");
    cp0.tickRandom();
    require(cp0.read(Cp0::kRandom) == 0x3EU,
            "Random bit 5 is preserved while low bits obey Wired[4:0]");
}

void testCpuExceptionAdvancesCp0TimersWithoutRetiringInstruction() {
    N64Machine machine;
    require(machine.bus().write32(0U, 0x7000003FU),
            "write reserved instruction for CP0 timer exception test");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kCount, 40U),
            "initialize Count before exception");
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kCompare, 100U),
            "set Compare away from exception test Count");

    require(machine.stepCpu(), "CPU handles reserved instruction exception");
    require(machine.cpu().instructionsExecuted() == 0U,
            "exception does not retire an instruction");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kCount) == 41U,
            "exception advances CP0 Count exactly once");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kRandom) == 30U,
            "legacy exception tick advances CP0 Random exactly once");
}

void testCp0CountAndRandomCanAdvanceIndependently() {
    m64plus::n64::Cp0 cp0;
    require(cp0.write(m64plus::n64::Cp0::kCount, 10U), "initialize Count");
    require(cp0.write(m64plus::n64::Cp0::kCompare, 11U), "set Compare");
    cp0.tickRandom();
    require(cp0.read(m64plus::n64::Cp0::kCount) == 10U,
            "Random-only tick leaves Count unchanged");
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 30U,
            "Random-only tick advances Random");
    cp0.tickCount();
    require(cp0.read(m64plus::n64::Cp0::kCount) == 11U,
            "Count-only tick advances Count");
    require((cp0.read(m64plus::n64::Cp0::kCause) & (1ULL << 15U)) != 0,
            "Count-only tick raises timer pending at Compare");
    require(cp0.read(m64plus::n64::Cp0::kRandom) == 30U,
            "Count-only tick leaves Random unchanged");
}

void testCp0ErrorLevelMasksInterrupts() {
    m64plus::n64::Cp0 cp0;
    cp0.setExternalInterrupt(true);
    constexpr std::uint64_t interruptEnable = 1ULL;
    constexpr std::uint64_t errorLevel = 1ULL << 2U;
    constexpr std::uint64_t externalInterruptMask = 1ULL << 10U;
    require(cp0.write(m64plus::n64::Cp0::kStatus,
                      interruptEnable | errorLevel | externalInterruptMask),
            "enable external interrupt while ERL is set");
    require(!cp0.interruptRequested(),
            "ERL masks interrupts even when IE and the interrupt mask are set");
    require(cp0.write(m64plus::n64::Cp0::kStatus,
                      interruptEnable | externalInterruptMask),
            "clear ERL while retaining interrupt enables");
    require(cp0.interruptRequested(),
            "pending external interrupt is accepted after ERL is cleared");
}

void testCpuNmiBypassesInterruptMaskAndUsesErrorEpc() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    auto& cpu = machine.cpu();
    constexpr std::uint64_t restartPc = 0xFFFFFFFF80001234ULL;
    constexpr std::uint64_t savedEpc = 0xFFFFFFFF80005678ULL;
    constexpr std::uint64_t softwarePending = 1ULL << 8U;
    constexpr std::uint64_t statusBeforeNmi =
        Cp0::kStatusIe | Cp0::kStatusExl;

    // Exercise the hardware-owned TS transition directly: the CPU exposes
    // CP0 as const, and software must not be able to write Status.TS.
    Cp0 shutdownCp0;
    shutdownCp0.setTlbShutdown();
    require((shutdownCp0.read(Cp0::kStatus) & (1ULL << 21U)) != 0U,
            "hardware TLB shutdown sets the read-only TS bit");
    shutdownCp0.raiseNmi(restartPc);
    require((shutdownCp0.read(Cp0::kStatus) & (1ULL << 21U)) == 0U,
            "NMI clears the hardware TLB shutdown state");

    cpu.reset(restartPc);
    require(cpu.setCp0Register(Cp0::kStatus, statusBeforeNmi),
            "seed EXL and IE before NMI");
    require(cpu.setCp0Register(Cp0::kEpc, savedEpc),
            "seed ordinary EPC before NMI");
    require(cpu.setCp0Register(Cp0::kCause, softwarePending),
            "seed software interrupt pending before NMI");
    cpu.requestNmi();

    require(machine.stepCpu(), "CPU accepts NMI while EXL and interrupt masking are active");
    require(cpu.pc() == 0xFFFFFFFFBFC00000ULL,
            "NMI enters the bootstrap exception vector");
    require(cpu.cp0().read(Cp0::kErrorEpc) == restartPc,
            "NMI stores the restart address in ErrorEPC");
    require(cpu.cp0().read(Cp0::kEpc) == savedEpc,
            "NMI preserves the ordinary EPC register");
    require(cpu.cp0().read(Cp0::kCause) == softwarePending,
            "NMI preserves the ordinary Cause register");
    const std::uint64_t status = cpu.cp0().read(Cp0::kStatus);
    require((status & (Cp0::kStatusErl | Cp0::kStatusBev)) ==
                (Cp0::kStatusErl | Cp0::kStatusBev),
            "NMI sets ERL and BEV");
    require((status & (1ULL << 20U)) != 0U,
            "NMI sets the Status SR bit");
    require((status & Cp0::kStatusExl) != 0U,
            "NMI preserves an already-set EXL bit");
}

void testCpuNmiInvalidatesLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x248U;
    constexpr std::uint32_t initial = 0xA1B2C3D4U;

    require(bus.write32(0x000U, 0xC1090000U),
            "write LL before NMI");
    require(bus.write32(0x0180U, 0xE1090000U),
            "write SC at general exception vector after NMI-vector fetch fault");
    require(bus.write32(dataAddress, initial),
            "initialize NMI LL/SC target");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, dataAddress);
    require(machine.stepCpu(), "LL establishes reservation before NMI");
    cpu.requestNmi();
    require(machine.stepCpu(), "CPU accepts NMI between instructions");
    require(cpu.pc() == 0xFFFFFFFFBFC00000ULL,
            "NMI transfers control to bootstrap vector");

    // This test machine has no boot ROM image installed. Keep ERL active,
    // but clear BEV through the test harness so the subsequent bus exception
    // is routed to the writable RDRAM-backed general vector.
    const std::uint64_t statusAfterNmi =
        cpu.cp0().read(m64plus::n64::Cp0::kStatus);
    require((statusAfterNmi & m64plus::n64::Cp0::kStatusErl) != 0U,
            "NMI leaves Error Level active");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               statusAfterNmi & ~m64plus::n64::Cp0::kStatusBev),
            "clear BEV in test harness to expose writable exception vector");
    // Fetching the NMI vector now raises a bus-instruction exception; the
    // general handler executes SC to prove NMI discarded the LL reservation.
    require(machine.stepCpu(), "unmapped bootstrap fetch raises bus instruction exception");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 6U,
            "missing bootstrap ROM reports Bus Instruction exception");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "bus instruction exception enters the non-BEV general vector");
    require(machine.stepCpu(), "SC executes after NMI and vector fetch exception");

    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after NMI does not modify reserved memory");
    require(cpu.reg(9U) == 0U,
            "SC reports failure because NMI invalidated the LLbit");
}


void testCp0CountCompareTimerInterrupt() {
    using m64plus::n64::Cp0;
    Cp0 cp0;

    constexpr std::uint64_t timerMask = 1ULL << 15U;
    require(cp0.write(Cp0::kStatus, Cp0::kStatusIe | timerMask),
            "enable global and timer interrupts");
    require(cp0.write(Cp0::kCount, 0xFFFFFFFEULL),
            "initialize Count before timer match");
    require(cp0.write(Cp0::kCompare, 0xFFFFFFFFULL),
            "set Compare to next Count value");

    cp0.tick();
    require(cp0.read(Cp0::kCount) == 0xFFFFFFFFULL,
            "Count increments to Compare");
    require((cp0.read(Cp0::kCause) & timerMask) != 0U,
            "Count reaching Compare asserts timer pending bit");
    require(cp0.interruptRequested(),
            "enabled timer pending bit requests an interrupt");

    require(cp0.write(Cp0::kCompare, 0U),
            "writing Compare clears the timer pending bit");
    require((cp0.read(Cp0::kCause) & timerMask) == 0U,
            "Compare write clears timer pending state");
    require(!cp0.interruptRequested(),
            "cleared timer pending bit no longer requests interrupt");

    require(cp0.write(Cp0::kCount, 0xFFFFFFFFULL),
            "set Count to its maximum value");
    require(cp0.write(Cp0::kCompare, 0U),
            "set Compare to wrapped Count value");
    cp0.tick();
    require(cp0.read(Cp0::kCount) == 0U,
            "Count wraps from 32-bit maximum to zero");
    require((cp0.read(Cp0::kCause) & timerMask) != 0U,
            "timer interrupt triggers when Count wraps to Compare");

    require(cp0.write(Cp0::kStatus, Cp0::kStatusIe),
            "mask the timer interrupt source");
    require(!cp0.interruptRequested(),
            "masked timer pending bit does not request an interrupt");
}


void testCpuAcceptsCp0TimerInterruptBetweenInstructions() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0x000U, 0x25080001U), "write first ADDIU before timer interrupt");
    require(bus.write32(0x004U, 0x25080001U), "write second ADDIU before timer interrupt");
    require(bus.write32(0x008U, 0x25080001U), "write instruction interrupted by timer");
    require(bus.write32(0x180U, 0x42000018U), "write ERET at timer interrupt vector");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t timerMask = 1ULL << 15U;
    require(cpu.setCp0Register(m64plus::n64::Cp0::kCount, 0U),
            "initialize Count before CPU timer interrupt");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kCompare, 2U),
            "schedule timer interrupt after two CPU instructions");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusIe | timerMask),
            "enable global and timer interrupt in CPU Status");

    require(machine.stepCpu(), "CPU executes first instruction before timer match");
    require(machine.stepCpu(), "CPU executes second instruction and timer becomes pending");
    require(cpu.pc() == 0xFFFFFFFF80000008ULL,
            "CPU reaches next instruction after timer match");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & timerMask) != 0U,
            "timer match sets Cause.IP7");

    require(machine.stepCpu(), "CPU accepts timer interrupt before next instruction");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "timer interrupt transfers control to general exception vector");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEpc) == 0xFFFFFFFF80000008ULL,
            "timer interrupt saves the next instruction address in EPC");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & 0x7CU) == 0U,
            "timer interrupt records Interrupt exception code");
    require(cpu.cp0().exceptionLevel(),
            "timer interrupt sets CP0 EXL before entering handler");
    require(cpu.reg(8U) == 2U,
            "interrupted instruction does not execute before handler entry");
}

void testCpuDefersTimerInterruptUntilAfterBranchDelaySlot() {
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0x000U, 0x10000001U), "write taken BEQ before timer interrupt");
    require(bus.write32(0x004U, 0x25080001U), "write ADDIU in branch delay slot");
    require(bus.write32(0x008U, 0x25290001U), "write target instruction after delay slot");
    require(bus.write32(0x180U, 0x42000018U), "write ERET at deferred timer handler");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t timerMask = 1ULL << 15U;
    require(cpu.setCp0Register(m64plus::n64::Cp0::kCount, 0U),
            "initialize Count before branch-delay timer test");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kCompare, 1U),
            "schedule timer interrupt immediately after branch");
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusIe | timerMask),
            "enable timer interrupt before branch");

    require(machine.stepCpu(), "CPU executes branch while timer is not yet pending");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & timerMask) != 0U,
            "timer becomes pending after branch instruction");
    require(cpu.pc() == 0xFFFFFFFF80000004ULL,
            "CPU points to branch delay slot while interrupt is pending");

    require(machine.stepCpu(), "CPU executes delay slot instead of taking interrupt");
    require(cpu.reg(8U) == 1U,
            "branch delay-slot instruction executes before timer interrupt");
    require(cpu.pc() == 0xFFFFFFFF80000008ULL,
            "taken branch reaches its target after delay slot");

    require(machine.stepCpu(), "CPU accepts pending timer interrupt after delay slot");
    require(cpu.pc() == 0xFFFFFFFF80000180ULL,
            "deferred timer interrupt enters general exception vector");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEpc) == 0xFFFFFFFF80000008ULL,
            "deferred interrupt saves branch target as EPC");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 31U)) == 0U,
            "deferred interrupt does not incorrectly set Cause.BD");
    require(cpu.reg(9U) == 0U,
            "target instruction does not execute before deferred interrupt handler");
}

void testCpuGeneralExceptionUsesBootVectorWhenBevIsSet() {
    N64Machine machine;
    require(machine.bus().write32(0U, 0x0000000CU),
            "write SYSCALL for BEV exception-vector test");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                               m64plus::n64::Cp0::kStatusBev),
            "enable BEV before raising general exception");

    require(machine.stepCpu(), "CPU handles SYSCALL with BEV enabled");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 8U,
            "BEV test records the SYSCALL exception");
    require(cpu.pc() == 0xFFFFFFFFBFC00380ULL,
            "general exception with BEV set enters boot exception vector");
    require(cpu.cp0().read(m64plus::n64::Cp0::kEpc) ==
                0xFFFFFFFF80000000ULL,
            "BEV exception preserves the faulting instruction address in EPC");
    require(cpu.cp0().exceptionLevel(),
            "BEV exception sets EXL before entering boot vector");
}

void testCpuNestedExceptionPreservesEpcAndBranchDelay() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();

    // The first exception occurs in a branch delay slot, setting EPC and BD.
    require(bus.write32(0x000U, 0x10000001U),
            "write initial branch before first delay-slot exception");
    require(bus.write32(0x004U, 0x0000000CU),
            "write first SYSCALL in branch delay slot");

    // The handler then causes another exception in its own branch delay slot.
    require(bus.write32(0x180U, 0x10000001U),
            "write handler branch before nested delay-slot exception");
    require(bus.write32(0x184U, 0x0000000CU),
            "write nested SYSCALL in handler branch delay slot");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(machine.stepCpu(), "execute branch before first exception");
    require(machine.stepCpu(), "take first SYSCALL exception in branch delay slot");
    constexpr std::uint64_t expectedEpc = 0xFFFFFFFF80000000ULL;
    constexpr std::uint64_t causeBd = 1ULL << 31U;
    require(cpu.cp0().read(Cp0::kEpc) == expectedEpc &&
                (cpu.cp0().read(Cp0::kCause) & causeBd) != 0U,
            "first delay-slot exception records branch EPC and sets BD");

    require(machine.stepCpu(), "execute handler branch with EXL already set");
    require(machine.stepCpu(), "take nested SYSCALL in handler delay slot");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 8U,
            "nested delay-slot SYSCALL is recorded");
    require(cpu.cp0().read(Cp0::kEpc) == expectedEpc,
            "nested exception while EXL is set preserves the original EPC");
    require((cpu.cp0().read(Cp0::kCause) & causeBd) != 0U,
            "nested exception while EXL is set preserves the original BD bit");
    require(cpu.cp0().exceptionLevel(),
            "nested exception leaves EXL set");
}


void testCpuSyscallAndBreakpointExceptions() {
    const struct ExceptionCase {
        std::uint32_t instruction;
        std::uint8_t code;
        const char* description;
    } cases[] = {
        {0x0000000CU, 8U, "SYSCALL"},
        {0x0000000DU, 9U, "BREAK"},
        {0x0001234CU, 8U, "SYSCALL with code field"},
        {0x0001234DU, 9U, "BREAK with code field"}
    };
    for (const auto& item : cases) {
        N64Machine machine;
        require(machine.bus().write32(0U, item.instruction),
                "write syscall/break instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.runCpuInstructions(1U) == 0U,
                "syscall/break stops normal instruction execution");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == item.code,
                item.description);
        require(machine.cpu().lastExceptionInstruction() == item.instruction,
                "syscall/break records the triggering instruction");
        require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) ==
                0xFFFFFFFF80000000ULL,
                "syscall/break stores instruction address in EPC");
        require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & 0x7CU) ==
                (static_cast<std::uint64_t>(item.code) << 2U),
                "syscall/break stores the correct Cause exception code");
        require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                "syscall/break enters general exception vector");
    }
}

void testCpuSyscallAndBreakpointInBranchDelaySlot() {
    const struct DelayCase {
        std::uint32_t instruction;
        std::uint8_t code;
    } cases[] = {
        {0x0000000CU, 8U},
        {0x0000000DU, 9U}
    };
    for (const auto& item : cases) {
        N64Machine machine;
        require(machine.bus().write32(0U, 0x10000001U),
                "write branch before syscall/break delay-slot test");
        require(machine.bus().write32(4U, item.instruction),
                "write syscall/break in branch delay slot");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(), "execute branch before syscall/break");
        require(machine.stepCpu(), "take syscall/break from branch delay slot");
        require(machine.cpu().lastExceptionCode() == item.code,
                "delay-slot syscall/break raises the correct exception");
        require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) ==
                0xFFFFFFFF80000000ULL,
                "delay-slot syscall/break records branch address in EPC");
        require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) &
                 (1ULL << 31U)) != 0U,
                "delay-slot syscall/break sets Cause.BD");
        require(((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) >> 2U) &
                 0x1FU) == item.code,
                "delay-slot syscall/break records the exception code in Cause.ExcCode");
    }
}

void testCpuSpecialTrapInstructions() {
    const struct TrapCase {
        std::uint32_t instruction;
        std::uint64_t left;
        std::uint64_t right;
        bool traps;
        const char* description;
    } cases[] = {
        {0x01090030U, 5U, 5U, true, "TGE traps when signed left >= right"},
        {0x01090031U, 4U, 5U, false, "TGEU does not trap when left < right"},
        {0x01090032U, 4U, 5U, true, "TLT traps when signed left < right"},
        {0x01090033U, 5U, 4U, false, "TLTU does not trap when left >= right"},
        {0x01090034U, 7U, 7U, true, "TEQ traps when operands are equal"},
        {0x01090036U, 7U, 8U, true, "TNE traps when operands differ"},
        {0x01090030U, 4U, 5U, false, "TGE does not trap when left < right"},
        {0x01090031U, 5U, 4U, true, "TGEU traps when left >= right"},
        {0x01090032U, 5U, 4U, false, "TLT does not trap when left >= right"},
        {0x01090033U, 4U, 5U, true, "TLTU traps when left < right"},
        {0x01090034U, 7U, 8U, false, "TEQ does not trap when operands differ"},
        {0x01090036U, 7U, 7U, false, "TNE does not trap when operands are equal"},
        {0x01090030U, 0xFFFFFFFFFFFFFFFFULL, 0U, false,
         "TGE uses signed comparison for negative values"},
        {0x01090032U, 0xFFFFFFFFFFFFFFFFULL, 0U, true,
         "TLT uses signed comparison for negative values"}
    };
    for (const auto& item : cases) {
        N64Machine machine;
        require(machine.bus().write32(0U, item.instruction),
                "write SPECIAL trap instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, item.left);
        machine.cpu().setRegister(9U, item.right);
        require(machine.stepCpu(), item.description);
        if (item.traps) {
            require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 13U,
                    "taken SPECIAL trap raises Trap exception");
            require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                    "taken SPECIAL trap enters general exception vector");
            require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) ==
                    0xFFFFFFFF80000000ULL,
                    "taken SPECIAL trap records its instruction address");
        } else {
            require(!machine.cpu().hasLastException(),
                    "untaken SPECIAL trap does not raise an exception");
            require(machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                    "untaken SPECIAL trap continues to next instruction");
        }
    }
}

void testCpuR4300DataCacheHitWritebackInstruction() {
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD000000U),
                "write CACHE Index_Invalidate_I instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute R4300 instruction-cache Index_Invalidate operation");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE 0x00 completes without exception in coherent-memory mode");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD010000U),
                "write CACHE Index_Writeback_Inv_D instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute R4300 data-cache Index_Writeback_Inv operation");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE 0x01 completes without exception in coherent-memory mode");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD080000U),
                "write CACHE Index_Store_Tag_I instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute R4300 instruction-cache Index_Store_Tag operation");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE 0x08 completes without exception in coherent-memory mode");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD100000U),
                "write CACHE Hit_Invalidate_I instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute R4300 instruction-cache Hit_Invalidate operation");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE 0x10 completes without exception in coherent-memory mode");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD190000U),
                "write CACHE Hit_Writeback D instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute aligned R4300 data-cache Hit_Writeback operation");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE 0x19 completes without exception in coherent-memory mode");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD190001U),
                "write CACHE Hit_Writeback D instruction with byte offset");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "execute CACHE with a non-word-aligned effective address");
        require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "CACHE accepts byte offsets; its address is used for cache-line selection");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD180000U),
                "write unsupported CACHE operation");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, 0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(),
                "stop on unsupported R4300 CACHE operation");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 10U,
                "unsupported CACHE operation remains a Reserved Instruction");
    }
}

void testCpuR4300CachePrivilegeAndTlbTranslation() {
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0xBD000000U),
                "write CACHE instruction for User-mode CU0 check");
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 2ULL << 3U),
                "enter 32-bit User mode with CU0 disabled");
        cpu.setRegister(8U, 0x00001000U);
        require(machine.stepCpu(), "execute CACHE with CU0 disabled in User mode");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
                "CACHE raises Coprocessor Unusable when CU0 is disabled");
        require(((cpu.cp0().read(m64plus::n64::Cp0::kCause) >> 28U) & 3U) == 0U,
                "CACHE Coprocessor Unusable exception identifies CP0");
    }
    {
        N64Machine machine;
        require(machine.bus().write32(0U, 0x42000002U),
                "write TLBWI setup instruction for CACHE TLB-miss check");
        require(machine.bus().write32(4U, 0xBD000000U),
                "write CACHE instruction after mapped TLB setup");
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryHi, 0U),
                "select virtual page zero for instruction-fetch mapping");
        require(cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo0, 6U) &&
                    cpu.setCp0Register(m64plus::n64::Cp0::kEntryLo1, 6U),
                "configure valid dirty even and odd instruction pages");
        require(machine.stepCpu(), "install valid TLB mapping for CACHE instruction fetch");
        require(!cpu.hasLastException(), "TLBWI setup completes without exception");
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                    (2ULL << 3U) | m64plus::n64::Cp0::kStatusCu0),
                "enter User mode with CU0 enabled");
        cpu.setRegister(8U, 0x00400000U);
        cpu.setTlbEnabled(true);
        require(machine.stepCpu(), "execute CACHE through an unmapped TLB address");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 2U,
                "CACHE raises TLB Load on a mapped-segment TLB miss");
        require(cpu.cp0().read(m64plus::n64::Cp0::kBadVAddr) == 0x00400000U,
                "CACHE TLB miss records its virtual address in BadVAddr");
    }
}

void testCpuSyncInstructionAndReservedFields() {
    const std::uint32_t validSync[] = {
        0x0000000FU, // SYNC stype 0
        0x0000004FU, // SYNC stype 1
        0x000007CFU  // SYNC stype 31
    };
    for (const std::uint32_t instruction : validSync) {
        N64Machine machine;
        require(machine.bus().write32(0U, instruction), "write valid SYNC instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(), "execute valid SYNC instruction");
        require(!machine.cpu().hasLastException() &&
                machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                "valid SYNC completes without exception");
    }

    {
        N64Machine machine;
        Bus& bus = machine.bus();
        require(bus.write32(0x000U, 0x10000001U), "write branch before SYNC delay slot");
        require(bus.write32(0x004U, 0x0000000FU), "write SYNC in branch delay slot");
        require(bus.write32(0x008U, 0x240A0001U), "write branch target after SYNC");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.stepCpu(), "execute branch before SYNC delay slot");
        require(machine.stepCpu(), "execute SYNC in branch delay slot");
        require(!machine.cpu().hasLastException() &&
                machine.cpu().pc() == 0xFFFFFFFF80000008ULL,
                "SYNC is legal in a branch delay slot and preserves branch target");
        require(machine.stepCpu() && machine.cpu().reg(10U) == 1U,
                "execution continues at branch target after delay-slot SYNC");
    }

    const std::uint32_t invalidSync[] = {
        0x0020000FU, // rs != 0
        0x0001000FU, // rt != 0
        0x0000080FU  // rd != 0
    };
    for (const std::uint32_t instruction : invalidSync) {
        N64Machine machine;
        require(machine.bus().write32(0U, instruction), "write invalid SYNC encoding");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.runCpuInstructions(1U) == 0U,
                "invalid SYNC encoding raises an exception");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 10U &&
                machine.cpu().lastExceptionInstruction() == instruction,
                "invalid SYNC encoding raises Reserved Instruction");
    }
}

void testCpuMoveConditionalInstructions() {
    const struct MoveCase {
        std::uint32_t instruction;
        std::uint64_t source;
        std::uint64_t condition;
        std::uint64_t expected;
        const char* description;
    } cases[] = {
        {0x0109500AU, 0x123456789ABCDEF0ULL, 0U,
         0x123456789ABCDEF0ULL, "MOVZ copies source when condition is zero"},
        {0x0109500AU, 0x123456789ABCDEF0ULL, 1U,
         0xA5A5A5A5A5A5A5A5ULL, "MOVZ preserves destination when condition is nonzero"},
        {0x0109500BU, 0xFEDCBA9876543210ULL, 1U,
         0xFEDCBA9876543210ULL, "MOVN copies source when condition is nonzero"},
        {0x0109500BU, 0xFEDCBA9876543210ULL, 0U,
         0xA5A5A5A5A5A5A5A5ULL, "MOVN preserves destination when condition is zero"}
    };
    for (const auto& item : cases) {
        N64Machine machine;
        require(machine.bus().write32(0U, item.instruction),
                "write conditional move instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, item.source);
        machine.cpu().setRegister(9U, item.condition);
        machine.cpu().setRegister(10U, 0xA5A5A5A5A5A5A5A5ULL);
        require(machine.stepCpu(), item.description);
        require(machine.cpu().reg(10U) == item.expected,
                "conditional move updates destination only when condition matches");
        require(!machine.cpu().hasLastException(),
                "valid conditional move does not raise an exception");
    }

    const struct DelaySlotCase {
        std::uint32_t moveInstruction;
        std::uint64_t condition;
        std::uint64_t expected;
        const char* description;
    } delaySlotCases[] = {
        {0x0109500AU, 0U, 0x123456789ABCDEF0ULL,
         "MOVZ executes in a branch delay slot"},
        {0x0109500BU, 1U, 0xFEDCBA9876543210ULL,
         "MOVN executes in a branch delay slot"}
    };
    for (const auto& item : delaySlotCases) {
        N64Machine machine;
        Bus& bus = machine.bus();
        require(bus.write32(0x000U, 0x10000002U),
                "write branch before conditional move delay slot");
        require(bus.write32(0x004U, item.moveInstruction),
                "write conditional move in branch delay slot");
        require(bus.write32(0x00CU, 0x240B0001U),
                "write branch target instruction");
        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80000000ULL);
        cpu.setRegister(8U, item.expected);
        cpu.setRegister(9U, item.condition);
        cpu.setRegister(10U, 0xA5A5A5A5A5A5A5A5ULL);
        require(machine.stepCpu(), "execute branch before conditional move");
        require(machine.stepCpu(), item.description);
        require(cpu.reg(10U) == item.expected,
                "conditional move takes effect in branch delay slot");
        require(cpu.pc() == 0xFFFFFFFF8000000CU,
                "conditional move delay slot preserves branch target");
        require(!cpu.hasLastException(),
                "conditional move in delay slot does not raise an exception");
    }
}

void testCpuRegimmTrapImmediateInstructions() {
    const struct TrapImmediateCase {
        unsigned rt;
        std::uint64_t value;
        std::uint16_t immediate;
        bool traps;
        const char* description;
    } cases[] = {
        {0x08U, 5U, 5U, true, "TGEI traps when signed value >= immediate"},
        {0x08U, 4U, 5U, false, "TGEI does not trap below immediate"},
        {0x09U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, true,
         "TGEIU compares against sign-extended unsigned immediate"},
        {0x09U, 0x7FFFFFFFFFFFFFFFULL, 0xFFFFU, false,
         "TGEIU does not trap below sign-extended unsigned immediate"},
        {0x0AU, 4U, 5U, true, "TLTI traps when signed value < immediate"},
        {0x0AU, 5U, 5U, false, "TLTI does not trap at equality"},
        {0x0BU, 0x7FFFFFFFFFFFFFFFULL, 0xFFFFU, true,
         "TLTIU uses sign-extended immediate as unsigned value"},
        {0x0BU, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, false,
         "TLTIU does not trap when unsigned value equals immediate"},
        {0x0CU, 0xFFFFFFFFFFFFFFFBU, 0xFFFBU, true,
         "TEQI compares with sign-extended immediate"},
        {0x0CU, 5U, 6U, false, "TEQI does not trap for unequal values"},
        {0x0EU, 5U, 5U, false, "TNEI does not trap for equal values"},
        {0x0EU, 6U, 5U, true, "TNEI traps for unequal values"}
    };
    for (const auto& item : cases) {
        N64Machine machine;
        const std::uint32_t instruction = (0x01U << 26U) | (8U << 21U) |
            (item.rt << 16U) | item.immediate;
        require(machine.bus().write32(0U, instruction),
                "write REGIMM trap-immediate instruction");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        machine.cpu().setRegister(8U, item.value);
        require(machine.stepCpu(), item.description);
        if (item.traps) {
            require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 13U,
                    "REGIMM trap-immediate raises Trap exception");
            require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                    "REGIMM trap-immediate enters general exception vector");
            require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) ==
                    0xFFFFFFFF80000000ULL,
                    "REGIMM trap-immediate records instruction address");
        } else {
            require(!machine.cpu().hasLastException() &&
                    machine.cpu().pc() == 0xFFFFFFFF80000004ULL,
                    "untaken REGIMM trap-immediate continues normally");
        }
    }

    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x10000001U), "write branch before trap-immediate");
    require(bus.write32(4U, 0x05080005U), "write TGEI in branch delay slot");
    machine.cpu().reset(0xFFFFFFFF80000000ULL);
    machine.cpu().setRegister(8U, 5U);
    require(machine.stepCpu(), "execute branch before delay-slot TGEI");
    require(machine.stepCpu(), "execute legal TGEI in branch delay slot");
    require(machine.cpu().hasLastException() &&
            machine.cpu().lastExceptionCode() == 13U,
            "trap-immediate in delay slot raises Trap exception");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) ==
            0xFFFFFFFF80000000ULL,
            "delay-slot trap records branch address in EPC");
    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) &
            (1ULL << 31U)) != 0U,
            "delay-slot trap sets Cause.BD");
}

void testCpuRejectsInvalidBlezBgtzEncodings() {
    const std::uint32_t invalidBranches[] = {
        0x19080001U, // BLEZ with rt != 0
        0x1D080001U, // BGTZ with rt != 0
        0x59080001U, // BLEZL with rt != 0
        0x5D080001U  // BGTZL with rt != 0
    };
    for (const std::uint32_t instruction : invalidBranches) {
        N64Machine machine;
        require(machine.bus().write32(0U, instruction),
                "write invalid BLEZ/BGTZ encoding");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.runCpuInstructions(1U) == 0U,
                "invalid BLEZ/BGTZ encoding raises an exception");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 10U,
                "invalid BLEZ/BGTZ encoding raises Reserved Instruction");
        require(machine.cpu().lastExceptionInstruction() == instruction,
                "CPU records the invalid BLEZ/BGTZ instruction");
        require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                "invalid BLEZ/BGTZ encoding enters general exception vector");
    }
}

void testCpuRejectsInvalidSpecialShiftAndJumpEncodings() {
    const std::uint32_t invalidInstructions[] = {
        0x00221800U, // SLL with rs != 0
        0x00221842U, // SRL with rs != 0
        0x002218C3U, // SRA with rs != 0
        0x00221844U, // SLLV with shift != 0
        0x002218D4U, // DSLLV with shift != 0
        0x00200808U, // JR with rt != 0
        0x00201808U, // JR with rd != 0
        0x00210809U, // JALR with rt != 0
        0x00200849U, // JALR with shift != 0
        0x00200010U, // MFHI with rs != 0
        0x00210011U, // MTHI with rt != 0
        0x00220818U, // MULT with rd != 0
        0x00221860U  // ADD with shift != 0
    };
    for (const std::uint32_t instruction : invalidInstructions) {
        N64Machine machine;
        require(machine.bus().write32(0U, instruction),
                "write invalid SPECIAL shift/jump encoding");
        machine.cpu().reset(0xFFFFFFFF80000000ULL);
        require(machine.runCpuInstructions(1U) == 0U,
                "invalid SPECIAL shift/jump encoding raises an exception");
        require(machine.cpu().hasLastException() &&
                machine.cpu().lastExceptionCode() == 10U,
                "invalid SPECIAL shift/jump encoding raises Reserved Instruction");
        require(machine.cpu().lastExceptionInstruction() == instruction,
                "CPU records invalid SPECIAL shift/jump instruction");
        require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
                "invalid SPECIAL shift/jump enters general exception vector");
    }
}

void testCpuBranchLikelyDelaySlotSemantics() {
    auto runCase = [](std::uint32_t branch, std::uint64_t left, std::uint64_t right,
                      bool taken, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        require(bus.write32(0x000U, branch), "write branch-likely instruction");
        require(bus.write32(0x004U, 0x240A0001U),
                "write instruction in branch-likely delay slot");
        require(bus.write32(0x008U, 0x240B0001U),
                "write sequential instruction after branch-likely");
        require(bus.write32(0x00CU, 0x240C0001U),
                "write taken branch-likely target instruction");

        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80000000ULL);
        cpu.setRegister(8U, left);
        cpu.setRegister(9U, right);
        require(machine.stepCpu(), description);
        if (taken) {
            require(cpu.pc() == 0xFFFFFFFF80000004ULL,
                    "taken branch-likely schedules its delay slot");
            require(machine.stepCpu(), "execute taken branch-likely delay slot");
            require(cpu.reg(10U) == 1U && cpu.pc() == 0xFFFFFFFF8000000CU,
                    "taken branch-likely executes delay slot and reaches target");
            require(machine.stepCpu(), "execute taken branch-likely target");
            require(cpu.reg(12U) == 1U && cpu.reg(11U) == 0U,
                    "taken branch-likely skips sequential instruction");
        } else {
            require(cpu.pc() == 0xFFFFFFFF80000008ULL,
                    "untaken branch-likely annuls its delay slot");
            require(cpu.reg(10U) == 0U,
                    "annulled branch-likely delay-slot instruction has no side effect");
            require(machine.stepCpu(), "execute instruction after annulled delay slot");
            require(cpu.reg(11U) == 1U && cpu.reg(10U) == 0U,
                    "untaken branch-likely resumes after the annulled delay slot");
        }
    };

    runCase(0x51090002U, 7U, 7U, true,
            "execute taken BEQL branch-likely");
    runCase(0x55090002U, 7U, 7U, false,
            "execute untaken BNEL branch-likely");
    runCase(0x05020002U, 0U, 0U, false,
            "execute untaken BLTZL branch-likely");
    runCase(0x05030002U, 7U, 0U, true,
            "execute taken BGEZL branch-likely");
    runCase(0x59000002U, 0U, 0U, true,
            "execute taken BLEZL branch-likely");
    runCase(0x5D000002U, 1U, 0U, true,
            "execute taken BGTZL branch-likely");
    runCase(0x59000002U, 1U, 0U, false,
            "execute untaken BLEZL branch-likely");
    runCase(0x5D000002U, 0U, 0U, false,
            "execute untaken BGTZL branch-likely");

    auto runLinkLikelyCase = [](std::uint32_t branch, std::uint64_t value,
                                bool taken, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        require(bus.write32(0x000U, branch), "write REGIMM link-likely instruction");
        require(bus.write32(0x004U, 0x240A0001U),
                "write REGIMM link-likely delay-slot instruction");
        require(bus.write32(0x008U, 0x240B0001U),
                "write instruction after REGIMM link-likely");
        require(bus.write32(0x00CU, 0x240C0001U),
                "write REGIMM link-likely target instruction");
        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80000000ULL);
        cpu.setRegister(8U, value);
        require(machine.stepCpu(), description);
        require(cpu.reg(31U) == (taken ? 0xFFFFFFFF80000008ULL : 0U),
                "REGIMM link-likely writes the return address only when taken");
        if (taken) {
            require(cpu.pc() == 0xFFFFFFFF80000004ULL,
                    "taken REGIMM link-likely schedules its delay slot");
            require(machine.stepCpu(), "execute taken REGIMM link-likely delay slot");
            require(cpu.reg(10U) == 1U && cpu.pc() == 0xFFFFFFFF8000000CU,
                    "taken REGIMM link-likely executes delay slot and branches");
        } else {
            require(cpu.pc() == 0xFFFFFFFF80000008ULL && cpu.reg(10U) == 0U,
                    "untaken REGIMM link-likely annuls its delay slot");
            require(machine.stepCpu(), "execute instruction after annulled REGIMM delay slot");
            require(cpu.reg(11U) == 1U,
                    "untaken REGIMM link-likely continues after the annulled slot");
        }
    };
    runLinkLikelyCase(0x05120002U, 0xFFFFFFFFFFFFFFFFULL, true,
                      "execute taken BLTZALL branch-likely");
    runLinkLikelyCase(0x05130002U, 0U, true,
                      "execute taken BGEZALL branch-likely");
    runLinkLikelyCase(0x05120002U, 0U, false,
                      "execute untaken BLTZALL branch-likely");
    runLinkLikelyCase(0x05130002U, 0xFFFFFFFFFFFFFFFFULL, false,
                      "execute untaken BGEZALL branch-likely");

    auto runLinkCase = [](std::uint32_t branch, std::uint64_t value,
                          bool taken, const char* description) {
        N64Machine machine;
        Bus& bus = machine.bus();
        require(bus.write32(0x000U, branch), "write REGIMM link instruction");
        require(bus.write32(0x004U, 0x240A0001U),
                "write REGIMM link delay-slot instruction");
        require(bus.write32(0x008U, 0x240B0001U),
                "write instruction after REGIMM link");
        require(bus.write32(0x00CU, 0x240C0001U),
                "write REGIMM link target instruction");
        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80000000ULL);
        cpu.setRegister(8U, value);
        require(machine.stepCpu(), description);
        require(cpu.reg(31U) == (taken ? 0xFFFFFFFF80000008ULL : 0U),
                "REGIMM branch-and-link writes return address only when taken");
        if (taken) {
            require(cpu.pc() == 0xFFFFFFFF80000004ULL,
                    "taken REGIMM branch-and-link schedules delay slot");
            require(machine.stepCpu(), "execute taken REGIMM branch-and-link delay slot");
            require(cpu.reg(10U) == 1U && cpu.pc() == 0xFFFFFFFF8000000CU,
                    "taken REGIMM branch-and-link reaches target");
        } else {
            require(cpu.pc() == 0xFFFFFFFF80000004ULL,
                    "untaken ordinary REGIMM branch still schedules its delay slot");
            require(machine.stepCpu(), "execute untaken REGIMM branch delay slot");
            require(cpu.reg(10U) == 1U && cpu.pc() == 0xFFFFFFFF80000008ULL,
                    "untaken ordinary REGIMM branch retires its delay slot before continuing");
            require(machine.stepCpu(), "execute instruction after untaken REGIMM branch");
            require(cpu.reg(11U) == 1U,
                    "untaken REGIMM branch continues sequentially after its delay slot");
        }
    };
    runLinkCase(0x05100002U, 0xFFFFFFFFFFFFFFFFULL, true,
                "execute taken BLTZAL branch-and-link");
    runLinkCase(0x05110002U, 0U, true,
                "execute taken BGEZAL branch-and-link");
    runLinkCase(0x05100002U, 0U, false,
                "execute untaken BLTZAL branch-and-link");
    runLinkCase(0x05110002U, 0xFFFFFFFFFFFFFFFFULL, false,
                "execute untaken BGEZAL branch-and-link");
}

void testCpuEretClearsLoadLinkedReservation() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint32_t dataAddress = 0x240U;
    constexpr std::uint32_t initial = 0x12345678U;
    require(bus.write32(0x000U, 0xC1090000U), "write LL before ERET");
    require(bus.write32(0x004U, 0x42000018U), "write ERET after LL");
    require(bus.write32(0x020U, 0xE1090000U), "write SC at ERET target");
    require(bus.write32(dataAddress, initial), "initialize ERET LL/SC target");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    cpu.setRegister(8U, dataAddress);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kEpc,
                               0xFFFFFFFF80000020ULL),
            "set ERET return address after LL");
    require(machine.stepCpu(), "LL establishes reservation before ERET");
    require(machine.stepCpu(), "ERET returns and clears reservation");
    require(cpu.pc() == 0xFFFFFFFF80000020ULL,
            "ERET transfers to EPC after clearing reservation");
    require(machine.stepCpu(), "SC executes after ERET");
    std::uint32_t value = 0;
    require(bus.read32(dataAddress, value) && value == initial,
            "SC after ERET does not modify reserved memory");
    require(cpu.reg(9U) == 0U,
            "SC reports failure because ERET cleared the LLbit");
}

void testCpuEretRestoresExceptionReturnAddress() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint64_t initialPc = 0xFFFFFFFF80001000ULL;
    require(bus.write32(0x1000U, 0x7000003FU),
            "place reserved instruction at exception return address");
    require(bus.write32(0x0180U, 0x42000018U),
            "place ERET at general exception vector");

    machine.cpu().reset(initialPc);
    require(machine.stepCpu(), "CPU takes reserved-instruction exception");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "reserved instruction enters general exception vector");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) == initialPc,
            "exception handler receives original instruction address in EPC");
    require(machine.cpu().cp0().exceptionLevel(),
            "exception entry sets CP0 EXL");

    require(machine.stepCpu(), "exception handler executes ERET");
    require(machine.cpu().pc() == initialPc,
            "ERET restores execution to EPC");
    require(!machine.cpu().cp0().exceptionLevel(),
            "ERET clears CP0 EXL");
}


void testCpuEretReturnsToBranchAfterDelaySlotException() {
    N64Machine machine;
    Bus& bus = machine.bus();
    constexpr std::uint64_t branchPc = 0xFFFFFFFF80001000ULL;
    constexpr std::uint64_t causeBd = 1ULL << 31U;

    require(bus.write32(0x1000U, 0x10000001U),
            "write BEQ with a delay slot at the test address");
    require(bus.write32(0x1004U, 0x42000018U),
            "write ERET into the branch delay slot");
    require(bus.write32(0x0180U, 0x42000018U),
            "write ERET into the general exception handler");

    machine.cpu().reset(branchPc);
    require(machine.stepCpu(), "CPU executes branch before delay-slot exception");
    require(machine.cpu().pc() == branchPc + 4U,
            "branch schedules its delay-slot instruction");
    require(machine.stepCpu(), "ERET in delay slot raises Reserved Instruction");
    require(machine.cpu().pc() == 0xFFFFFFFF80000180ULL,
            "delay-slot exception enters general exception vector");
    require(machine.cpu().cp0().read(m64plus::n64::Cp0::kEpc) == branchPc,
            "delay-slot exception records branch address in EPC");
    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & causeBd) != 0U,
            "delay-slot exception sets Cause.BD");

    require(machine.stepCpu(), "exception handler ERET executes");
    require(machine.cpu().pc() == branchPc,
            "ERET resumes at branch instruction recorded in EPC");
    require(!machine.cpu().cp0().exceptionLevel(),
            "ERET clears EXL after a delay-slot exception");
}


void testMiExternalInterruptReachesMainCpu() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "enable MI SP interrupt mask");
    bus.setMiInterrupt(0U, true);
    require(bus.miInterruptPending(), "asserted SP source becomes pending when masked");

    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t statusIeAndIp2Mask = (1ULL << 0U) | (1ULL << 10U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, statusIeAndIp2Mask),
            "enable CPU interrupts and external IP2 mask");

    require(machine.stepCpu(), "CPU accepts pending MI external interrupt");
    require(cpu.lastExceptionCode() ==
                static_cast<std::uint8_t>(m64plus::n64::ExceptionCode::Interrupt),
            "MI interrupt enters the CPU Interrupt exception");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 10U)) != 0U,
            "MI interrupt is reflected in CP0 Cause.IP2");
    require(cpu.cp0().exceptionLevel(), "MI interrupt sets CP0 EXL");
}


void testMiExternalInterruptDeassertionClearsCpuPendingBit() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "enable MI SP interrupt mask for deassertion test");
    bus.setMiInterrupt(0U, true);
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t statusIeAndIp2Mask = (1ULL << 0U) | (1ULL << 10U);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, statusIeAndIp2Mask),
            "enable CPU external interrupt input");

    bus.setMiInterrupt(0U, false);
    require(!bus.miInterruptPending(), "clearing MI SP source removes pending MI interrupt");
    require(machine.stepCpu(), "CPU executes normally after MI source is deasserted");
    require(!cpu.hasLastException(), "deasserted MI source does not cause an interrupt exception");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 10U)) == 0U,
            "deasserted MI source clears CP0 Cause.IP2 before CPU execution");
}


void testMiMaskCommandsDriveCpuExternalPendingBit() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    // Keep CPU interrupts globally disabled so each step can observe IP2
    // without taking an exception.
    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 10U),
            "enable the CPU IP2 mask while global interrupts remain disabled");
    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "enable MI SP interrupt source");
    bus.setMiInterrupt(0U, true);
    require(machine.stepCpu(), "CPU samples asserted MI SP source");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 10U)) != 0U,
            "asserted masked MI source raises CPU Cause.IP2");

    require(bus.write32(Bus::kMiInterruptMask, 1U),
            "clear MI SP interrupt mask with clear command");
    require(!bus.miInterruptPending(),
            "clearing MI mask suppresses still-asserted SP source");
    require(machine.stepCpu(), "CPU samples cleared MI interrupt mask");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 10U)) == 0U,
            "cleared MI mask deasserts CPU Cause.IP2");

    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "set MI SP interrupt mask again");
    require(bus.miInterruptPending(),
            "re-enabling MI mask exposes the still-asserted SP source");
    require(machine.stepCpu(), "CPU samples re-enabled MI interrupt mask");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 10U)) != 0U,
            "re-enabled MI mask reasserts CPU Cause.IP2");
    require(!cpu.hasLastException(),
            "masked IP2 observation does not raise an exception while CPU IE is disabled");
}


void testMiInterruptSourcesRemainAggregatedWhenOneMaskIsCleared() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    cpu.reset(0xFFFFFFFF80000000ULL);
    require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus, 1ULL << 10U),
            "enable CPU IP2 mask without global interrupt enable");
    require(bus.write32(Bus::kMiInterruptMask, (1U << 1U) | (1U << 9U)),
            "enable MI SP and PI interrupt masks");
    bus.setMiInterrupt(0U, true);
    bus.setMiInterrupt(4U, true);
    require(bus.miInterruptPending(), "SP and PI sources are both pending");

    require(machine.stepCpu(), "CPU samples simultaneous SP and PI interrupts");
    constexpr std::uint64_t ip2 = 1ULL << 10U;
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & ip2) != 0U,
            "simultaneous MI sources assert CPU Cause.IP2");

    require(bus.write32(Bus::kMiInterruptMask, 1U),
            "clear only the MI SP interrupt mask");
    require(bus.miInterruptPending(),
            "pending PI source keeps aggregate MI interrupt asserted");
    require(machine.stepCpu(), "CPU samples remaining PI interrupt source");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & ip2) != 0U,
            "clearing SP mask does not clear IP2 while PI remains enabled and pending");

    require(bus.write32(Bus::kMiInterruptMask, 1U << 8U),
            "clear the remaining MI PI interrupt mask");
    require(!bus.miInterruptPending(),
            "aggregate MI interrupt clears after all pending sources are masked");
    require(machine.stepCpu(), "CPU samples that no enabled MI sources remain");
    require((cpu.cp0().read(m64plus::n64::Cp0::kCause) & ip2) == 0U,
            "CPU Cause.IP2 clears after all enabled MI sources are masked");
    require(!cpu.hasLastException(),
            "aggregated pending-bit test does not take an interrupt exception");
}



void testMachineResetPreservesInsertedCartridgeAndClearsRdram() {
    N64Machine machine;
    std::vector<std::uint8_t> rom(64U, 0U);
    rom[0] = 0x80U;
    rom[1] = 0x37U;
    rom[2] = 0x12U;
    rom[3] = 0x40U;
    rom[4] = 0x12U;
    rom[5] = 0x34U;
    rom[6] = 0x56U;
    rom[7] = 0x78U;

    require(machine.bus().loadCartridge(rom.data(), rom.size()),
            "load cartridge before machine reset");
    require(machine.bus().rdram().write32(0x200U, 0xAABBCCDDU),
            "write RDRAM before machine reset");

    machine.reset();

    std::uint32_t value = 0U;
    require(machine.bus().read32(Bus::kCartridgeBase, value) &&
                value == 0x80371240U,
            "machine reset preserves the inserted cartridge header");
    require(machine.bus().read32(Bus::kCartridgeBase + 4U, value) &&
                value == 0x12345678U,
            "machine reset preserves cartridge contents");
    require(machine.bus().rdram().read32(0x200U, value) && value == 0U,
            "machine reset clears RDRAM contents");
    require(machine.cpu().pc() == 0U,
            "machine reset restores default CPU reset address");
}


void testMachineResetClearsCpuAndMiInterruptState() {
    N64Machine machine;
    constexpr std::uint32_t kMiSpSource = 1U << 0U;
    constexpr std::uint32_t kMiSpMaskSet = 1U << 1U;
    constexpr std::uint64_t kCauseIp2 = 1ULL << 10U;

    require(machine.bus().write32(Bus::kMiInterruptMask, kMiSpMaskSet),
            "enable MI SP interrupt before machine reset");
    machine.bus().setMiInterrupt(0U, true);
    require(machine.cpu().setCp0Register(m64plus::n64::Cp0::kStatus,
                                         1ULL | kCauseIp2),
            "enable CPU global and external interrupt masks");
    require(machine.stepCpu(),
            "CPU accepts pending MI interrupt before reset");
    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & kCauseIp2) != 0U,
            "CPU Cause records external interrupt before reset");
    require(machine.cpu().cp0().exceptionLevel(),
            "CPU enters exception level for MI interrupt");

    machine.reset();

    require((machine.cpu().cp0().read(m64plus::n64::Cp0::kCause) & kCauseIp2) == 0U,
            "machine reset clears CPU external interrupt pending bit");
    require(!machine.cpu().cp0().exceptionLevel(),
            "machine reset clears CPU exception level");
    std::uint32_t value = 0U;
    require(machine.bus().read32(Bus::kMiInterrupt, value) && value == 0U,
            "machine reset clears MI source register");
    require(machine.bus().read32(Bus::kMiInterruptMask, value) && value == 0U,
            "machine reset clears MI interrupt mask");
    require((kMiSpSource & value) == 0U,
            "machine reset leaves SP interrupt mask disabled");
    require(machine.cpu().pc() == 0U,
            "machine reset restores the default CPU reset PC");
}


void testMachineResetClearsRspAndSpExecutionState() {
    N64Machine machine;
    Bus& bus = machine.bus();

    const std::uint32_t rspProgram[] = {
        0x24011234U, // ADDIU r1,zero,0x1234
        0x0000000DU  // BREAK
    };
    for (std::uint32_t i = 0; i < 2U; ++i) {
        require(bus.write32(Bus::kSpImemBase + 0x20U + i * 4U, rspProgram[i]),
                "load RSP reset-test program into IMEM");
    }
    require(bus.write32(Bus::kSpPc, 0x20U), "set RSP reset-test PC");
    require(bus.write32(Bus::kSpStatus, 1U), "release SP HALT for reset test");
    require(machine.runRsp(4U) == 2U, "execute RSP task before machine reset");
    require(machine.rsp().reg(1U) == 0x1234U,
            "RSP has nonzero scalar state before machine reset");
    require(bus.spBroke() && bus.spHalted(),
            "RSP BREAK leaves SP halted and broke before machine reset");

    machine.reset();

    require(machine.rsp().pc() == 0U && machine.rsp().instructionsExecuted() == 0U,
            "machine reset clears RSP PC and instruction counter");
    require(machine.rsp().reg(1U) == 0U,
            "machine reset clears RSP scalar registers");
    require(!machine.rsp().halted() && !machine.rsp().faulted(),
            "machine reset clears RSP internal halt and fault state");
    require(bus.spProgramCounter() == 0U && bus.spHalted() && !bus.spBroke(),
            "machine reset restores SP PC and halted status");
    std::uint32_t value = 0U;
    require(bus.read32(Bus::kSpDmemBase, value) && value == 0U,
            "machine reset clears SP DMEM");
    require(bus.read32(Bus::kSpImemBase + 0x20U, value) && value == 0U,
            "machine reset clears SP IMEM");
}


void testMachineResetClearsPiAndSpDmaRegisters() {
    N64Machine machine;
    Bus& bus = machine.bus();

    std::vector<std::uint8_t> rom(72U, 0U);
    rom[0] = 0x80U;
    rom[1] = 0x37U;
    rom[2] = 0x12U;
    rom[3] = 0x40U;
    rom[0x40U] = 0x11U;
    rom[0x41U] = 0x22U;
    rom[0x42U] = 0x33U;
    rom[0x43U] = 0x44U;
    require(bus.loadCartridge(rom.data(), rom.size()),
            "load cartridge for PI DMA reset test");

    require(bus.write32(Bus::kPiDramAddr, 0x300U),
            "set PI DMA destination before machine reset");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "set PI DMA source before machine reset");
    require(bus.write32(Bus::kPiWriteLength, 3U),
            "complete PI DMA before machine reset");

    require(bus.write8(Bus::kSpDmemBase + 0x80U, 0x5AU),
            "seed SP DMEM for SP DMA reset test");
    require(bus.write32(Bus::kSpMemAddr, 0x80U),
            "set SP DMA source before machine reset");
    require(bus.write32(Bus::kSpDramAddr, 0x400U),
            "set SP DMA destination before machine reset");
    require(bus.write32(Bus::kSpWriteLength, 0U),
            "complete SP DMA before machine reset");

    std::uint32_t value = 0U;
    require(bus.read32(Bus::kPiStatus, value) &&
                (value & Bus::kPiStatusInterrupt) != 0U,
            "PI DMA completion interrupt is set before reset");
    require(bus.read32(0x300U, value) && value == 0x11223344U,
            "PI DMA wrote cartridge data before reset");
    require(bus.read32(0x400U, value) && value == 0x5A000000U,
            "SP DMA wrote DMEM data before reset");

    machine.reset();

    require(bus.read32(Bus::kPiStatus, value) && value == 0U,
            "machine reset clears PI status and completion interrupt");
    require(bus.read32(Bus::kPiDramAddr, value) && value == 0U,
            "machine reset clears PI DRAM address register");
    require(bus.read32(Bus::kPiCartAddr, value) && value == Bus::kCartridgeBase,
            "machine reset restores PI cartridge address register");
    require(bus.read32(Bus::kSpMemAddr, value) && value == 0U,
            "machine reset clears SP memory address register");
    require(bus.read32(Bus::kSpDramAddr, value) && value == 0U,
            "machine reset clears SP DRAM address register");
    require(bus.read32(Bus::kSpDmaBusy, value) && value == 0U,
            "machine reset clears SP DMA busy register");
    require(bus.read32(0x300U, value) && value == 0U,
            "machine reset clears RDRAM data written by PI DMA");
    require(bus.read32(Bus::kSpDmemBase + 0x80U, value) && value == 0U,
            "machine reset clears SP DMEM data written before reset");
    require(bus.read32(Bus::kCartridgeBase + 0x40U, value) && value == 0x11223344U,
            "machine reset preserves cartridge contents after DMA reset");
}


void testMachineOwnsAndResetsEventScheduler() {
    N64Machine machine;
    bool fired = false;
    require(machine.eventScheduler().scheduleAt(7U, [&fired] { fired = true; }) != 0U,
            "machine exposes its deterministic event scheduler");
    require(machine.eventScheduler().hasPendingEvents(),
            "machine scheduler tracks a pending device event");
    machine.reset();
    require(machine.eventScheduler().now() == 0U &&
            !machine.eventScheduler().hasPendingEvents(),
            "machine reset clears scheduler time and queued events");
    require(machine.eventScheduler().scheduleAt(0U, [&fired] { fired = true; }) != 0U,
            "machine scheduler accepts a fresh event after reset");
    require(machine.eventScheduler().advanceTo(0U) && fired,
            "machine scheduler executes fresh events after reset");
}

void testEventSchedulerOrdersCancelsAndAdvancesDeterministically() {
    m64plus::n64::EventScheduler scheduler;
    std::vector<int> order;
    const auto later = scheduler.scheduleAt(12U, [&order] { order.push_back(3); });
    require(later != 0U, "schedule event at later deadline");
    require(!scheduler.cancel(999U), "cannot cancel an unknown event identifier");
    require(scheduler.scheduleAt(5U, [&order] { order.push_back(1); }) != 0U,
            "schedule first event at shared deadline");
    require(scheduler.scheduleAt(5U, [&order] { order.push_back(2); }) != 0U,
            "schedule second event at shared deadline");
    require(scheduler.cancel(later), "cancel pending event");
    require(!scheduler.cancel(later), "cancellation is accepted only once");
    m64plus::n64::EventScheduler cancelledOnly;
    const auto cancelledId = cancelledOnly.scheduleAt(99U, [] {});
    require(cancelledOnly.cancel(cancelledId),
            "cancel the only scheduled event");
    require(!cancelledOnly.hasPendingEvents(),
            "cancelled events are excluded from pending event state");
    require(scheduler.advanceTo(5U), "advance scheduler to first deadline");
    require(order.size() == 2U && order[0] == 1 && order[1] == 2,
            "same-deadline events execute once in insertion order");
    require(scheduler.now() == 5U, "scheduler clock reaches requested target");
    require(!scheduler.advanceTo(4U), "scheduler rejects backwards time");
    require(scheduler.now() == 5U, "backwards advance leaves current time unchanged");
    require(scheduler.advanceTo(12U), "advance across cancelled deadline");
    require(order.size() == 2U && !scheduler.hasPendingEvents(),
            "cancelled event is not executed and queue becomes empty");
    require(!scheduler.cancel(later), "cannot cancel an event after its deadline");

    require(scheduler.scheduleAt(13U, [&scheduler, &order] {
        order.push_back(4);
        scheduler.scheduleAt(13U, [&order] { order.push_back(5); });
    }) != 0U, "schedule callback that creates a same-time event");
    require(scheduler.advanceTo(13U), "drain events scheduled by callbacks");
    require(order.size() == 4U && order[2] == 4 && order[3] == 5,
            "new due events are drained deterministically in the same advance");

    scheduler.reset();
    require(scheduler.now() == 0U && !scheduler.hasPendingEvents(),
            "reset clears scheduler time and pending events");
    require(scheduler.scheduleAt(0U, [&order] { order.push_back(6); }) == 1U,
            "reset restarts event identifiers");
    require(scheduler.advanceTo(0U) && order.back() == 6,
            "zero-deadline event executes after reset");
}

} // namespace


void testCpuTlbStoreMissHandlerMapsPageAndRetriesDelaySlotStore() {
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    // A minimal TLB refill handler at the normal refill vector (KSEG0: 0x80000000).
    const auto mtc0 = [](unsigned rt, unsigned rd) {
        return (0x10U << 26U) | (0x04U << 21U) | (rt << 16U) | (rd << 11U);
    };
    const std::uint32_t handler[] = {
        mtc0(12U, m64plus::n64::Cp0::kEntryHi),  // MTC0 t4, EntryHi
        mtc0(13U, m64plus::n64::Cp0::kEntryLo0), // MTC0 t5, EntryLo0
        mtc0(14U, m64plus::n64::Cp0::kEntryLo1), // MTC0 t6, EntryLo1
        mtc0(15U, m64plus::n64::Cp0::kIndex),    // MTC0 t7, Index
        0x42000002U,                             // TLBWI
        0x42000018U                              // ERET
    };
    for (std::size_t i = 0; i < sizeof(handler) / sizeof(handler[0]); ++i)
        require(bus.write32(static_cast<std::uint32_t>(i * 4U), handler[i]),
                "write synthetic TLB refill handler");

    // The branch delay-slot SB targets an unmapped odd page in kuseg.
    const std::uint32_t program[] = {
        0x3C097020U, // LUI t1, 0x7020
        0x3529159FU, // ORI t1, t1, 0x159f
        0x2408007FU, // ADDIU t0, zero, 0x7f
        0x08000405U, // J 0x80001014
        0xA1280000U, // SB t0, 0(t1) -- TLB store miss in delay slot
        0x240A0001U  // ADDIU t2, zero, 1
    };
    for (std::size_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
        require(bus.write32(0x1000U + static_cast<std::uint32_t>(i * 4U), program[i]),
                "write TLB store retry program");

    cpu.reset(0xFFFFFFFF80001000ULL);
    cpu.setTlbEnabled(true);
    cpu.setRegister(12U, 0x70200000U); // EntryHi: virtual pair containing BadVAddr
    cpu.setRegister(13U, 0x07U);        // EntryLo0: PFN 0, valid, dirty, global
    cpu.setRegister(14U, 0x47U);        // EntryLo1: PFN 1, valid, dirty, global
    cpu.setRegister(15U, 0U);           // Index 0

    for (unsigned i = 0; i < 3U; ++i)
        require(machine.stepCpu(), "execute setup instruction before TLB store miss");
    require(machine.stepCpu(), "execute jump before delay-slot TLB store miss");
    require(machine.stepCpu(), "raise TLB store miss from branch delay slot");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 3U &&
                cpu.pc() == 0xFFFFFFFF80000000ULL &&
                cpu.cp0().read(m64plus::n64::Cp0::kEpc) == 0xFFFFFFFF8000100CU &&
                (cpu.cp0().read(m64plus::n64::Cp0::kCause) & (1ULL << 31U)) != 0U,
            "TLB store miss enters refill vector and preserves branch EPC/BD");

    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "execute TLB refill handler and ERET");

    require(cpu.pc() == 0xFFFFFFFF8000100CU,
            "ERET returns to the branch so the delay-slot store can be retried");
    require(machine.stepCpu(), "re-execute jump after TLB refill");
    require(machine.stepCpu(), "retry delay-slot store after TLB mapping is installed");

    std::uint8_t stored = 0;
    require(bus.read8(0x159FU, stored) && stored == 0x7FU,
            "refilled odd virtual page translates the retried SB to physical RDRAM");
    require(cpu.pc() == 0xFFFFFFFF80001014ULL && cpu.reg(10U) == 0U,
            "successful retry reaches the jump target without another exception");
}

void testCpuTlbFetchMissHandlerMapsPageAndRetriesInstruction() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();
    auto& cpu = machine.cpu();

    const auto mtc0 = [](unsigned rt, unsigned rd) {
        return (0x10U << 26U) | (0x04U << 21U) | (rt << 16U) | (rd << 11U);
    };
    const std::uint32_t handler[] = {
        mtc0(12U, Cp0::kEntryHi),   // MTC0 t4, EntryHi
        mtc0(13U, Cp0::kEntryLo0),  // MTC0 t5, EntryLo0
        mtc0(14U, Cp0::kEntryLo1),  // MTC0 t6, EntryLo1
        mtc0(15U, Cp0::kIndex),     // MTC0 t7, Index
        0x42000002U,                // TLBWI
        0x42000018U                 // ERET
    };
    for (std::size_t i = 0; i < sizeof(handler) / sizeof(handler[0]); ++i)
        require(bus.write32(static_cast<std::uint32_t>(i * 4U), handler[i]),
                "write synthetic instruction-fetch TLB refill handler");

    // Enter an unmapped KUSEG address through JR. The target instruction is
    // already present in physical RDRAM at 0x2000 and becomes visible after TLBWI.
    const std::uint32_t bootProgram[] = {
        0x3C087020U, // LUI t0, 0x7020
        0x01000008U, // JR t0
        0x00000000U  // delay-slot NOP
    };
    for (std::size_t i = 0; i < sizeof(bootProgram) / sizeof(bootProgram[0]); ++i)
        require(bus.write32(0x1000U + static_cast<std::uint32_t>(i * 4U),
                            bootProgram[i]),
                "write KUSEG fetch-miss setup program");

    require(bus.write32(0x2000U, 0x24091234U),
            "write instruction at physical page to be mapped");
    cpu.reset(0xFFFFFFFF80001000ULL);
    cpu.setTlbEnabled(true);
    cpu.setRegister(12U, 0x70200000U); // EntryHi: even KUSEG page
    cpu.setRegister(13U, 0x87U);        // PFN 2, valid, dirty, global
    cpu.setRegister(14U, 0xC7U);        // PFN 3, valid, dirty, global
    cpu.setRegister(15U, 0U);           // TLB index 0

    require(machine.stepCpu(), "execute LUI before entering unmapped KUSEG");
    require(machine.stepCpu(), "execute JR into unmapped KUSEG");
    require(machine.stepCpu(), "execute JR delay slot before fetch fault");
    require(machine.stepCpu(), "attempt instruction fetch at the unmapped KUSEG target");
    require(cpu.hasLastException() && cpu.lastExceptionCode() == 2U &&
                cpu.pc() == 0xFFFFFFFF80000000ULL &&
                cpu.cp0().read(Cp0::kBadVAddr) == 0x70200000U &&
                cpu.cp0().read(Cp0::kEpc) == 0x70200000U,
            "unmapped KUSEG instruction fetch enters TLB refill vector with correct EPC");

    for (unsigned i = 0; i < 6U; ++i)
        require(machine.stepCpu(), "run instruction-fetch refill handler and ERET");

    require(cpu.pc() == 0x70200000U &&
                cpu.cp0().read(Cp0::kStatus) % 4U == 0U,
            "ERET returns to the original fetch address and clears EXL");

    require(machine.stepCpu(), "retry instruction fetch after TLB mapping");
    require(cpu.reg(9U) == 0x1234U,
            "mapped instruction is fetched and executed after ERET retry");
}

void testAbsent64DdReadReturnsOpenBusValue() {
    m64plus::n64::Bus bus;
    std::uint32_t value = 0U;
    require(bus.region(m64plus::n64::Bus::kDdAbsentRead) ==
                m64plus::n64::BusRegion::DdAbsent,
            "64DD absent-device read window is identified");
    require(bus.read32(m64plus::n64::Bus::kDdAbsentRead, value) &&
                value == 0xFFFFFFFFU,
            "absent 64DD register read returns open-bus all-ones value");
    std::uint8_t byte = 0U;
    require(!bus.read8(m64plus::n64::Bus::kDdAbsentRead, byte),
            "absent 64DD register window does not accept byte reads");
}

void testViScanlineCounterAndInterruptAcknowledge() {
    Bus bus;
    // NTSC VI: 3094 VI clocks per line and 525 half-lines per field.
    require(bus.write32(Bus::kViHSync, 3093U), "configure NTSC VI horizontal total");
    require(bus.write32(Bus::kViVSync, 524U), "configure NTSC VI vertical total");
    require(bus.write32(Bus::kViIntr, 2U), "configure VI interrupt at half-line 2");
    require(bus.write32(Bus::kMiInterruptMask, 1U << 7U),
            "enable MI mask for VI interrupt source");
    std::uint32_t current = 99U;
    require(bus.read32(Bus::kViCurrent, current) && current == 0U,
            "VI_CURRENT starts at zero after reset");

    bus.advanceViCountTicks(2979U);
    require(bus.read32(Bus::kViCurrent, current) && current == 0U,
            "VI does not advance before one complete NTSC scanline");
    require(!bus.miInterruptPending(),
            "VI interrupt is not asserted before the programmed line");

    bus.advanceViCountTicks(1U);
    require(bus.read32(Bus::kViCurrent, current) && current == 2U,
            "VI_CURRENT advances by two half-line units per scanline");
    require(bus.miInterruptPending(),
            "VI asserts MI interrupt when VI_CURRENT reaches VI_INTR");

    require(bus.write32(Bus::kViCurrent, 0xFFFFFFFFU),
            "write to VI_CURRENT acknowledges the interrupt");
    require(bus.read32(Bus::kViCurrent, current) && current == 2U,
            "writing VI_CURRENT does not overwrite the read-only counter");
    require(!bus.miInterruptPending(),
            "VI_CURRENT write clears the VI interrupt source");

    bus.advanceViCountTicks(2980U);
    require(bus.read32(Bus::kViCurrent, current) && current == 4U,
            "VI continues advancing after interrupt acknowledgement");
}


void testCpuCop1MemoryTransfers() {
    const auto memoryInstruction = [](unsigned opcode, unsigned base,
                                      unsigned ft, unsigned offset) {
        return (opcode << 26U) | (base << 21U) | (ft << 16U) | (offset & 0xFFFFU);
    };
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };

    // LWC1 and SWC1 use the same translated, big-endian memory path as integer accesses.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for word COP1 memory transfers");
        cpu.setRegister(8U, 0x100U);
        cpu.setRegister(10U, 0x11223344U);
        require(bus.write32(0x100U, 0xAABBCCDDU), "seed LWC1 source word");
        require(bus.write32(0U, transfer(4U, 10U, 2U)), "write MTC1 source for SWC1");
        require(bus.write32(4U, memoryInstruction(0x31U, 8U, 3U, 0U)),
                "write LWC1 instruction");
        require(bus.write32(8U, transfer(0U, 11U, 3U)), "write MFC1 readback");
        require(bus.write32(12U, memoryInstruction(0x39U, 8U, 2U, 4U)),
                "write SWC1 instruction");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute MTC1, LWC1, MFC1 and SWC1");
        std::uint32_t stored = 0;
        require(cpu.reg(11U) == 0xFFFFFFFFAABBCCDDULL,
                "LWC1 loads the memory word into the selected FPR");
        require(bus.read32(0x104U, stored) && stored == 0x11223344U,
                "SWC1 stores the low FPR word in big-endian memory");
        require(!cpu.hasLastException(), "word COP1 memory transfers complete without exception");
    }

    // LDC1 and SDC1 use a full FPR in FR=1 mode.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1 |
                                   m64plus::n64::Cp0::kStatusFr),
                "enable CU1 and FR=1 for double COP1 memory transfers");
        cpu.setRegister(8U, 0x100U);
        constexpr std::uint64_t value = 0x0123456789ABCDEFULL;
        require(bus.write64(0x100U, value), "seed LDC1 source doubleword");
        require(bus.write32(0U, memoryInstruction(0x35U, 8U, 4U, 0U)),
                "write LDC1 instruction");
        require(bus.write32(4U, memoryInstruction(0x3DU, 8U, 4U, 8U)),
                "write SDC1 instruction");
        require(machine.runCpuInstructions(2U) == 2U, "execute LDC1 and SDC1");
        std::uint64_t stored = 0;
        require(bus.read64(0x108U, stored) && stored == value,
                "LDC1 and SDC1 preserve the 64-bit FPR value in FR=1 mode");
        require(!cpu.hasLastException(), "double COP1 transfers complete without exception");
    }


    // FR=0 LDC1/SDC1 transfer a doubleword through the even/odd FPR pair.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 and FR=0 for paired double COP1 transfers");
        cpu.setRegister(8U, 0x100U);
        constexpr std::uint64_t value = 0x89ABCDEF01234567ULL;
        require(bus.write64(0x100U, value), "seed FR=0 LDC1 source doubleword");
        require(bus.write32(0U, memoryInstruction(0x35U, 8U, 4U, 0U)),
                "write FR=0 LDC1 instruction");
        require(bus.write32(4U, memoryInstruction(0x3DU, 8U, 4U, 8U)),
                "write FR=0 SDC1 instruction");
        require(bus.write32(8U, transfer(0U, 10U, 4U)),
                "write MFC1 for even half of FR=0 pair");
        require(bus.write32(12U, transfer(0U, 11U, 5U)),
                "write MFC1 for odd half of FR=0 pair");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute FR=0 LDC1, SDC1 and paired MFC1 instructions");
        std::uint64_t stored = 0;
        require(bus.read64(0x108U, stored) && stored == value,
                "FR=0 LDC1 and SDC1 preserve the even/odd pair in big-endian order");
        require(cpu.reg(10U) == 0xFFFFFFFF89ABCDEFULL &&
                    cpu.reg(11U) == 0x0000000001234567ULL,
                "FR=0 LDC1 writes the high word to the even FPR and low word to odd FPR");
        require(!cpu.hasLastException(), "FR=0 paired COP1 transfers complete without exception");
    }


    // FR=0 doubleword transfers require an even register pair.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 with FR=0 for LDC1 pair validation");
        cpu.setRegister(8U, 0x100U);
        require(bus.write32(0U, memoryInstruction(0x35U, 8U, 3U, 0U)),
                "write odd-register LDC1 instruction in FR=0 mode");
        require(machine.stepCpu(), "execute invalid FR=0 LDC1");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
                "LDC1 to an odd FPR raises Reserved Instruction in FR=0 mode");
    }
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 with FR=0 for SDC1 pair validation");
        cpu.setRegister(8U, 0x100U);
        require(bus.write32(0U, memoryInstruction(0x3DU, 8U, 3U, 0U)),
                "write odd-register SDC1 instruction in FR=0 mode");
        require(machine.stepCpu(), "execute invalid FR=0 SDC1");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 10U,
                "SDC1 from an odd FPR raises Reserved Instruction in FR=0 mode");
    }

    // CU1 is checked before attempting the memory access.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        cpu.setRegister(8U, 0x100U);
        require(bus.write32(0U, memoryInstruction(0x31U, 8U, 2U, 0U)),
                "write LWC1 instruction with CU1 disabled");
        require(machine.stepCpu(), "execute LWC1 with CU1 disabled");
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
                "LWC1 with CU1 disabled raises Coprocessor Unusable");
        const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
        require(((cause >> 28U) & 3ULL) == 1ULL,
                "LWC1 unusable exception records coprocessor number 1");
    }
}


void testCpuCop1MemoryTransfersRespectTlbAndAlignmentFaults() {
    const auto memoryInstruction = [](unsigned opcode, unsigned base,
                                      unsigned ft, unsigned offset) {
        return (opcode << 26U) | (base << 21U) | (ft << 16U) | (offset & 0xFFFFU);
    };
    const auto prepare = [&](N64Machine& machine, std::uint32_t instruction,
                             std::uint64_t dataAddress) {
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0xFFFFFFFF80000000ULL); // Fetch test code through unmapped KSEG0.
        cpu.setTlbEnabled(true);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for COP1 memory fault tests");
        cpu.setRegister(8U, dataAddress);
        require(bus.write32(0U, instruction), "write COP1 fault-test instruction in KSEG0");
    };

    // Aligned COP1 loads/stores must report the architectural TLB fault.
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x31U, 8U, 2U, 0U), 0x00400000U);
        require(machine.stepCpu(), "execute LWC1 through an unmapped TLB page");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 2U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400000U,
                "LWC1 reports a TLB load miss at the effective virtual address");
    }
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x39U, 8U, 2U, 0U), 0x00400000U);
        require(machine.stepCpu(), "execute SWC1 through an unmapped TLB page");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 3U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400000U,
                "SWC1 reports a TLB store miss at the effective virtual address");
    }

    // Address errors must win over TLB misses for all COP1 memory widths.
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x31U, 8U, 2U, 0U), 0x00400002U);
        require(machine.stepCpu(), "execute misaligned LWC1 with TLB enabled");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 4U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400002U,
                "misaligned LWC1 raises Address Load before a TLB miss");
    }
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x39U, 8U, 2U, 0U), 0x00400002U);
        require(machine.stepCpu(), "execute misaligned SWC1 with TLB enabled");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 5U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400002U,
                "misaligned SWC1 raises Address Store before a TLB miss");
    }
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x35U, 8U, 2U, 0U), 0x00400004U);
        require(machine.stepCpu(), "execute misaligned LDC1 with TLB enabled");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 4U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400004U,
                "misaligned LDC1 raises Address Load before a TLB miss");
    }
    {
        N64Machine machine;
        prepare(machine, memoryInstruction(0x3DU, 8U, 2U, 0U), 0x00400004U);
        require(machine.stepCpu(), "execute misaligned SDC1 with TLB enabled");
        require(machine.cpu().hasLastException() &&
                    machine.cpu().lastExceptionCode() == 5U &&
                    machine.cpu().lastExceptionBadVAddr() == 0x00400004U,
                "misaligned SDC1 raises Address Store before a TLB miss");
    }
}


void testCpuCop1AllMemoryTransfersRequireCu1() {
    const auto memoryInstruction = [](unsigned opcode, unsigned base,
                                      unsigned ft, unsigned offset) {
        return (opcode << 26U) | (base << 21U) | (ft << 16U) | (offset & 0xFFFFU);
    };
    const unsigned opcodes[] = {0x31U, 0x35U, 0x39U, 0x3DU};
    for (const unsigned opcode : opcodes) {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        cpu.setRegister(8U, 0x100U);
        require(bus.write32(0U, memoryInstruction(opcode, 8U, 2U, 0U)),
                "write COP1 memory instruction with CU1 disabled");
        require(machine.stepCpu(), "execute COP1 memory instruction with CU1 disabled");
        const std::uint64_t cause = cpu.cp0().read(m64plus::n64::Cp0::kCause);
        require(cpu.hasLastException() && cpu.lastExceptionCode() == 11U,
                "every COP1 memory instruction raises Coprocessor Unusable when CU1 is clear");
        require(((cause >> 28U) & 3ULL) == 1ULL,
                "every COP1 memory instruction records coprocessor number 1");
    }
}


void testCpuCop1BranchConditionAndLikelyDelaySlot() {
    const auto transfer = [](unsigned move, unsigned rt, unsigned fs) {
        return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
    };
    const auto branch = [](unsigned rt, unsigned offset) {
        return (0x11U << 26U) | (8U << 21U) | (rt << 16U) | (offset & 0xFFFFU);
    };

    // BC1T takes the branch when FCC0 is set and executes its delay slot.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for BC1T test");
        cpu.setRegister(8U, 1U << 23U);
        require(bus.write32(0U, transfer(6U, 8U, 31U)), "write CTC1 to set FCC0");
        require(bus.write32(4U, branch(1U, 2U)), "write BC1T instruction");
        require(bus.write32(8U, 0x24090001U), "write BC1T delay-slot instruction");
        require(bus.write32(12U, 0x240A0002U), "write BC1T sequential instruction");
        require(bus.write32(16U, 0x240B0003U), "write BC1T target instruction");
        require(machine.runCpuInstructions(4U) == 4U,
                "execute CTC1, BC1T, its delay slot and branch target");
        require(cpu.reg(9U) == 1U && cpu.reg(10U) == 0U && cpu.reg(11U) == 3U,
                "BC1T uses FCC0, executes its delay slot and reaches the target");
        require(!cpu.hasLastException(), "valid BC1T sequence completes without exception");
    }

    // BC1TL not taken annuls the delay slot.
    {
        N64Machine machine;
        Bus& bus = machine.bus();
        auto& cpu = machine.cpu();
        cpu.reset(0U);
        cpu.setTlbEnabled(false);
        require(cpu.setCp0Register(m64plus::n64::Cp0::kStatus,
                                   m64plus::n64::Cp0::kStatusCu1),
                "enable CU1 for BC1TL test");
        cpu.setRegister(8U, 0U);
        cpu.setRegister(9U, 0x55AAU);
        require(bus.write32(0U, transfer(6U, 8U, 31U)), "write CTC1 to clear FCC0");
        require(bus.write32(4U, branch(3U, 2U)), "write BC1TL instruction");
        require(bus.write32(8U, 0x24090001U), "write BC1TL delay-slot instruction");
        require(bus.write32(12U, 0x240A0002U), "write BC1TL continuation instruction");
        require(machine.runCpuInstructions(3U) == 3U,
                "execute CTC1, untaken BC1TL and continuation");
        require(cpu.reg(9U) == 0x55AAU && cpu.reg(10U) == 2U,
                "untaken BC1TL annuls its delay slot and resumes after it");
        require(!cpu.hasLastException(), "valid BC1TL sequence completes without exception");
    }
}


void testTlb64BitRegionBitsRemainDistinctAcrossMappedSegments() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0;
    constexpr std::uint8_t asid = 0x2AU;
    constexpr std::uint64_t xuseg = 0x0000001234560000ULL;
    constexpr std::uint64_t xsseg = 0x4000001234560000ULL;
    constexpr std::uint64_t xkseg = 0xC000001234560000ULL;

    require(tlb.writeEntry(0U, xuseg, asid, 0x100U, 0x101U,
                           true, true, true, true, false, 0U, true),
            "install 64-bit xuseg translation");
    require(tlb.writeEntry(1U, xsseg, asid, 0x200U, 0x201U,
                           true, true, true, true, false, 0U, true),
            "install 64-bit xsseg translation with the same VPN2");
    require(tlb.writeEntry(2U, xkseg, asid, 0x300U, 0x301U,
                           true, true, true, true, false, 0U, true),
            "install 64-bit xkseg translation with the same VPN2");

    require(tlb.probe(xuseg + 0x123U, asid, true) == 0 &&
                tlb.translate(xuseg + 0x123U, asid, false, physical, true) ==
                    TlbResult::Success && physical == 0x00100123U,
            "region 00 selects only its own 64-bit TLB translation");
    require(tlb.probe(xsseg + 0x123U, asid, true) == 1 &&
                tlb.translate(xsseg + 0x123U, asid, false, physical, true) ==
                    TlbResult::Success && physical == 0x00200123U,
            "region 01 remains distinct when VPN2 bits are identical");
    require(tlb.probe(xkseg + 0x123U, asid, true) == 2 &&
                tlb.translate(xkseg + 0x123U, asid, false, physical, true) ==
                    TlbResult::Success && physical == 0x00300123U,
            "region 11 remains distinct when VPN2 bits are identical");
    require(tlb.probe(0x8000001234560123ULL, asid, true) == -1 &&
                tlb.translate(0x8000001234560123ULL, asid, false, physical, true) ==
                    TlbResult::Miss,
            "xkphys region is never matched as a TLB-mapped segment");
}

void testTlb64BitVpn2RetainsBitsAbovePairedPageOffset() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0;
    constexpr std::uint64_t mappedPair = 0x0000001234560000ULL;

    require(tlb.writeEntry(0U, mappedPair, 0x2AU, 0x100U, 0x101U,
                           true, true, true, true, false, 0U, true),
            "install 64-bit 4 KiB TLB pair");

    require(tlb.probe(mappedPair + 0x1FFFU, 0x2AU, true) == 0,
            "64-bit TLB matches high VPN2 bits through the final byte of the same 8 KiB pair");
    require(tlb.translate(mappedPair + 0x1FFFU, 0x2AU, false, physical,
                          true) == TlbResult::Success &&
                physical == 0x00101FFFU,
            "64-bit TLB translates the odd 4 KiB page and preserves its offset");

    require(tlb.probe(mappedPair + 0x2000U, 0x2AU, true) == -1,
            "64-bit TLB distinguishes the adjacent pair while retaining high VPN2 bits");
    require(tlb.translate(mappedPair + 0x2000U, 0x2AU, false, physical,
                          true) == TlbResult::Miss,
            "64-bit TLB does not alias adjacent VPN2 values");
}


void testTlb64BitXkphysAndMappedAddressValidation() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0xDEADBEEFU;

    // xkphys (region 10) is direct-mapped; CCA bits [61:59] are allowed,
    // while reserved address bits [58:32] must remain zero.
    constexpr std::uint64_t xkphysUncached = 0x8000000000001234ULL;
    constexpr std::uint64_t xkphysCached = 0x9800000000005678ULL;
    constexpr std::uint64_t xkphysReserved = 0x8000000100009ABCULL;
    require(tlb.translate(xkphysUncached, 0U, false, physical, true) ==
                TlbResult::Success && physical == 0x00001234U,
            "xkphys translates its low 32-bit physical address directly");
    require(tlb.translate(xkphysCached, 0U, false, physical, true) ==
                TlbResult::Success && physical == 0x00005678U,
            "xkphys accepts cache-attribute bits without treating them as physical address");
    physical = 0xDEADBEEFU;
    require(tlb.translate(xkphysReserved, 0U, false, physical, true) ==
                TlbResult::Miss && physical == 0xDEADBEEFU,
            "xkphys rejects nonzero reserved address bits without modifying output");

    constexpr std::uint64_t xkphysBadAttributeRegion = 0xA000000000001234ULL;
    require(tlb.probe(xkphysBadAttributeRegion, 0U, true) == -1,
            "xkphys region is excluded from TLB probe lookup");

    // Region 01 has a zero-filled upper segment field. A noncanonical
    // upper field must not alias an otherwise matching VPN2.
    constexpr std::uint64_t xsseg = 0x4000001234560000ULL;
    require(tlb.writeEntry(0U, xsseg, 0x2AU, 0x100U, 0x101U,
                           true, true, true, true, false, 0U, true),
            "install canonical 64-bit xsseg entry");
    require(tlb.probe(xsseg + 0x100U, 0x2AU, true) == 0,
            "canonical xsseg address matches its TLB entry");
    constexpr std::uint64_t noncanonicalXsseg = 0x4000011234560100ULL;
    require(tlb.probe(noncanonicalXsseg, 0x2AU, true) == -1 &&
                tlb.translate(noncanonicalXsseg, 0x2AU, false, physical, true) ==
                    TlbResult::Miss,
            "noncanonical xsseg upper bits are rejected instead of aliasing VPN2");
}


void testTlbEntriesRemainModeIndependentAcrossAddressWidths() {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;

    Tlb tlb;
    std::uint32_t physical = 0U;
    constexpr std::uint8_t asid = 0x35U;

    // A 32-bit-mode TLBWI for xuseg must remain visible to 64-bit mode.
    constexpr std::uint64_t lowVirtualPair = 0x0000000000400000ULL;
    require(tlb.writeEntry(0U, lowVirtualPair, asid, 0x120U, 0x121U,
                           true, true, true, true, false, 0U, false),
            "install xuseg mapping while 32-bit address mode is active");
    require(tlb.probe(lowVirtualPair + 0x100U, asid, true) == 0 &&
                tlb.translate(lowVirtualPair + 0x100U, asid, false,
                              physical, true) == TlbResult::Success &&
                physical == 0x00120100U,
            "32-bit-installed xuseg entry remains valid after enabling 64-bit mode");

    // A sign-extended compatibility address carries Region 11 and must keep
    // that tag when installed in 32-bit mode, then match in 64-bit mode.
    constexpr std::uint64_t signExtendedPair = 0xFFFFFFFFE0000000ULL;
    require(tlb.writeEntry(1U, signExtendedPair, asid, 0x220U, 0x221U,
                           true, true, true, true, false, 0U, false),
            "install sign-extended compatibility mapping in 32-bit mode");
    require(tlb.probe(signExtendedPair + 0x123U, asid, true) == 1 &&
                tlb.translate(signExtendedPair + 0x123U, asid, false,
                              physical, true) == TlbResult::Success &&
                physical == 0x00220123U,
            "32-bit-installed region-11 entry preserves its full tag in 64-bit mode");

    // Conversely, a 64-bit xuseg entry is also usable by canonical 32-bit code.
    constexpr std::uint64_t secondLowPair = 0x0000000000600000ULL;
    require(tlb.writeEntry(2U, secondLowPair, asid, 0x320U, 0x321U,
                           true, true, true, true, false, 0U, true),
            "install xuseg mapping while 64-bit address mode is active");
    require(tlb.probe(secondLowPair + 0x88U, asid, false) == 2 &&
                tlb.translate(secondLowPair + 0x88U, asid, false,
                              physical, false) == TlbResult::Success &&
                physical == 0x00320088U,
            "64-bit-installed xuseg entry remains valid in canonical 32-bit mode");

    // A 64-bit mapping with nonzero VA[39:32] must not alias a 32-bit
    // address that happens to have the same low 32 bits.
    constexpr std::uint64_t highXusegPair = 0x0000000100800000ULL;
    require(tlb.writeEntry(3U, highXusegPair, asid, 0x420U, 0x421U,
                           true, true, true, true, false, 0U, true),
            "install high 64-bit xuseg mapping");
    require(tlb.probe(0x00800000ULL, asid, false) == -1 &&
                tlb.translate(0x00800000ULL, asid, false, physical, false) ==
                    TlbResult::Miss,
            "32-bit translation does not alias a high 64-bit VPN2 through low 32 bits");
}


void testCpuCop0TlbRoundTripsIndependentGlobalBits() {
    using m64plus::n64::Cp0;
    N64Machine machine;
    Bus& bus = machine.bus();
    require(bus.write32(0U, 0x42000002U), "write TLBWI for independent Global bits");
    require(bus.write32(4U, 0x42000001U), "write TLBR for independent Global bits");
    require(bus.write32(8U, 0x42000008U), "write TLBP for independent Global bits");

    auto& cpu = machine.cpu();
    cpu.reset(0xFFFFFFFF80000000ULL);
    constexpr std::uint64_t entryHi = 0x0040002AU;
    constexpr std::uint64_t evenLo = (0x123ULL << 6U) | 0x7ULL;
    constexpr std::uint64_t oddLo = (0x124ULL << 6U) | 0x6ULL;
    require(cpu.setCp0Register(Cp0::kIndex, 9U), "select index for asymmetric Global test");
    require(cpu.setCp0Register(Cp0::kEntryHi, entryHi), "set EntryHi for asymmetric Global test");
    require(cpu.setCp0Register(Cp0::kEntryLo0, evenLo), "set even EntryLo with G=1");
    require(cpu.setCp0Register(Cp0::kEntryLo1, oddLo), "set odd EntryLo with G=0");
    require(machine.stepCpu(), "execute TLBWI with different G bits");

    m64plus::n64::TlbEntryData entry{};
    require(cpu.readTlbEntry(9U, entry), "read installed asymmetric Global entry");
    require(entry.evenGlobal && !entry.oddGlobal && !entry.global,
            "TLB stores both EntryLo G bits separately and is not globally matched");

    require(cpu.setCp0Register(Cp0::kEntryHi, 0U), "clear EntryHi before asymmetric TLBR");
    require(cpu.setCp0Register(Cp0::kEntryLo0, 0U), "clear EntryLo0 before asymmetric TLBR");
    require(cpu.setCp0Register(Cp0::kEntryLo1, 0U), "clear EntryLo1 before asymmetric TLBR");
    require(machine.stepCpu(), "execute TLBR for asymmetric Global entry");
    require(cpu.cp0().read(Cp0::kEntryHi) == entryHi &&
            cpu.cp0().read(Cp0::kEntryLo0) == evenLo &&
            cpu.cp0().read(Cp0::kEntryLo1) == oddLo,
            "TLBR restores each original G bit independently");

    require(cpu.setCp0Register(Cp0::kEntryHi, entryHi ^ 1ULL),
            "change ASID to ensure asymmetric G entry is not global");
    require(machine.stepCpu(), "probe asymmetric Global entry with different ASID");
    require((cpu.cp0().read(Cp0::kIndex) & 0x80000000ULL) != 0U,
            "TLBP requires ASID match unless both EntryLo G bits are set");
}

int main() {
    testCicDetectionUsesCanonicalBigEndianIpl3Words();
    testCicDetectionRejectsIncompleteIpl3();
    testViScanlineCounterAndInterruptAcknowledge();
    testCp0EntryHiPreservesCompleteVpn2Field();
    testCp0ExtendedTlbRefillVectorsPreserveRegionAndFaultContext();
    testCp0TlbExceptionEntryHiPreservesVpn2Bits16To13();
    testCp0ConfigLocksEarlyFieldsAfterFirstStore();
    testCp0WatchLoReadWriteMatchingAndExlDeferral();
    testCp0EffectivePrivilegeControls64BitMode();
    testCpuMips3InstructionModeRestrictions();
    testCpuMips3MultiplyModeRestrictions();
    testCpuMips3MultiplyDivideModeRestrictions();
    testCpuCop0DoublewordTransfers();
    testN64ClockTimebaseUsesExactIntegerRatios();
    testMachineOwnsAndResetsEventScheduler();
    testEventSchedulerOrdersCancelsAndAdvancesDeterministically();
    testMachineResetClearsPiAndSpDmaRegisters();
    testSiStatusRegisterIsMappedAndAcknowledged();
    testAbsent64DdReadReturnsOpenBusValue();
    testPifRamWindowIsMappedForHleAccess();
    testMachineResetClearsRspAndSpExecutionState();
    testMachineResetPreservesInsertedCartridgeAndClearsRdram();
    testMachineResetClearsCpuAndMiInterruptState();
    testTlbPairedPagesAsidGlobalAndPermissions();
    testTlbLargeFourMiBPagesRespectPageMask();
    testTlbEverySupportedPairedPageSizeAndBoundary();
    testTlbFourMiBPagesNormalizeEntryHiAndCoverFaultAddresses();
    testTlbSupportsSixteenMiBPagesAndNormalizesVpn();
    testTlb64BitRegionBitsRemainDistinctAcrossMappedSegments();
    testTlb64BitVpn2RetainsBitsAbovePairedPageOffset();
    testTlb64BitXkphysAndMappedAddressValidation();
    testTlbEntriesRemainModeIndependentAcrossAddressWidths();
    testCp0RandomCyclesWithinWiredBoundary();
    testCp0RandomWiredBoundaryEdgeValuesAndSoftwareBit();
    testCpuExceptionAdvancesCp0TimersWithoutRetiringInstruction();
    testCp0CountAndRandomCanAdvanceIndependently();
    testCp0ErrorLevelMasksInterrupts();
    testCpuNmiBypassesInterruptMaskAndUsesErrorEpc();
    testCpuNmiInvalidatesLoadLinkedReservation();
    testCp0CountCompareTimerInterrupt();
    testMiExternalInterruptReachesMainCpu();
    testMiExternalInterruptDeassertionClearsCpuPendingBit();
    testMiMaskCommandsDriveCpuExternalPendingBit();
    testMiInterruptSourcesRemainAggregatedWhenOneMaskIsCleared();
    testCpuAcceptsCp0TimerInterruptBetweenInstructions();
    testCpuDefersTimerInterruptUntilAfterBranchDelaySlot();
    testCpuGeneralExceptionUsesBootVectorWhenBevIsSet();
    testCp0ExceptionWhileErrorLevelSetPreservesErrorEpc();
    testCp0TlbRefillVectorsRespectBevAndExceptionLevel();
    testCpuNestedExceptionPreservesEpcAndBranchDelay();
    testCpuSyscallAndBreakpointExceptions();
    testCpuSyscallAndBreakpointInBranchDelaySlot();
    testCpuSpecialTrapInstructions();
    testCpuRegimmTrapImmediateInstructions();
    testCpuR4300DataCacheHitWritebackInstruction();
    testCpuR4300CachePrivilegeAndTlbTranslation();
    testCpuSyncInstructionAndReservedFields();
    testCpuMoveConditionalInstructions();
    testCpuRejectsInvalidBlezBgtzEncodings();
    testCpuRejectsInvalidSpecialShiftAndJumpEncodings();
    testCpuBranchLikelyDelaySlotSemantics();
    testCpuEretClearsLoadLinkedReservation();
    testCpuEretRestoresExceptionReturnAddress();
    testCpuEretReturnsToBranchAfterDelaySlotException();
    testCpuRejectsInvalidCop0ReservedFields();
    testCpuCop1UnusableExceptionSetsCauseCoprocessorNumber();
    testCpuCop1ReservedFormatRaisesReservedInstruction();
    testCpuCop1UnaryReservedFtField();
    testCpuCop1LongIntegerConversions();
    testCpuCop1DoubleArithmeticUnderflowOverflowFlags();
    testCpuCop1DoubleArithmeticEnabledOverflowTrapBeforeWrite();
    testCpuCop1DoubleArithmeticEnabledUnderflowTrapBeforeWrite();
    testCpuCop1DoubleArithmeticInexactFlags();
    testCpuCop1SingleArithmeticDirectedRounding();
    testCpuCop1SingleAndDoubleArithmetic();
    testCpuCop1MovePreservesFcr31CauseAndFlags();
    testCpuCop1InstructionClassesHaveCorrectExceptionBehavior();
    testCpuCop1ControlRegisterTransfers();
    testCpuCop1InexactConversionUpdatesFcr31();
    testCpuCop1ArithmeticExceptionsUpdateFcr31();
    testCpuCop1DoubleToSingleEnabledExceptionsTrapBeforeWrite();
    testCpuCop1EnabledExceptionTrapsBeforeDestinationWrite();
    testCpuCop1DivisionAndSquareRootExceptionsUpdateFcr31();
    testCpuCop1SinglePrecisionComparisonsUpdateFcc0();
    testCpuCop1NaNComparisonInvalidAndEnabledTrap();
    testCpuCop1DoublePrecisionComparisonsInFr0Mode();
    testCpuCop1FixedWordRoundingIgnoresFcr31Mode();
    testCpuCop1WordConversionInvalidRangeAndSpecialValues();
    testCpuCop1DoubleToWordConversionBoundsAndRounding();
    testCpuCop1DoubleToWordEnabledInvalidTrap();
    testCpuCop1WordToSingleAndDoubleConversions();
    testCpuCop1DoubleToSingleHonorsRoundingMode();
    testCpuCop1DoubleToSingleUnderflowAndOverflowFlags();
    testCpuCop1WordToSingleHonorsRoundingMode();
    testCpuCop1WordToSingleEnabledInexactTrap();
    testCpuCop1CvtWRoundModesPositiveAndNegativeTies();
    testCpuCop1WordRegisterTransfers();
    testCpuCop1MemoryTransfers();
    testCpuCop1MemoryTransfersRespectTlbAndAlignmentFaults();
    testCpuCop1AllMemoryTransfersRequireCu1();
    testCpuCop1BranchConditionAndLikelyDelaySlot();
    testCpuCop0RequiresKernelPrivilege();
    testCpuCop0PrivilegedOperationsRequireKernelPrivilege();
    testCpuUserModeCannotFetchFromKseg0OrKseg1();
    testCpuUserModeCannotLoadOrStoreKseg0OrKseg1();
    testCpuSupervisorModeCannotAccessKseg0OrKseg1();
    testCpuPrivilegeChecksForSsegAndKseg3();
    testCpuSupervisorSsegUsesTlbForFetchLoadAndStore();
    testCpuKseg3LoadStoreUsesTlbTranslation();
    testCpuEretPrioritizesErrorEpcWhenErlAndExlAreSet();
    testCpuEretUsesErrorEpcWhenErlIsSet();
    testCpuEretRestoresUserPrivilegeFromStatus();
    testCpuMtc0StatusChangesPrivilegeForNextInstruction();
    testCpuMtc0WorksInKernelMode();
    testCpuMtc0RequiresKernelPrivilege();
    testCpuNestedTlbExceptionUpdatesFaultAddressRegisters();
    testCpuXContextWritesOnlyPteBaseField();
    testTlbFaultsPreservePhysicalOutputAndRejectUnsupportedMasks();
    testTlbPreservesEveryEntryLoCacheAttribute();
    testCpuCop0TlbInstructionsWriteProbeAndReadEntry();
    testCpuCop0TlbRoundTripsIndependentGlobalBits();
    testCpuCop0TlbProbeDuplicateMatchSetsShutdownFlag();
    testCpuTlbLoadDuplicateMatchSetsShutdownFlag();
    testCpuCop0TlbInstructionsRoundTripSixteenMiBPageMask();
    testCpuCop0TlbWriteIndexCanReplaceWiredEntry();
    testCpuCop0TlbWriteRandomHonorsWiredBoundary();
    testMachineRdpRunnerHonorsCommandBudget();
    testMachineRunsRdpFillIntoFramebuffer();
    testMachineRunsRdpTextureLoadIntoTmem();
    testMachineRdpRunnerConsumesUnsupportedCommands();
    testMachineOwnsAndProcessesRdpState();
    testCpuKsegDirectMappingWithoutTlb();
    testCpuFetchesAndExecutesFromCartridgeKseg1();
    testCpuProgramsPiDmaAndExecutesCartridgePayload();
    testCpuHiLoMultiplyDivideAndTransfers();
    testCpuHiLoDoublewordTransfers();
    testCpuDoublewordMultiplyDivide();
    testCpuDoublewordMultiplyDivideEdgeCases();
    testCpuWordDivideBoundaryCases();
    testCpuWordMultiplyBoundaryCases();
    testCpuLoadLinkedStoreConditional();
    testCpuLoadLinkedStoreConditionalDetectsPiDmaWrite();
    testCpuLoadLinkedStoreConditionalDetectsSpDmaWrite();
    testCpuLoadLinkedStoreConditionalIgnoresUnrelatedBusWrites();
    testCpuLoadLinkedStoreConditionalDetectsWritesInSameGranule();
    testCpuLoadLinkedStoreConditionalDetectsBusWrites();
    testCpuExceptionInvalidatesLoadLinkedReservation();
    testCpuInterruptInvalidatesLoadLinkedReservation();
    testCpuMemoryFaultInvalidatesLoadLinkedReservation();
    testCpuBusDataFaultInvalidatesLoadLinkedReservation();
    testCpuDataAddressErrorPrecedesTlbFault();
    testCpuJalrUnalignedTargetFaultsAfterDelaySlot();
    testCpuNonCanonicalInstructionAddressRaisesAddressLoad();
    testCpuBusInstructionFaultInvalidatesLoadLinkedReservation();
    testCpuAddressStoreFaultInvalidatesLoadLinkedReservation();
    testCpuBusStoreFaultInvalidatesLoadLinkedReservation();
    testCpuTlbStoreFaultInvalidatesLoadLinkedReservation();
    testCpuTlbInvalidStoreFaultInvalidatesLoadLinkedReservation();
    testCpuTlbInvalidLoadFaultInvalidatesLoadLinkedReservation();
    testCpuTlbLoadMissInvalidatesLoadLinkedReservation();
    testCpuTlbLoadMissInBranchDelaySlotInvalidatesLoadLinkedReservation();
    testCpuTlbFetchMissInvalidatesLoadLinkedReservation();
    testCpuTlbInvalidFetchFaultInvalidatesLoadLinkedReservation();
    testCpuTlbModifiedStoreFaultInvalidatesLoadLinkedReservation();
    testCpuDoublewordLoadLinkedStoreConditional();
    testCpuSignedArithmeticAndImmediateComparisons();
    testCpuUnalignedWordMemoryOperations();
    testCpuUnalignedDoublewordMemoryOperations();
    testCpuUnalignedMergeOperationsRespectTlbFaults();
    testCpuUnalignedDoublewordMemoryBoundaryFaults();
    testCpuRunnerHonorsInstructionBudgetAndStopsAtBudget();
    testCpuRunnerExecutesExceptionVectorAndPreservesSnapshot();
    testHleBootRejectsInvalidEntryWithoutResettingMachine();
    testCpuTlbStoreMissHandlerMapsPageAndRetriesDelaySlotStore();
    testCpuTlbFetchMissHandlerMapsPageAndRetriesInstruction();
    testHleBootRejectsPayloadBeyondRdramWithoutResettingMachine();
    testHleBootAcceptsPayloadEndingExactlyAtRdramBoundary();
    testHleBootEnablesKusegTlbTranslation();
    testCartridgeHleBootInitializesRdramDmemAndCpuState();
    testCartridgeIpl3HleExecutesRealDmemBootBlockWithoutPreloadingPayload();
    testHleBootUsesDetectedCicAndTvProfile();
    testMachineDoesNotRetryUnsupportedRspInstruction();
    testSharedCpuRspBusAndSpBreak();
    std::cout << "N64 machine CPU/RSP integration tests passed.\n";
    return 0;
}
