#include "n64/cp0.h"

namespace m64plus::n64 {
namespace {
constexpr std::uint64_t kCauseBd = 1ULL << 31U;
constexpr std::uint64_t kCauseExcCodeMask = 0x1FULL << 2U;
constexpr std::uint64_t kCauseCoprocessorMask = 3ULL << 28U;
constexpr std::uint64_t kCauseSoftwareInterruptMask = 0x3ULL << 8U;
constexpr std::uint64_t kCauseTimerInterrupt = 1ULL << 15U;
constexpr std::uint64_t kCauseMiInterrupt = 1ULL << 10U;
constexpr std::uint64_t kCauseInterruptPendingMask = 0xFFULL << 8U;
// VR4300 Status writable fields: CU/RP/FR/RE/ITS, BEV, SR, CH,
// interrupt mask, KX/SX/UX, KSU, ERL/EXL and IE. Reserved bits and
// the unused CE/DE fields read as zero; TS is hardware-owned and preserved.
constexpr std::uint64_t kStatusTs = 1ULL << 21U;
constexpr std::uint64_t kStatusWritableMask = 0xFF54FFFFULL;
constexpr std::uint64_t kEntryLoMask = 0x03FFFFFFULL;
// EntryHi stores region R[63:62], the full VPN2[39:13], and ASID[7:0].
constexpr std::uint64_t kEntryHiMask = 0xC00000FFFFFFE0FFULL;
constexpr std::uint64_t kPageMaskMask = 0x01FFE000ULL;
constexpr std::uint64_t kContextMask = 0xFFFFFFFFFF800000ULL;
constexpr std::uint64_t kXContextMask = 0xFFFFFFFE00000000ULL;
constexpr std::uint64_t kWatchLoMask = 0xFFFFFFFBULL; // PAddr[31:3], R, W; bit 2 is reserved.
constexpr std::uint64_t kWatchHiMask = 0xFULL; // Compatibility PAddr[35:32] field.
constexpr std::uint64_t kConfigEc = 0x7ULL << 28U;
constexpr std::uint64_t kConfigFixedFields = (0x06ULL << 16U) | (0x646ULL << 4U);
constexpr std::uint64_t kConfigEarlyWritableMask = (0xFULL << 24U) | (1ULL << 15U);
constexpr std::uint64_t kConfigAlwaysWritableMask = (1ULL << 3U) | 0x7ULL;
constexpr std::uint64_t kConfigWritableMask =
    kConfigEarlyWritableMask | kConfigAlwaysWritableMask;
constexpr std::uint64_t kConfigResetFields = (0x7ULL << 28U) | (1ULL << 15U);
}

Cp0::Cp0() { reset(); }

void Cp0::reset() noexcept {
    registers_.fill(0);
    storeInstructionSeen_ = false;
    registers_[kRandom] = 31;
    registers_[kPrId] = 0x00000B00ULL; // VR4300 implementation ID; revision 0 is unspecified.
    // N64 VR4300 clock-ratio profile (EC=111); BE defaults to big-endian.
    // CU and K0 are software-configurable and start deterministically at zero.
    registers_[Cp0::kConfig] = kConfigResetFields;
}

std::uint64_t Cp0::read(unsigned index) const noexcept {
    if (index == kConfig)
        return (registers_[kConfig] & kConfigWritableMask) |
               kConfigEc | kConfigFixedFields;
    return index < registers_.size() ? registers_[index] : 0;
}

bool Cp0::write(unsigned index, std::uint64_t value) noexcept {
    if (index >= registers_.size()) return false;
    switch (index) {
    case kIndex:
        registers_[index] = value & 0x8000001FULL;
        return true;
    case kRandom:
        // VR4300 Random[5] is software-readable/writable but ignored by
        // TLB indexing. Random[4:0] remains hardware-managed.
        registers_[index] = (registers_[index] & 0x1FULL) | (value & 0x20ULL);
        return true;
    case kEntryLo0:
    case kEntryLo1:
        registers_[index] = value & kEntryLoMask;
        return true;
    case kContext:
        registers_[index] = (registers_[index] & ~kContextMask) | (value & kContextMask);
        return true;
    case kPageMask:
        registers_[index] = value & kPageMaskMask;
        return true;
    case kWired:
        // Wired is six bits wide. Bit 5 is software-visible but ignored by
        // TLB indexing; bits 4:0 define the non-random boundary.
        registers_[index] = value & 0x3FULL;
        registers_[kRandom] = 31;
        return true;
    case kLlAddr:
        // Diagnostic physical address from the most recent LL/LLD.
        registers_[index] = value & 0x0FFFFFFFULL;
        return true;
    case kWatchLo:
        registers_[index] = value & kWatchLoMask;
        return true;
    case kWatchHi:
        // VR4300 physical addresses are 32-bit; retain the four compatibility bits.
        registers_[index] = value & kWatchHiMask;
        return true;
    case kTagLo:
    case kTagHi:
        // VR4300 TagLo and TagHi are 32-bit software-readable/writable
        // registers. TagHi is unused by the N64 cache implementation but
        // MTC0/MFC0 access remains architecturally supported.
        registers_[index] = static_cast<std::uint32_t>(value);
        return true;
    case kBadVAddr:
        // BadVAddr is hardware-written by address/TLB exceptions and is
        // architecturally read-only to software.
        return false;
    case kEpc:
    case kErrorEpc:
        registers_[index] = value;
        return true;
    case kCount:
        registers_[index] = static_cast<std::uint32_t>(value);
        return true;
    case kEntryHi:
        registers_[index] = value & kEntryHiMask;
        return true;
    case kCompare:
        registers_[index] = static_cast<std::uint32_t>(value);
        registers_[kCause] &= ~kCauseTimerInterrupt;
        return true;
    case kConfig: {
        // EP and BE may only be changed during uncached initialization before
        // the first store instruction. CU and K0 remain software-writable.
        const std::uint64_t writableMask = kConfigAlwaysWritableMask |
            (storeInstructionSeen_ ? 0ULL : kConfigEarlyWritableMask);
        registers_[kConfig] = (registers_[kConfig] & ~writableMask) |
                              (value & writableMask);
        return true;
    }
    case kStatus:
        // TS is read-only and reflects TLB shutdown state. Preserve the
        // hardware-owned value while accepting only architecturally writable bits.
        registers_[index] = (registers_[index] & kStatusTs) |
                            (value & kStatusWritableMask);
        return true;
    case kCause:
        registers_[index] = (registers_[index] & ~kCauseSoftwareInterruptMask) |
                            (value & kCauseSoftwareInterruptMask);
        return true;
    case kXContext:
        registers_[index] = (registers_[index] & ~kXContextMask) | (value & kXContextMask);
        return true;
    default:
        return false;
    }
}

void Cp0::markStoreExecuted() noexcept {
    storeInstructionSeen_ = true;
}

void Cp0::setExternalInterrupt(bool asserted) noexcept {
    if (asserted) registers_[kCause] |= kCauseMiInterrupt;
    else registers_[kCause] &= ~kCauseMiInterrupt;
}

bool Cp0::kernelMode() const noexcept {
    const std::uint64_t status = registers_[kStatus];
    return (status & (kStatusExl | kStatusErl)) != 0 ||
           (status & kStatusKsuMask) == 0;
}

bool Cp0::supervisorMode() const noexcept {
    if (kernelMode()) return true;
    return (registers_[kStatus] & kStatusKsuMask) == (1ULL << 3U);
}

bool Cp0::supports64BitMode() const noexcept {
    const std::uint64_t status = registers_[kStatus];
    // EXL/ERL force Kernel privilege regardless of the saved KSU field.
    if ((status & (kStatusExl | kStatusErl)) != 0 ||
        (status & kStatusKsuMask) == 0) {
        return (status & kStatusKx) != 0;
    }
    if ((status & kStatusKsuMask) == (1ULL << 3U))
        return (status & kStatusSx) != 0;
    if ((status & kStatusKsuMask) == (2ULL << 3U))
        return (status & kStatusUx) != 0;
    // KSU=3 is reserved and must not enable 64-bit execution.
    return false;
}

bool Cp0::watchMatches(std::uint32_t physicalAddress, bool isStore) const noexcept {
    // Watch is deferred while EXL=1. WatchHi.PAddr1 is retained for software
    // compatibility, but the VR4300 exposes only 32-bit physical addresses.
    if ((registers_[kStatus] & kStatusExl) != 0ULL) return false;
    const std::uint64_t watch = registers_[kWatchLo];
    const std::uint64_t enable = isStore ? 1ULL : 2ULL;
    if ((watch & enable) == 0ULL) return false;
    return (static_cast<std::uint64_t>(physicalAddress) & 0xFFFFFFF8ULL) ==
           (watch & 0xFFFFFFF8ULL);
}

bool Cp0::interruptRequested() const noexcept {
    const std::uint64_t status = registers_[kStatus];
    const std::uint64_t pending = registers_[kCause] & status & kCauseInterruptPendingMask;
    return (status & kStatusIe) != 0 &&
           (status & (kStatusExl | kStatusErl)) == 0 && pending != 0;
}

void Cp0::tickCount() noexcept {
    const std::uint32_t next = static_cast<std::uint32_t>(registers_[kCount]) + 1U;
    registers_[kCount] = next;
    if (next == static_cast<std::uint32_t>(registers_[kCompare]))
        registers_[kCause] |= kCauseTimerInterrupt;
}

void Cp0::tickRandom() noexcept {
    const std::uint64_t wired = registers_[kWired] & 0x1FULL;
    const std::uint64_t random = registers_[kRandom] & 0x1FULL;
    const std::uint64_t softwareBit = registers_[kRandom] & 0x20ULL;
    registers_[kRandom] = softwareBit | (random <= wired ? 31ULL : random - 1ULL);
}

void Cp0::tick() noexcept {
    tickCount();
    tickRandom();
}

std::uint64_t Cp0::raiseException(ExceptionCode code, std::uint64_t instructionPc,
                                  bool inDelaySlot, std::uint64_t badAddress,
                                  bool tlbRefill, bool extendedTlbRefill,
                                  unsigned coprocessorNumber) noexcept {
    const bool wasExceptionLevel = (registers_[kStatus] & kStatusExl) != 0;
    const bool isTlbException = code == ExceptionCode::TlbLoad ||
        code == ExceptionCode::TlbStore || code == ExceptionCode::TlbModification;
    const bool useTlbRefillVector = tlbRefill && !wasExceptionLevel &&
        (code == ExceptionCode::TlbLoad || code == ExceptionCode::TlbStore);
    if (!wasExceptionLevel) {
        registers_[kEpc] = inDelaySlot ? instructionPc - 4U : instructionPc;
        if (inDelaySlot) registers_[kCause] |= kCauseBd;
        else registers_[kCause] &= ~kCauseBd;
    }
    // TLB fault address registers update even when EXL is already set.
    if (isTlbException) {
        registers_[kContext] = (registers_[kContext] & ~0x7FFFF0ULL) |
            ((badAddress >> 9U) & 0x7FFFF0ULL);
        // XContext.BadVPN2 receives VA[39:13] in bits [30:4].
        // XContext.R receives the top-level virtual region VA[63:62]
        // in bits [32:31]; it is not copied from VA[32:31].
        // Preserve PTEBase [63:33] and replace only the fault fields.
        constexpr std::uint64_t xContextFaultMask = 0x1FFFFFFF0ULL;
        const std::uint64_t xContextFaultFields =
            ((badAddress >> 9U) & 0x7FFFFFF0ULL) |
            ((badAddress >> 31U) & 0x180000000ULL);
        registers_[kXContext] =
            (registers_[kXContext] & ~xContextFaultMask) | xContextFaultFields;
        registers_[kEntryHi] = (registers_[kEntryHi] & 0xFFULL) |
            (badAddress & (0xC000000000000000ULL | 0x000000FFFFFFE000ULL));
    }
    if (code == ExceptionCode::CoprocessorUnusable) {
        registers_[kCause] = (registers_[kCause] & ~kCauseCoprocessorMask) |
            ((static_cast<std::uint64_t>(coprocessorNumber) & 3ULL) << 28U);
    }
    registers_[kCause] = (registers_[kCause] & ~kCauseExcCodeMask) |
        (static_cast<std::uint64_t>(code) << 2U);
    if (code == ExceptionCode::AddressLoad || code == ExceptionCode::AddressStore ||
        isTlbException) {
        registers_[kBadVAddr] = badAddress;
    }
    registers_[kStatus] |= kStatusExl;
    // The VR4300 has distinct refill vectors for 32-bit TLB misses and
    // 64-bit XTLB misses. The latter adds offset 0x080 to the selected base.
    const std::uint64_t refillOffset = extendedTlbRefill ? 0x80ULL : 0ULL;
    if ((registers_[kStatus] & kStatusBev) != 0)
        return useTlbRefillVector
            ? 0xFFFFFFFFBFC00200ULL + refillOffset
            : 0xFFFFFFFFBFC00380ULL;
    return useTlbRefillVector
        ? 0xFFFFFFFF80000000ULL + refillOffset
        : 0xFFFFFFFF80000180ULL;
}

std::uint64_t Cp0::raiseNmi(std::uint64_t restartPc) noexcept {
    // NMI is independent of EXL, ERL and IE. Preserve the ordinary exception
    // state and save the restart point in the separate ErrorEPC register.
    registers_[kErrorEpc] = restartPc;
    constexpr std::uint64_t kStatusSr = 1ULL << 20U;
    registers_[kStatus] &= ~(1ULL << 21U); // Hardware clears TLB shutdown.
    registers_[kStatus] |= kStatusErl | kStatusBev | kStatusSr;
    return 0xFFFFFFFFBFC00000ULL;
}

std::uint64_t Cp0::exceptionReturn() noexcept {
    if ((registers_[kStatus] & kStatusErl) != 0) {
        const std::uint64_t target = registers_[kErrorEpc];
        registers_[kStatus] &= ~kStatusErl;
        return target;
    }
    const std::uint64_t target = registers_[kEpc];
    registers_[kStatus] &= ~kStatusExl;
    return target;
}

void Cp0::setTlbShutdown() noexcept {
    registers_[kStatus] |= kStatusTs;
}

bool Cp0::exceptionLevel() const noexcept {
    return (registers_[kStatus] & kStatusExl) != 0;
}

} // namespace m64plus::n64
