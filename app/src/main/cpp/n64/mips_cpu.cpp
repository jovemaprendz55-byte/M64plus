#include "n64/mips_cpu.h"
#include "n64/rdram.h"
#include "n64/bus.h"
#include "n64/cp0.h"
#include "n64/tlb.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
namespace m64plus::n64 {
namespace {
std::uint64_t memoryWriteEpoch(const Rdram& memory, std::uint32_t address) noexcept {
    return memory.reservationEpoch(address);
}
std::uint64_t memoryWriteEpoch(const Bus& memory, std::uint32_t address) noexcept {
    return memory.rdramReservationEpoch(address);
}
std::uint64_t signExtend32(std::uint32_t value) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}
std::uint64_t signExtend16(std::uint16_t value) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int16_t>(value)));
}

enum class VirtualAddressKind : std::uint8_t { Invalid, TlbMapped, Direct };
struct VirtualAddressInfo {
    VirtualAddressKind kind = VirtualAddressKind::Invalid;
    bool forceTlb = false;
};

VirtualAddressInfo classifyVirtualAddress(std::uint64_t address,
                                           const Cp0& cp0) noexcept {
    const bool kernel = cp0.kernelMode();
    const bool supervisor = cp0.supervisorMode();
    const bool address64 = cp0.supports64BitMode();

    if (!address64) {
        const std::uint32_t low = static_cast<std::uint32_t>(address);
        const std::uint64_t canonical = signExtend32(low);
        if (address != low && address != canonical) return {};
        if (low < 0x80000000U)
            return {VirtualAddressKind::TlbMapped, false};
        if (low < 0xC0000000U)
            return kernel ? VirtualAddressInfo{VirtualAddressKind::Direct, true}
                          : VirtualAddressInfo{};
        if (low < 0xE0000000U)
            return (kernel || supervisor)
                ? VirtualAddressInfo{VirtualAddressKind::TlbMapped, true}
                : VirtualAddressInfo{};
        return kernel ? VirtualAddressInfo{VirtualAddressKind::TlbMapped, true}
                      : VirtualAddressInfo{};
    }

    constexpr std::uint64_t regionMask = 0xC000000000000000ULL;
    constexpr std::uint64_t upperMask = 0x3FFFFF0000000000ULL; // VA[61:40]
    constexpr std::uint64_t xkphysReservedMask = 0x07FFFFFF00000000ULL; // VA[58:32]
    const std::uint64_t region = address & regionMask;
    const std::uint64_t upper = address & upperMask;
    const std::uint32_t low = static_cast<std::uint32_t>(address);

    if (kernel) {
        if (region == 0x8000000000000000ULL) {
            if ((address & xkphysReservedMask) != 0ULL) return {};
            return {VirtualAddressKind::Direct, true};
        }
        if ((region == 0x0000000000000000ULL ||
             region == 0x4000000000000000ULL ||
             region == 0xC000000000000000ULL) && upper == 0ULL)
            return {VirtualAddressKind::TlbMapped,
                    region != 0x0000000000000000ULL};
        if (region == 0xC000000000000000ULL &&
            upper == upperMask && low >= 0x80000000U) {
            return low < 0xC0000000U
                ? VirtualAddressInfo{VirtualAddressKind::Direct, true}
                : VirtualAddressInfo{VirtualAddressKind::TlbMapped, true};
        }
        return {};
    }

    if (supervisor) {
        if ((region == 0x0000000000000000ULL ||
             region == 0x4000000000000000ULL) && upper == 0ULL)
            return {VirtualAddressKind::TlbMapped,
                    region == 0x4000000000000000ULL};
        if (region == 0xC000000000000000ULL && upper == upperMask &&
            low >= 0xC0000000U && low < 0xE0000000U)
            return {VirtualAddressKind::TlbMapped, true};
        return {};
    }

    // User mode has only xuseg when UX=1: VA[63:40] must be zero.
    if (region == 0x0000000000000000ULL && upper == 0ULL)
        return {VirtualAddressKind::TlbMapped, false};
    return {};
}

double roundNearestEven(double value) noexcept {
    if (!std::isfinite(value)) return value;
    const double lower = std::floor(value);
    const double fraction = value - lower;
    if (fraction < 0.5) return lower;
    if (fraction > 0.5) return lower + 1.0;
    // At an exact halfway point, choose the even integer independently of
    // the host floating-point environment's current rounding mode.
    return std::fmod(std::fabs(lower), 2.0) == 0.0 ? lower : lower + 1.0;
}

bool isSignalingNaN32(std::uint32_t bits) noexcept {
    const std::uint32_t exponent = bits & 0x7F800000U;
    const std::uint32_t fraction = bits & 0x007FFFFFU;
    const bool quietBit = (fraction & 0x00400000U) != 0U;
    return exponent == 0x7F800000U && fraction != 0U && !quietBit;
}

bool isSignalingNaN64(std::uint64_t bits) noexcept {
    const std::uint64_t exponent = bits & 0x7FF0000000000000ULL;
    const std::uint64_t fraction = bits & 0x000FFFFFFFFFFFFFULL;
    const bool quietBit = (fraction & 0x0008000000000000ULL) != 0ULL;
    return exponent == 0x7FF0000000000000ULL && fraction != 0ULL && !quietBit;
}

bool isQuietNaN32(std::uint32_t bits) noexcept {
    return (bits & 0x7F800000U) == 0x7F800000U &&
           (bits & 0x007FFFFFU) != 0U &&
           (bits & 0x00400000U) != 0U;
}

bool isQuietNaN64(std::uint64_t bits) noexcept {
    return (bits & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL &&
           (bits & 0x000FFFFFFFFFFFFFULL) != 0ULL &&
           (bits & 0x0008000000000000ULL) != 0ULL;
}

bool isDenormal32(std::uint32_t bits) noexcept {
    return (bits & 0x7F800000U) == 0U && (bits & 0x007FFFFFU) != 0U;
}

bool isDenormal64(std::uint64_t bits) noexcept {
    return (bits & 0x7FF0000000000000ULL) == 0ULL &&
           (bits & 0x000FFFFFFFFFFFFFULL) != 0ULL;
}

bool isExactProduct(double left, double right, double target) noexcept {
    // Compare the exact binary product with target without rounding an
    // intermediate residual (which can itself underflow to zero).
    std::uint64_t leftBits = 0;
    std::uint64_t rightBits = 0;
    std::uint64_t targetBits = 0;
    std::memcpy(&leftBits, &left, sizeof(leftBits));
    std::memcpy(&rightBits, &right, sizeof(rightBits));
    std::memcpy(&targetBits, &target, sizeof(targetBits));

    const auto significand = [](std::uint64_t bits) noexcept -> std::uint64_t {
        const std::uint64_t fraction = bits & 0x000FFFFFFFFFFFFFULL;
        const unsigned exponent = static_cast<unsigned>((bits >> 52U) & 0x7FFU);
        return exponent == 0U ? fraction : (fraction | 0x0010000000000000ULL);
    };
    const auto binaryExponent = [](std::uint64_t bits) noexcept {
        const int exponent = static_cast<int>((bits >> 52U) & 0x7FFU);
        return exponent == 0 ? -1074 : exponent - 1023 - 52;
    };

    __extension__ typedef unsigned __int128 WideUnsigned;
    WideUnsigned product = static_cast<WideUnsigned>(significand(leftBits)) *
                           significand(rightBits);
    std::uint64_t targetSignificand = significand(targetBits);
    const bool productNegative =
        ((leftBits ^ rightBits) & 0x8000000000000000ULL) != 0ULL;
    const bool targetNegative = (targetBits & 0x8000000000000000ULL) != 0ULL;
    if (productNegative != targetNegative) return false;
    if (product == 0U || targetSignificand == 0U)
        return product == 0U && targetSignificand == 0U;

    int productExponent = binaryExponent(leftBits) + binaryExponent(rightBits);
    int targetExponent = binaryExponent(targetBits);
    while ((product & 1U) == 0U) {
        product >>= 1U;
        ++productExponent;
    }
    while ((targetSignificand & 1U) == 0U) {
        targetSignificand >>= 1U;
        ++targetExponent;
    }
    return productExponent == targetExponent &&
           product == static_cast<WideUnsigned>(targetSignificand);
}
}
MipsCpu::MipsCpu() { reset(); }
void MipsCpu::reset(std::uint64_t pc) {
    gpr_.fill(0);
    fpr_.fill(0);
    fcr31_ = 0;
    pc_ = pc;
    executed_ = 0;
    hi_ = 0;
    lo_ = 0;
    reservationValid_ = false;
    pendingNmi_ = false;
    reservationAddress_ = 0;
    reservationWriteEpoch_ = 0;
    pendingBranch_ = false;
    pendingBranchTarget_ = 0;
    cp0_.reset();
    exceptionReturnSnapshot_ = {};
    exceptionHistory_ = {};
    exceptionHistoryNext_ = 0;
    exceptionHistorySize_ = 0;
    exceptionReturnHistory_ = {};
    exceptionReturnHistoryNext_ = 0;
    exceptionReturnHistorySize_ = 0;
    tlb_.reset();
    tlbHistory_ = {};
    tlbHistoryNext_ = 0;
    tlbHistorySize_ = 0;
    cp0WriteHistory_ = {};
    cp0WriteHistoryNext_ = 0;
    cp0WriteHistorySize_ = 0;
    instructionHistory_ = {};
    initialInstructionTrace_ = {};
    initialInstructionTraceSize_ = 0;
    instructionHistoryNext_ = 0;
    instructionHistorySize_ = 0;
    waitLoopTrace_ = {};
    waitLoopTraceSize_ = 0;
    hasWaitLoopTrace_ = false;
    refillHistory_ = {};
    refillHistoryNext_ = 0;
    refillHistorySize_ = 0;
    capturingTlbRefillHandler_ = false;
    memoryReadHistory_ = {};
    memoryReadHistoryNext_ = 0;
    memoryReadHistorySize_ = 0;
    memoryWriteHistory_ = {};
    memoryWriteHistoryNext_ = 0;
    memoryWriteHistorySize_ = 0;
    spMemoryWriteHistory_ = {};
    spMemoryWriteHistoryNext_ = 0;
    spMemoryWriteHistorySize_ = 0;
    tlbEnabled_ = false;
    haltOnExceptionEnabled_ = false;
    hasLastException_ = false;
    lastExceptionTlbRefill_ = false;
    haltedOnException_ = false;
    lastExceptionPc_ = 0;
    lastExceptionPhysicalAddress_ = 0;
    lastExceptionInstruction_ = 0;
    lastExceptionCode_ = 0;
    lastExceptionCause_ = 0;
    lastExceptionEpc_ = 0;
    lastExceptionStatus_ = 0;
    lastExceptionBadVAddr_ = 0;
    hasFirstNonInterruptException_ = false;
    firstFaultPc_ = 0;
    firstFaultExecuted_ = 0;
    firstFaultInstruction_ = 0;
    firstFaultPhysicalAddress_ = 0;
    firstFaultCode_ = 0;
    firstFaultCause_ = 0;
    firstFaultEpc_ = 0;
    firstFaultBadVAddr_ = 0;
    firstFaultEntryHi_ = 0;
    firstFaultContext_ = 0;
    firstFaultXContext_ = 0;
    firstFaultPageMask_ = 0;
    firstFaultEntryLo0_ = 0;
    firstFaultEntryLo1_ = 0;
    firstFaultTlbChecked_ = false;
    firstFaultTlbProbeIndex_ = -2;
    firstFaultTlbAsid_ = 0;
    firstFaultTlbResult_ = 0;
    firstFaultRegisters_.fill(0);
    firstFaultTrace_ = {};
    firstFaultTraceSize_ = 0;
    firstFaultTlbEntries_ = {};
    preFirstFaultTlbWrites_ = {};
    preFirstFaultTlbWriteValid_.fill(false);
}
std::uint64_t MipsCpu::reg(unsigned index) const noexcept {
    return index < gpr_.size() ? (index == 0 ? 0 : gpr_[index]) : 0;
}
std::uint64_t MipsCpu::fpr(unsigned index) const noexcept {
    return index < fpr_.size() ? fpr_[index] : 0;
}
std::uint64_t MipsCpu::pc() const noexcept { return pc_; }
std::uint64_t MipsCpu::instructionsExecuted() const noexcept { return executed_; }
bool MipsCpu::hasLastException() const noexcept { return hasLastException_; }
bool MipsCpu::lastExceptionTlbRefill() const noexcept { return lastExceptionTlbRefill_; }
bool MipsCpu::haltedOnException() const noexcept { return haltedOnException_; }
void MipsCpu::clearLastException() noexcept { hasLastException_ = false; }
std::uint64_t MipsCpu::lastExceptionPc() const noexcept { return lastExceptionPc_; }
std::uint32_t MipsCpu::lastExceptionPhysicalAddress() const noexcept { return lastExceptionPhysicalAddress_; }
std::uint32_t MipsCpu::lastExceptionInstruction() const noexcept { return lastExceptionInstruction_; }
std::uint8_t MipsCpu::lastExceptionCode() const noexcept { return lastExceptionCode_; }
std::uint64_t MipsCpu::lastExceptionCause() const noexcept { return lastExceptionCause_; }
std::uint64_t MipsCpu::lastExceptionEpc() const noexcept { return lastExceptionEpc_; }
std::uint64_t MipsCpu::lastExceptionStatus() const noexcept { return lastExceptionStatus_; }
std::uint64_t MipsCpu::lastExceptionBadVAddr() const noexcept { return lastExceptionBadVAddr_; }
bool MipsCpu::hasFirstNonInterruptException() const noexcept { return hasFirstNonInterruptException_; }
std::uint64_t MipsCpu::firstFaultPc() const noexcept { return firstFaultPc_; }
std::uint64_t MipsCpu::firstFaultExecuted() const noexcept { return firstFaultExecuted_; }
std::uint32_t MipsCpu::firstFaultInstruction() const noexcept { return firstFaultInstruction_; }
std::uint32_t MipsCpu::firstFaultPhysicalAddress() const noexcept { return firstFaultPhysicalAddress_; }
std::uint8_t MipsCpu::firstFaultCode() const noexcept { return firstFaultCode_; }
std::uint64_t MipsCpu::firstFaultCause() const noexcept { return firstFaultCause_; }
std::uint64_t MipsCpu::firstFaultEpc() const noexcept { return firstFaultEpc_; }
std::uint64_t MipsCpu::firstFaultBadVAddr() const noexcept { return firstFaultBadVAddr_; }
std::uint64_t MipsCpu::firstFaultEntryHi() const noexcept { return firstFaultEntryHi_; }
std::uint64_t MipsCpu::firstFaultContext() const noexcept { return firstFaultContext_; }
std::uint64_t MipsCpu::firstFaultXContext() const noexcept { return firstFaultXContext_; }
std::uint64_t MipsCpu::firstFaultPageMask() const noexcept { return firstFaultPageMask_; }
std::uint64_t MipsCpu::firstFaultEntryLo0() const noexcept { return firstFaultEntryLo0_; }
std::uint64_t MipsCpu::firstFaultEntryLo1() const noexcept { return firstFaultEntryLo1_; }
bool MipsCpu::firstFaultTlbChecked() const noexcept { return firstFaultTlbChecked_; }
int MipsCpu::firstFaultTlbProbeIndex() const noexcept { return firstFaultTlbProbeIndex_; }
std::uint8_t MipsCpu::firstFaultTlbAsid() const noexcept { return firstFaultTlbAsid_; }
std::uint8_t MipsCpu::firstFaultTlbResult() const noexcept { return firstFaultTlbResult_; }
std::uint64_t MipsCpu::firstFaultRegister(unsigned index) const noexcept {
    return index < firstFaultRegisters_.size() ? (index == 0 ? 0 : firstFaultRegisters_[index]) : 0;
}
std::size_t MipsCpu::firstFaultInstructionCount() const noexcept { return firstFaultTraceSize_; }
bool MipsCpu::readFirstFaultInstruction(std::size_t index, InstructionSnapshot& output) const noexcept {
    if (index >= firstFaultTraceSize_) return false;
    output = firstFaultTrace_[index];
    return true;
}
bool MipsCpu::readFirstFaultTlbEntry(std::size_t index, TlbEntryData& output) const noexcept {
    if (index >= firstFaultTlbEntries_.size()) return false;
    output = firstFaultTlbEntries_[index];
    return true;
}
bool MipsCpu::readPreFirstFaultTlbWrite(std::size_t index,
                                        TlbOperationSnapshot& output) const noexcept {
    if (index >= preFirstFaultTlbWrites_.size() || !preFirstFaultTlbWriteValid_[index])
        return false;
    output = preFirstFaultTlbWrites_[index];
    return true;
}
void MipsCpu::requestNmi() noexcept { pendingNmi_ = true; }
void MipsCpu::setTlbEnabled(bool enabled) noexcept { tlbEnabled_ = enabled; }
bool MipsCpu::tlbEnabled() const noexcept { return tlbEnabled_; }
void MipsCpu::setHaltOnException(bool enabled) noexcept {
    haltOnExceptionEnabled_ = enabled;
    if (!enabled) haltedOnException_ = false;
}
bool MipsCpu::resumeTlbRefillHandler() noexcept {
    if (!haltedOnException_) return false;
    // Keep haltOnExceptionEnabled_ active: the selected exception vector may
    // execute, but any subsequent exception will pause normally.
    haltedOnException_ = false;
    return true;
}
void MipsCpu::setRegister(unsigned index, std::uint64_t value) noexcept {
    if (index > 0U && index < gpr_.size()) gpr_[index] = value;
}
bool MipsCpu::setCp0Register(unsigned index, std::uint64_t value) noexcept {
    return cp0_.write(index, value);
}
const Cp0& MipsCpu::cp0() const noexcept { return cp0_; }
const ExceptionReturnSnapshot& MipsCpu::lastExceptionReturn() const noexcept {
    return exceptionReturnSnapshot_;
}
bool MipsCpu::readExceptionEvent(std::size_t chronologicalIndex,
                                 ExceptionEventSnapshot& output) const noexcept {
    if (chronologicalIndex >= exceptionHistorySize_) return false;
    const std::size_t oldest = (exceptionHistoryNext_ + kExceptionHistoryCount -
                                exceptionHistorySize_) % kExceptionHistoryCount;
    output = exceptionHistory_[(oldest + chronologicalIndex) % kExceptionHistoryCount];
    return true;
}
bool MipsCpu::readExceptionReturn(std::size_t chronologicalIndex,
                                  ExceptionReturnSnapshot& output) const noexcept {
    if (chronologicalIndex >= exceptionReturnHistorySize_) return false;
    const std::size_t oldest = (exceptionReturnHistoryNext_ + kExceptionReturnHistoryCount -
                                exceptionReturnHistorySize_) % kExceptionReturnHistoryCount;
    output = exceptionReturnHistory_[(oldest + chronologicalIndex) %
                                     kExceptionReturnHistoryCount];
    return true;
}
bool MipsCpu::readTlbEntry(std::size_t index, TlbEntryData& output) const noexcept {
    return tlb_.readEntry(index, output);
}
void MipsCpu::recordTlbOperation(std::uint8_t operation, std::uint64_t targetIndex) noexcept {
    auto& item = tlbHistory_[tlbHistoryNext_];
    item.operation = operation;
    item.pc = pc_;
    item.executedAtOperation = executed_;
    item.entryHi = cp0_.read(Cp0::kEntryHi);
    item.entryLo0 = cp0_.read(Cp0::kEntryLo0);
    item.entryLo1 = cp0_.read(Cp0::kEntryLo1);
    item.index = cp0_.read(Cp0::kIndex);
    item.targetIndex = targetIndex;
    item.random = cp0_.read(Cp0::kRandom);
    item.pageMask = cp0_.read(Cp0::kPageMask);
    item.a0 = gpr_[4];
    item.ra = gpr_[31];
    TlbEntryData entry3{};
    if (tlb_.readEntry(3U, entry3)) {
        item.entry3Occupied = entry3.occupied;
        item.entry3Vpn2 = entry3.virtualPairBase;
        item.entry3PageMask = entry3.pageMask;
        item.entry3EvenPfn = entry3.evenPfn;
        item.entry3OddPfn = entry3.oddPfn;
        item.entry3EvenValid = entry3.evenValid;
        item.entry3OddValid = entry3.oddValid;
    }
    if ((operation == 3U || operation == 4U) && !hasFirstNonInterruptException_ &&
        targetIndex < preFirstFaultTlbWrites_.size()) {
        TlbOperationSnapshot write = item;
        write.targetEntryRead = tlb_.readEntry(static_cast<std::size_t>(targetIndex),
                                               write.targetEntry);
        preFirstFaultTlbWrites_[static_cast<std::size_t>(targetIndex)] = write;
        preFirstFaultTlbWriteValid_[static_cast<std::size_t>(targetIndex)] = true;
    }
    tlbHistoryNext_ = (tlbHistoryNext_ + 1U) % kTlbHistoryCount;
    if (tlbHistorySize_ < kTlbHistoryCount) ++tlbHistorySize_;
}
bool MipsCpu::readTlbOperation(std::size_t chronologicalIndex,
                               TlbOperationSnapshot& output) const noexcept {
    if (chronologicalIndex >= tlbHistorySize_) return false;
    const std::size_t oldest =
        (tlbHistoryNext_ + kTlbHistoryCount - tlbHistorySize_) % kTlbHistoryCount;
    output = tlbHistory_[(oldest + chronologicalIndex) % kTlbHistoryCount];
    return true;
}
void MipsCpu::recordCp0Write(unsigned registerIndex, unsigned sourceRegister,
                              std::uint64_t sourceValue) noexcept {
    auto& item = cp0WriteHistory_[cp0WriteHistoryNext_];
    item.pc = pc_;
    item.registerIndex = registerIndex;
    item.sourceRegister = sourceRegister;
    item.sourceValue = sourceValue;
    item.resultValue = cp0_.read(registerIndex);
    cp0WriteHistoryNext_ = (cp0WriteHistoryNext_ + 1U) % kCp0WriteHistoryCount;
    if (cp0WriteHistorySize_ < kCp0WriteHistoryCount) ++cp0WriteHistorySize_;
}
bool MipsCpu::readCp0Write(std::size_t chronologicalIndex,
                           Cp0WriteSnapshot& output) const noexcept {
    if (chronologicalIndex >= cp0WriteHistorySize_) return false;
    const std::size_t oldest =
        (cp0WriteHistoryNext_ + kCp0WriteHistoryCount - cp0WriteHistorySize_) %
        kCp0WriteHistoryCount;
    output = cp0WriteHistory_[(oldest + chronologicalIndex) % kCp0WriteHistoryCount];
    return true;
}
void MipsCpu::recordInstruction(std::uint64_t pc, std::uint32_t instruction) noexcept {
    // Capture the currently observed terminal loop. The legacy 0x70005064
    // loop can execute first and must not consume this one-shot trace slot.
    const bool captureWaitLoop = !hasWaitLoopTrace_ &&
        pc == 0x7000071CULL;
    std::size_t waitLoopPreviousCount = 0;
    if (captureWaitLoop) {
        waitLoopPreviousCount = std::min<std::size_t>(
            kWaitLoopTraceCount - 1U, instructionHistorySize_);
        const std::size_t oldest = (instructionHistoryNext_ + kInstructionHistoryCount -
                                    instructionHistorySize_) % kInstructionHistoryCount;
        const std::size_t first = instructionHistorySize_ - waitLoopPreviousCount;
        for (std::size_t i = 0; i < waitLoopPreviousCount; ++i) {
            waitLoopTrace_[i] = instructionHistory_[
                (oldest + first + i) % kInstructionHistoryCount];
        }
    }
    auto& item = instructionHistory_[instructionHistoryNext_];
    item.pc = pc;
    item.instruction = instruction;
    item.t0 = gpr_[8];
    item.t1 = gpr_[9];
    item.v0 = gpr_[2];
    item.v1 = gpr_[3];
    item.a0 = gpr_[4];
    item.k0 = gpr_[26];
    item.k1 = gpr_[27];
    item.t2 = gpr_[10];
    item.t8 = gpr_[24];
    item.sp = gpr_[29];
    item.ra = gpr_[31];
    item.a1 = gpr_[5];
    item.a2 = gpr_[6];
    item.a3 = gpr_[7];
    item.gp = gpr_[28];
    item.s3 = gpr_[19];
    item.s4 = gpr_[20];
    item.s5 = gpr_[21];
    item.s6 = gpr_[22];
    item.s7 = gpr_[23];
    if (initialInstructionTraceSize_ < kInitialInstructionTraceCount) {
        initialInstructionTrace_[initialInstructionTraceSize_++] = item;
    }
    if (captureWaitLoop) {
        waitLoopTrace_[waitLoopPreviousCount] = item;
        waitLoopTraceSize_ = waitLoopPreviousCount + 1U;
        hasWaitLoopTrace_ = true;
    }
    instructionHistoryNext_ = (instructionHistoryNext_ + 1U) % kInstructionHistoryCount;
    if (instructionHistorySize_ < kInstructionHistoryCount) ++instructionHistorySize_;
    // Capture only instructions executed after the architectural TLB-refill
    // vector was entered; address ranges alone do not identify an exception handler.
    if (capturingTlbRefillHandler_) {
        auto& refill = refillHistory_[refillHistoryNext_];
        refill = item;
        refillHistoryNext_ = (refillHistoryNext_ + 1U) % kRefillTraceCount;
        if (refillHistorySize_ < kRefillTraceCount) ++refillHistorySize_;
    }
}
std::size_t MipsCpu::initialInstructionTraceCount() const noexcept {
    return initialInstructionTraceSize_;
}
bool MipsCpu::readInitialInstruction(std::size_t index,
                                     InstructionSnapshot& output) const noexcept {
    if (index >= initialInstructionTraceSize_) return false;
    output = initialInstructionTrace_[index];
    return true;
}
bool MipsCpu::readRefillInstruction(std::size_t chronologicalIndex,
                                    InstructionSnapshot& output) const noexcept {
    if (chronologicalIndex >= refillHistorySize_) return false;
    const std::size_t oldest =
        (refillHistoryNext_ + kRefillTraceCount - refillHistorySize_) % kRefillTraceCount;
    output = refillHistory_[(oldest + chronologicalIndex) % kRefillTraceCount];
    return true;
}
void MipsCpu::recordMemoryRead(std::uint64_t pc, std::uint32_t instruction,
                               std::uint32_t virtualAddress, std::uint32_t physicalAddress,
                               unsigned baseRegister, std::uint64_t baseValue,
                               unsigned targetRegister, std::uint64_t loadedValue) noexcept {
    // Keep a focused trace of successful CPU reads from SI registers and PIF RAM.
    // Physical SI window: 0x04800000-0x0480001F; PIF RAM: 0x1FC007C0-0x1FC007FF.
    const bool isSiRead = physicalAddress >= 0x04800000U &&
            physicalAddress < 0x04800020U;
    const bool isPifRead = physicalAddress >= 0x1FC007C0U &&
            physicalAddress < 0x1FC00800U;
    if (!isSiRead && !isPifRead) return;
    auto& item = memoryReadHistory_[memoryReadHistoryNext_];
    item.pc = pc;
    item.instruction = instruction;
    item.virtualAddress = virtualAddress;
    item.physicalAddress = physicalAddress;
    item.baseRegister = baseRegister;
    item.baseValue = baseValue;
    item.targetRegister = targetRegister;
    item.loadedValue = loadedValue;
    // Freeze the nearby instruction/register context at the moment of the
    // SI/PIF read, before later execution overwrites the instruction ring.
    item.instructionContext.fill(0);
    item.instructionContextCount = std::min<std::size_t>(
        MemoryReadSnapshot::kContextInstructionCount, instructionHistorySize_);
    const std::size_t oldest = (instructionHistoryNext_ + kInstructionHistoryCount -
                                instructionHistorySize_) % kInstructionHistoryCount;
    const std::size_t first = instructionHistorySize_ - item.instructionContextCount;
    for (std::size_t i = 0; i < item.instructionContextCount; ++i) {
        const auto& snapshot = instructionHistory_[
            (oldest + first + i) % kInstructionHistoryCount];
        const std::size_t base = i * 14U;
        item.instructionContext[base] = snapshot.pc;
        item.instructionContext[base + 1U] = snapshot.instruction;
        item.instructionContext[base + 2U] = snapshot.t0;
        item.instructionContext[base + 3U] = snapshot.t1;
        item.instructionContext[base + 4U] = snapshot.v0;
        item.instructionContext[base + 5U] = snapshot.v1;
        item.instructionContext[base + 6U] = snapshot.a0;
        item.instructionContext[base + 7U] = snapshot.k0;
        item.instructionContext[base + 8U] = snapshot.k1;
        item.instructionContext[base + 9U] = snapshot.t2;
        item.instructionContext[base + 10U] = snapshot.t8;
        item.instructionContext[base + 11U] = snapshot.sp;
        item.instructionContext[base + 12U] = snapshot.ra;
        item.instructionContext[base + 13U] = snapshot.a1;
    }
    memoryReadHistoryNext_ = (memoryReadHistoryNext_ + 1U) % kMemoryReadHistoryCount;
    if (memoryReadHistorySize_ < kMemoryReadHistoryCount) ++memoryReadHistorySize_;
}
bool MipsCpu::readMemoryRead(std::size_t chronologicalIndex,
                             MemoryReadSnapshot& output) const noexcept {
    if (chronologicalIndex >= memoryReadHistorySize_) return false;
    const std::size_t oldest =
        (memoryReadHistoryNext_ + kMemoryReadHistoryCount - memoryReadHistorySize_) %
        kMemoryReadHistoryCount;
    output = memoryReadHistory_[(oldest + chronologicalIndex) % kMemoryReadHistoryCount];
    return true;
}
bool MipsCpu::readInstruction(std::size_t chronologicalIndex,
                              InstructionSnapshot& output) const noexcept {
    if (chronologicalIndex >= instructionHistorySize_) return false;
    const std::size_t oldest =
        (instructionHistoryNext_ + kInstructionHistoryCount - instructionHistorySize_) %        kInstructionHistoryCount;
    output = instructionHistory_[(oldest + chronologicalIndex) % kInstructionHistoryCount];
    return true;
}
std::size_t MipsCpu::waitLoopInstructionCount() const noexcept {
    return waitLoopTraceSize_;
}
bool MipsCpu::readWaitLoopInstruction(std::size_t index,
                                      InstructionSnapshot& output) const noexcept {
    if (index >= waitLoopTraceSize_) return false;
    output = waitLoopTrace_[index];
    return true;
}
void MipsCpu::recordMemoryWrite(std::uint64_t pc, std::uint32_t instruction,
                                std::uint32_t virtualAddress, std::uint32_t physicalAddress,
                                std::uint32_t observedWord, unsigned baseRegister,
                                unsigned sourceRegister, std::uint64_t baseValue,
                                std::uint64_t sourceValue) noexcept {
    auto& item = memoryWriteHistory_[memoryWriteHistoryNext_];
    item.pc = pc;
    item.instruction = instruction;
    item.virtualAddress = virtualAddress;
    item.physicalAddress = physicalAddress;
    item.observedWord = observedWord;
    item.baseRegister = baseRegister;
    item.sourceRegister = sourceRegister;
    item.baseValue = baseValue;
    item.sourceValue = sourceValue;
    // Preserve the instructions that produced this store before the global
    // instruction ring is overwritten by later execution.
    item.instructionContext.fill(0);
    item.instructionContextCount = std::min<std::size_t>(
        MemoryWriteSnapshot::kContextInstructionCount, instructionHistorySize_);
    const std::size_t oldest = (instructionHistoryNext_ + kInstructionHistoryCount -
                                instructionHistorySize_) % kInstructionHistoryCount;
    const std::size_t first = instructionHistorySize_ - item.instructionContextCount;
    for (std::size_t i = 0; i < item.instructionContextCount; ++i) {
        const auto& snapshot = instructionHistory_[
            (oldest + first + i) % kInstructionHistoryCount];
        const std::size_t base = i * 14U;
        item.instructionContext[base] = snapshot.pc;
        item.instructionContext[base + 1U] = snapshot.instruction;
        item.instructionContext[base + 2U] = snapshot.t0;
        item.instructionContext[base + 3U] = snapshot.t1;
        item.instructionContext[base + 4U] = snapshot.v0;
        item.instructionContext[base + 5U] = snapshot.v1;
        item.instructionContext[base + 6U] = snapshot.a0;
        item.instructionContext[base + 7U] = snapshot.k0;
        item.instructionContext[base + 8U] = snapshot.k1;
        item.instructionContext[base + 9U] = snapshot.t2;
        item.instructionContext[base + 10U] = snapshot.t8;
        item.instructionContext[base + 11U] = snapshot.sp;
        item.instructionContext[base + 12U] = snapshot.ra;
        item.instructionContext[base + 13U] = snapshot.a1;
    }
    const bool isSpRegister =
            (physicalAddress >= Bus::kSpMemAddr &&
             physicalAddress <= Bus::kSpDmaBusy) ||
            physicalAddress == Bus::kSpPc;
    if (isSpRegister) {
        spMemoryWriteHistory_[spMemoryWriteHistoryNext_] = item;
        spMemoryWriteHistoryNext_ =
                (spMemoryWriteHistoryNext_ + 1U) % kSpMemoryWriteHistoryCount;
        if (spMemoryWriteHistorySize_ < kSpMemoryWriteHistoryCount)
            ++spMemoryWriteHistorySize_;
    }
    memoryWriteHistoryNext_ = (memoryWriteHistoryNext_ + 1U) % kMemoryWriteHistoryCount;
    if (memoryWriteHistorySize_ < kMemoryWriteHistoryCount) ++memoryWriteHistorySize_;
}
bool MipsCpu::readMemoryWrite(std::size_t chronologicalIndex,
                              MemoryWriteSnapshot& output) const noexcept {
    if (chronologicalIndex >= memoryWriteHistorySize_) return false;
    const std::size_t oldest =
        (memoryWriteHistoryNext_ + kMemoryWriteHistoryCount - memoryWriteHistorySize_) %
        kMemoryWriteHistoryCount;
    output = memoryWriteHistory_[(oldest + chronologicalIndex) % kMemoryWriteHistoryCount];
    return true;
}

bool MipsCpu::readSpMemoryWrite(std::size_t chronologicalIndex,
                                  MemoryWriteSnapshot& output) const noexcept {
    if (chronologicalIndex >= spMemoryWriteHistorySize_) return false;
    const std::size_t oldest =
        (spMemoryWriteHistoryNext_ + kSpMemoryWriteHistoryCount -
         spMemoryWriteHistorySize_) % kSpMemoryWriteHistoryCount;
    output = spMemoryWriteHistory_[
        (oldest + chronologicalIndex) % kSpMemoryWriteHistoryCount];
    return true;
}

template <typename Memory>
bool MipsCpu::stepMemory(Memory& memory) {
    // Optional diagnostic mode freezes at the first fault. Normal emulation
    // continues through the architectural exception vector and may execute ERET.
    if (haltOnExceptionEnabled_ && haltedOnException_) return false;
    const bool inDelaySlot = pendingBranch_;
    std::uint32_t instructionAddress = static_cast<std::uint32_t>(pc_);
    std::uint32_t currentInstruction = 0;
    bool faultTlbChecked = false;
    int faultTlbProbeIndex = -2;
    std::uint8_t faultTlbAsid = 0;
    std::uint8_t faultTlbResult = 0;
    const auto takeException = [&](ExceptionCode code, std::uint64_t badAddress = 0,
                                    bool tlbRefill = false, unsigned coprocessorNumber = 0) {
        hasLastException_ = true;
        lastExceptionTlbRefill_ = tlbRefill;
        reservationValid_ = false;
        lastExceptionPc_ = pc_;
        lastExceptionPhysicalAddress_ = instructionAddress;
        lastExceptionInstruction_ = currentInstruction;
        lastExceptionCode_ = static_cast<std::uint8_t>(code);
        const bool extendedTlbRefill = tlbRefill && cp0_.supports64BitMode();
        pc_ = cp0_.raiseException(code, pc_, inDelaySlot, badAddress, tlbRefill,
                                   extendedTlbRefill, coprocessorNumber);
        capturingTlbRefillHandler_ = tlbRefill &&
            (pc_ == 0xFFFFFFFF80000000ULL || pc_ == 0xFFFFFFFF80000080ULL ||
             pc_ == 0xFFFFFFFFBFC00200ULL || pc_ == 0xFFFFFFFFBFC00280ULL);
        // Preserve CP0 state at the fault boundary. The guest handler may later
        // modify Cause/EPC/Status and return with ERET; diagnostics must not mix
        // those live values with the older exception PC and instruction.
        lastExceptionCause_ = cp0_.read(Cp0::kCause);
        lastExceptionEpc_ = cp0_.read(Cp0::kEpc);
        lastExceptionStatus_ = cp0_.read(Cp0::kStatus);
        lastExceptionBadVAddr_ = cp0_.read(Cp0::kBadVAddr);
        auto& event = exceptionHistory_[exceptionHistoryNext_];
        event.code = lastExceptionCode_;
        event.pc = lastExceptionPc_;
        event.badAddress = lastExceptionBadVAddr_;
        event.cause = lastExceptionCause_;
        event.epc = lastExceptionEpc_;
        event.status = lastExceptionStatus_;
        event.vector = pc_;
        event.tlbRefill = tlbRefill;
        if constexpr (std::is_same_v<std::remove_cv_t<Memory>, Bus>) {
            event.miSnapshotValid =
                memory.read32(Bus::kMiInterrupt, event.miInterrupt) &&
                memory.read32(Bus::kMiInterruptMask, event.miInterruptMask);
        } else {
            event.miSnapshotValid = false;
            event.miInterrupt = 0;
            event.miInterruptMask = 0;
        }
        exceptionHistoryNext_ = (exceptionHistoryNext_ + 1U) % kExceptionHistoryCount;
        if (exceptionHistorySize_ < kExceptionHistoryCount) ++exceptionHistorySize_;
        // Preserve the first architectural fault separately: timer/MI interrupts
        // may occur later and must not overwrite the original failure evidence.
        if (code != ExceptionCode::Interrupt && !hasFirstNonInterruptException_) {
            hasFirstNonInterruptException_ = true;
            firstFaultPc_ = lastExceptionPc_;
            firstFaultExecuted_ = executed_;
            firstFaultInstruction_ = lastExceptionInstruction_;
            firstFaultPhysicalAddress_ = lastExceptionPhysicalAddress_;
            firstFaultCode_ = lastExceptionCode_;
            firstFaultCause_ = lastExceptionCause_;
            firstFaultEpc_ = lastExceptionEpc_;
            firstFaultBadVAddr_ = lastExceptionBadVAddr_;
            firstFaultEntryHi_ = cp0_.read(Cp0::kEntryHi);
            firstFaultContext_ = cp0_.read(Cp0::kContext);
            firstFaultXContext_ = cp0_.read(Cp0::kXContext);
            firstFaultPageMask_ = cp0_.read(Cp0::kPageMask);
            firstFaultEntryLo0_ = cp0_.read(Cp0::kEntryLo0);
            firstFaultEntryLo1_ = cp0_.read(Cp0::kEntryLo1);
            firstFaultTlbChecked_ = faultTlbChecked;
            firstFaultTlbProbeIndex_ = faultTlbProbeIndex;
            firstFaultTlbAsid_ = faultTlbAsid;
            firstFaultTlbResult_ = faultTlbResult;
            firstFaultRegisters_ = gpr_;
            firstFaultTraceSize_ = std::min<std::size_t>(kFirstFaultTraceCount, instructionHistorySize_);
            const std::size_t historyOldest = (instructionHistoryNext_ + kInstructionHistoryCount -
                                                instructionHistorySize_) % kInstructionHistoryCount;
            const std::size_t historyStart = instructionHistorySize_ - firstFaultTraceSize_;
            for (std::size_t i = 0; i < firstFaultTraceSize_; ++i) {
                firstFaultTrace_[i] = instructionHistory_[
                    (historyOldest + historyStart + i) % kInstructionHistoryCount];
            }
            for (std::size_t i = 0; i < firstFaultTlbEntries_.size(); ++i)
                tlb_.readEntry(i, firstFaultTlbEntries_[i]);
        }
        haltedOnException_ = haltOnExceptionEnabled_ &&
            code != ExceptionCode::Interrupt;
        pendingBranch_ = false;
        pendingBranchTarget_ = 0;
        cp0_.tick();
        return true;
    };
    // VR4300 TLB shutdown is terminal: only a hardware reset restores translation.
    if ((cp0_.read(Cp0::kStatus) & (1ULL << 21U)) != 0ULL) return false;
    // NMI is accepted at an instruction boundary even while EXL/ERL/IE mask normal IRQs.
    if (!inDelaySlot && pendingNmi_) {
        pendingNmi_ = false;
        // NMI is an exception entry: discard any LL/SC reservation just as
        // for synchronous exceptions and maskable interrupts.
        reservationValid_ = false;
        pc_ = cp0_.raiseNmi(pc_);
        return true;
    }
    // MIPS accepts an interrupt only between instructions, never in a branch delay slot.
    if (!inDelaySlot && cp0_.interruptRequested())
        return takeException(ExceptionCode::Interrupt);
    if ((pc_ & 3U) != 0) return takeException(ExceptionCode::AddressLoad, pc_);
    const VirtualAddressInfo pcAddressInfo = classifyVirtualAddress(pc_, cp0_);
    if (pcAddressInfo.kind == VirtualAddressKind::Invalid)
        return takeException(ExceptionCode::AddressLoad, pc_);
    // Direct aliases and privileged high segments are always translated;
    // ordinary user segments retain the core's optional TLB switch.
    if (tlbEnabled_ || pcAddressInfo.forceTlb ||
        pcAddressInfo.kind == VirtualAddressKind::Direct) {
        std::uint32_t translated = 0;
        faultTlbChecked = true;
        faultTlbAsid = static_cast<std::uint8_t>(cp0_.read(Cp0::kEntryHi) & 0xFFU);
        faultTlbProbeIndex = tlb_.probe(pc_, faultTlbAsid, cp0_.supports64BitMode());
        bool multipleTlbMatches = false;
        const auto result = tlb_.translate(pc_, faultTlbAsid, false, translated,
                                           cp0_.supports64BitMode(), &multipleTlbMatches);
        if (multipleTlbMatches) {
            cp0_.setTlbShutdown();
            return false;
        }
        faultTlbResult = static_cast<std::uint8_t>(result);
        if (result == TlbResult::Miss)
            return takeException(ExceptionCode::TlbLoad, pc_, true);
        if (result == TlbResult::Invalid)
            return takeException(ExceptionCode::TlbLoad, pc_);
        if (result == TlbResult::Modified)
            return takeException(ExceptionCode::TlbModification, pc_);
        instructionAddress = translated;
    }
    std::uint32_t instruction = 0;
    if (!memory.read32(instructionAddress, instruction))
        return takeException(ExceptionCode::BusInstruction, pc_);
    currentInstruction = instruction;
    recordInstruction(pc_, instruction);
    const std::uint64_t oldBranchTarget = pendingBranchTarget_;
    const unsigned opcode = instruction >> 26U;
    const unsigned rs = (instruction >> 21U) & 31U;
    const unsigned rt = (instruction >> 16U) & 31U;
    const unsigned rd = (instruction >> 11U) & 31U;
    const unsigned shift = (instruction >> 6U) & 31U;
    const unsigned function = instruction & 63U;
    const std::uint16_t immediate = static_cast<std::uint16_t>(instruction);
    const std::uint64_t a = gpr_[rs];
    const std::uint64_t b = gpr_[rt];
    const std::uint64_t sequentialPc = pc_ + 4U;
    std::uint64_t result = 0;
    unsigned destination = 0;
    bool writeRegister = false;
    bool scheduleBranch = false;
    bool annulDelaySlot = false;
    bool doExceptionReturn = false;
    std::uint64_t branchTarget = sequentialPc + 4U;
    const auto branchRelative = [&]() {
        const auto offset = static_cast<std::int64_t>(static_cast<std::int16_t>(immediate)) * 4;
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(sequentialPc) + offset);
    };
    const auto addOverflow64 = [](std::uint64_t left, std::uint64_t right,
                                   std::uint64_t sum) {
        return ((~(left ^ right) & (left ^ sum)) >> 63U) != 0U;
    };
    const auto subOverflow64 = [](std::uint64_t left, std::uint64_t right,
                                   std::uint64_t difference) {
        return (((left ^ right) & (left ^ difference)) >> 63U) != 0U;
    };
    const auto requiresMips3InstructionMode = [&]() {
        switch (opcode) {
        case 0x18: case 0x19: // DADDI / DADDIU
        case 0x1A: case 0x1B: // LDL / LDR
        case 0x2C: case 0x2D: // SDL / SDR
        case 0x27: // LWU
        case 0x34: case 0x37: // LLD / LD
        case 0x3C: case 0x3F: // SCD / SD
            return true;
        case 0x00:
            switch (function) {
            case 0x14: case 0x16: case 0x17: // DSLLV / DSRLV / DSRAV
            case 0x1C: case 0x1D: case 0x1E: case 0x1F: // DMULT / DMULTU / DDIV / DDIVU
            case 0x2C: case 0x2D: case 0x2E: case 0x2F: // DADD / DADDU / DSUB / DSUBU
            case 0x38: case 0x3A: case 0x3B: // DSLL / DSRL / DSRA
            case 0x3C: case 0x3E: case 0x3F: // DSLL32 / DSRL32 / DSRA32
                return true;
            default:
                return false;
            }
        case 0x10:
            // DMFC0 / DMTC0 transfer a full 64-bit CP0 value to/from a GPR.
            return rs == 0x01U || rs == 0x05U;
        case 0x11:
            // DMFC1 / DMTC1 transfer a full 64-bit FPR value to/from a GPR.
            return rs == 0x01U || rs == 0x05U;
        default:
            return false;
        }
    };
    // COP0 privilege checks have architectural priority over the MIPS III
    // 64-bit-mode availability check. In Supervisor/User mode, DMFC0/DMTC0
    // must raise Coprocessor Unusable rather than Reserved Instruction.
    if (opcode != 0x10U && requiresMips3InstructionMode() &&
        !cp0_.kernelMode() && !cp0_.supports64BitMode())
        return takeException(ExceptionCode::ReservedInstruction);
    switch (opcode) {
    case 0x00:
        // Reserved fields must be zero for fixed/variable shifts and jumps.
        if (((function == 0x00 || function == 0x02 || function == 0x03 ||
              function == 0x38 || function == 0x3A || function == 0x3B ||
              function == 0x3C || function == 0x3E || function == 0x3F) && rs != 0U) ||
            ((function == 0x04 || function == 0x06 || function == 0x07 ||
              function == 0x14 || function == 0x16 || function == 0x17) && shift != 0U) ||
            (function == 0x08 && (rt != 0U || rd != 0U || shift != 0U)) ||
            (function == 0x09 && (rt != 0U || shift != 0U)) ||
            ((function == 0x10 || function == 0x12) &&
             (rs != 0U || rt != 0U || shift != 0U)) ||
            ((function == 0x11 || function == 0x13) &&
             (rt != 0U || rd != 0U || shift != 0U)) ||
            ((function >= 0x18 && function <= 0x1F) &&
             (rd != 0U || shift != 0U)) ||
            (function == 0x0F && (rs != 0U || rt != 0U || rd != 0U)) ||
            ((function == 0x20 || function == 0x21 || function == 0x22 ||
              function == 0x23 || function == 0x24 || function == 0x25 ||
              function == 0x26 || function == 0x27 || function == 0x2A ||
              function == 0x2B || function == 0x2C || function == 0x2D ||
              function == 0x0A || function == 0x0B ||
              function == 0x2E || function == 0x2F) && shift != 0U))
            return takeException(ExceptionCode::ReservedInstruction);
        destination = rd;
        switch (function) {
        case 0x00: result = signExtend32(static_cast<std::uint32_t>(b) << shift); break; // SLL
        case 0x02: result = signExtend32(static_cast<std::uint32_t>(b) >> shift); break; // SRL
        case 0x03: result = signExtend32(static_cast<std::uint32_t>(
            static_cast<std::int32_t>(b) >> shift)); break; // SRA
        case 0x04: result = signExtend32(static_cast<std::uint32_t>(b) <<
            (static_cast<unsigned>(a) & 31U)); break; // SLLV
        case 0x06: result = signExtend32(static_cast<std::uint32_t>(b) >>
            (static_cast<unsigned>(a) & 31U)); break; // SRLV
        case 0x07: result = signExtend32(static_cast<std::uint32_t>(
            static_cast<std::int32_t>(b) >> (static_cast<unsigned>(a) & 31U))); break; // SRAV
        case 0x14: result = b << (static_cast<unsigned>(a) & 63U); break; // DSLLV
        case 0x16: result = b >> (static_cast<unsigned>(a) & 63U); break; // DSRLV
        case 0x17: result = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(b) >> (static_cast<unsigned>(a) & 63U)); break; // DSRAV
        case 0x10: result = hi_; break; // MFHI
        case 0x11: hi_ = a; destination = 0; writeRegister = false; break; // MTHI
        case 0x12: result = lo_; break; // MFLO
        case 0x0C: return takeException(ExceptionCode::Syscall); // SYSCALL
        case 0x0D: return takeException(ExceptionCode::Breakpoint); // BREAK
        case 0x0F: // SYNC: ordering is preserved by the serialized CPU execution loop.
            destination = 0; writeRegister = false; break;
        case 0x0A: // MOVZ: move when rt is zero.
            result = a;
            if (b == 0U) writeRegister = true;
            else destination = 0;
            break;
        case 0x0B: // MOVN: move when rt is nonzero.
            result = a;
            if (b != 0U) writeRegister = true;
            else destination = 0;
            break;
        case 0x13: lo_ = a; destination = 0; writeRegister = false; break; // MTLO
        case 0x18: { // MULT (signed 32-bit operands)
            const auto product = static_cast<std::int64_t>(static_cast<std::int32_t>(a)) *
                                 static_cast<std::int64_t>(static_cast<std::int32_t>(b));
            const auto bits = static_cast<std::uint64_t>(product);
            hi_ = signExtend32(static_cast<std::uint32_t>(bits >> 32U));
            lo_ = signExtend32(static_cast<std::uint32_t>(bits));
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x19: { // MULTU (unsigned 32-bit operands)
            const std::uint64_t product =
                static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) *
                static_cast<std::uint64_t>(static_cast<std::uint32_t>(b));
            hi_ = signExtend32(static_cast<std::uint32_t>(product >> 32U));
            lo_ = signExtend32(static_cast<std::uint32_t>(product));
            writeRegister = false;
            break;
        }
        case 0x1A: { // DIV (signed 32-bit operands)
            const auto dividend = static_cast<std::int32_t>(a);
            const auto divisor = static_cast<std::int32_t>(b);
            std::int32_t quotient = 0;
            std::int32_t remainder = dividend;
            if (divisor == 0) {
                quotient = dividend < 0 ? 1 : -1;
            } else if (dividend == INT32_MIN && divisor == -1) {
                quotient = INT32_MIN;
                remainder = 0;
            } else {
                quotient = dividend / divisor;
                remainder = dividend % divisor;
            }
            lo_ = signExtend32(static_cast<std::uint32_t>(quotient));
            hi_ = signExtend32(static_cast<std::uint32_t>(remainder));
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x1B: { // DIVU (unsigned 32-bit operands)
            const auto dividend = static_cast<std::uint32_t>(a);
            const auto divisor = static_cast<std::uint32_t>(b);
            const std::uint32_t quotient = divisor == 0U ? 0xFFFFFFFFU : dividend / divisor;
            const std::uint32_t remainder = divisor == 0U ? dividend : dividend % divisor;
            lo_ = signExtend32(quotient);
            hi_ = signExtend32(remainder);
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x1C: { // DMULT (signed 64-bit operands)
            const std::uint64_t a0 = static_cast<std::uint32_t>(a);
            const std::uint64_t a1 = a >> 32U;
            const std::uint64_t b0 = static_cast<std::uint32_t>(b);
            const std::uint64_t b1 = b >> 32U;
            const std::uint64_t p00 = a0 * b0;
            const std::uint64_t p01 = a0 * b1;
            const std::uint64_t p10 = a1 * b0;
            const std::uint64_t p11 = a1 * b1;
            const std::uint64_t middle = (p00 >> 32U) +
                static_cast<std::uint32_t>(p01) + static_cast<std::uint32_t>(p10);
            const std::uint64_t low = (middle << 32U) | static_cast<std::uint32_t>(p00);
            std::uint64_t high = p11 + (p01 >> 32U) + (p10 >> 32U) + (middle >> 32U);
            if ((a >> 63U) != 0U) high -= b;
            if ((b >> 63U) != 0U) high -= a;
            hi_ = high;
            lo_ = low;
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x1D: { // DMULTU (unsigned 64-bit operands)
            const std::uint64_t a0 = static_cast<std::uint32_t>(a);
            const std::uint64_t a1 = a >> 32U;
            const std::uint64_t b0 = static_cast<std::uint32_t>(b);
            const std::uint64_t b1 = b >> 32U;
            const std::uint64_t p00 = a0 * b0;
            const std::uint64_t p01 = a0 * b1;
            const std::uint64_t p10 = a1 * b0;
            const std::uint64_t p11 = a1 * b1;
            const std::uint64_t middle = (p00 >> 32U) +
                static_cast<std::uint32_t>(p01) + static_cast<std::uint32_t>(p10);
            lo_ = (middle << 32U) | static_cast<std::uint32_t>(p00);
            hi_ = p11 + (p01 >> 32U) + (p10 >> 32U) + (middle >> 32U);
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x1E: { // DDIV (signed 64-bit operands)
            const auto dividend = static_cast<std::int64_t>(a);
            const auto divisor = static_cast<std::int64_t>(b);
            std::int64_t quotient = 0;
            std::int64_t remainder = dividend;
            if (divisor == 0) {
                quotient = dividend < 0 ? 1 : -1;
            } else if (dividend == INT64_MIN && divisor == -1) {
                quotient = INT64_MIN;
                remainder = 0;
            } else {
                quotient = dividend / divisor;
                remainder = dividend % divisor;
            }
            lo_ = static_cast<std::uint64_t>(quotient);
            hi_ = static_cast<std::uint64_t>(remainder);
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x1F: { // DDIVU (unsigned 64-bit operands)
            const std::uint64_t quotient = b == 0U ? UINT64_MAX : a / b;
            const std::uint64_t remainder = b == 0U ? a : a % b;
            lo_ = quotient;
            hi_ = remainder;
            destination = 0;
            writeRegister = false;
            break;
        }
        case 0x30: // TGE
            if (static_cast<std::int64_t>(a) >= static_cast<std::int64_t>(b))
                return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x31: // TGEU
            if (a >= b) return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x32: // TLT
            if (static_cast<std::int64_t>(a) < static_cast<std::int64_t>(b))
                return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x33: // TLTU
            if (a < b) return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x34: // TEQ
            if (a == b) return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x36: // TNE
            if (a != b) return takeException(ExceptionCode::Trap);
            destination = 0; writeRegister = false; break;
        case 0x38: result = b << shift; break; // DSLL
        case 0x3A: result = b >> shift; break; // DSRL
        case 0x3B: result = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(b) >> shift); break; // DSRA
        case 0x3C: result = b << (shift + 32U); break; // DSLL32
        case 0x3E: result = b >> (shift + 32U); break; // DSRL32
        case 0x3F: result = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(b) >> (shift + 32U)); break; // DSRA32
        case 0x08:            if (inDelaySlot) return takeException(ExceptionCode::ReservedInstruction);
            scheduleBranch = true; branchTarget = a; break;
        case 0x09:
            if (inDelaySlot) return takeException(ExceptionCode::ReservedInstruction);
            destination = rd;
            result = sequentialPc + 4U; writeRegister = true;
            scheduleBranch = true; branchTarget = a; break;
        case 0x20: { // ADD (signed 32-bit, traps on overflow)
            const auto sum = static_cast<std::int64_t>(static_cast<std::int32_t>(a)) +
                             static_cast<std::int64_t>(static_cast<std::int32_t>(b));
            if (sum < INT32_MIN || sum > INT32_MAX)
                return takeException(ExceptionCode::Overflow);
            result = signExtend32(static_cast<std::uint32_t>(sum));
            break;
        }
        case 0x21: result = signExtend32(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b)); break;
        case 0x22: { // SUB (signed 32-bit, traps on overflow)
            const auto difference = static_cast<std::int64_t>(static_cast<std::int32_t>(a)) -
                                    static_cast<std::int64_t>(static_cast<std::int32_t>(b));
            if (difference < INT32_MIN || difference > INT32_MAX)
                return takeException(ExceptionCode::Overflow);
            result = signExtend32(static_cast<std::uint32_t>(difference));
            break;
        }
        case 0x23: result = signExtend32(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b)); break;
        case 0x24: result = a & b; break;
        case 0x25: result = a | b; break;
        case 0x26: result = a ^ b; break;
        case 0x27: result = ~(a | b); break;
        case 0x2A: result = static_cast<std::int64_t>(a) < static_cast<std::int64_t>(b); break;
        case 0x2B: result = a < b; break;
        case 0x2C: { // DADD (signed 64-bit, traps on overflow)
            const std::uint64_t sum = a + b;
            if (addOverflow64(a, b, sum)) return takeException(ExceptionCode::Overflow);
            result = sum;
            break;
        }
        case 0x2D: result = a + b; break; // DADDU
        case 0x2E: { // DSUB (signed 64-bit, traps on overflow)
            const std::uint64_t difference = a - b;
            if (subOverflow64(a, b, difference)) return takeException(ExceptionCode::Overflow);
            result = difference;
            break;
        }
        case 0x2F: result = a - b; break; // DSUBU
        default: return takeException(ExceptionCode::ReservedInstruction);
        }
        writeRegister = writeRegister || (function != 0x08 && function != 0x09);
        break;
    case 0x01: {
        const auto signedA = static_cast<std::int64_t>(a);
        const auto signedImmediate = static_cast<std::int64_t>(
            static_cast<std::int16_t>(immediate));
        const auto unsignedImmediate = static_cast<std::uint64_t>(signedImmediate);
        // Trap-immediate instructions are ordinary ALU operations and are
        // legal in a branch delay slot; only REGIMM branch forms are rejected there.
        switch (rt) {
        case 0x08: // TGEI
            if (signedA >= signedImmediate) return takeException(ExceptionCode::Trap);
            break;
        case 0x09: // TGEIU
            if (a >= unsignedImmediate) return takeException(ExceptionCode::Trap);
            break;
        case 0x0A: // TLTI
            if (signedA < signedImmediate) return takeException(ExceptionCode::Trap);
            break;
        case 0x0B: // TLTIU
            if (a < unsignedImmediate) return takeException(ExceptionCode::Trap);
            break;
        case 0x0C: // TEQI
            if (a == unsignedImmediate) return takeException(ExceptionCode::Trap);
            break;
        case 0x0E: // TNEI
            if (a != unsignedImmediate) return takeException(ExceptionCode::Trap);
            break;
        default: break;
        }
        if (rt == 0x08U || rt == 0x09U || rt == 0x0AU ||
            rt == 0x0BU || rt == 0x0CU || rt == 0x0EU) {
            destination = 0;
            writeRegister = false;
            break;
        }
        if (inDelaySlot) return takeException(ExceptionCode::ReservedInstruction);
        bool take = false;
        switch (rt) {
        case 0x00: take = signedA < 0; break;
        case 0x01: take = signedA >= 0; break;
        case 0x02: take = signedA < 0; annulDelaySlot = !take; break; // BLTZL
        case 0x03: take = signedA >= 0; annulDelaySlot = !take; break; // BGEZL
        case 0x10: take = signedA < 0; destination = 31; result = sequentialPc + 4U; writeRegister = take; break;
        case 0x11: take = signedA >= 0; destination = 31; result = sequentialPc + 4U; writeRegister = take; break;
        case 0x12: // BLTZALL: link and annul the delay slot when not taken.
            take = signedA < 0;
            destination = 31;
            result = sequentialPc + 4U;
            writeRegister = take;
            annulDelaySlot = !take;
            break;
        case 0x13: // BGEZALL: link only when taken; annul the delay slot otherwise.
            take = signedA >= 0;
            destination = 31;
            result = sequentialPc + 4U;
            writeRegister = take;
            annulDelaySlot = !take;
            break;
        default: return takeException(ExceptionCode::ReservedInstruction);
        }
        scheduleBranch = true;
        branchTarget = take ? branchRelative() : sequentialPc + 4U;
        break;
    }
    case 0x02: case 0x03:
        if (inDelaySlot) return takeException(ExceptionCode::ReservedInstruction);
        if (opcode == 0x03) { destination = 31; result = sequentialPc + 4U; writeRegister = true; }
        scheduleBranch = true;
        branchTarget = ((sequentialPc) & 0xFFFFFFFFF0000000ULL) |
                       (static_cast<std::uint64_t>(instruction & 0x03FFFFFFU) << 2U);
        break;
    case 0x04: case 0x05: case 0x06: case 0x07:
    case 0x14: case 0x15: case 0x16: case 0x17:
        if (inDelaySlot) return takeException(ExceptionCode::ReservedInstruction);
        // BLEZ/BGTZ and their likely variants require rt == 0 in the encoding.
        if ((opcode == 0x06 || opcode == 0x07 || opcode == 0x16 || opcode == 0x17) &&
            rt != 0U)
            return takeException(ExceptionCode::ReservedInstruction);
        if (opcode == 0x04 || opcode == 0x05 || opcode == 0x14 || opcode == 0x15) {
            const bool equal = a == b;
            const bool equalBranch = opcode == 0x04 || opcode == 0x14;
            scheduleBranch = equalBranch ? equal : !equal;
        } else if (opcode == 0x06 || opcode == 0x16) {
            scheduleBranch = static_cast<std::int64_t>(a) <= 0;
        } else {
            scheduleBranch = static_cast<std::int64_t>(a) > 0;
        }
        annulDelaySlot = opcode >= 0x14 && !scheduleBranch;
        branchTarget = scheduleBranch ? branchRelative() : sequentialPc + 4U;
        scheduleBranch = !annulDelaySlot; // ordinary branches retain their delay slot
        break;
    // COP1 transfers, branches, arithmetic and word conversions.
    case 0x11:
        if ((cp0_.read(Cp0::kStatus) & Cp0::kStatusCu1) == 0U)
            return takeException(ExceptionCode::CoprocessorUnusable, 0, false, 1U);
        if (rs == 0x00U) { // MFC1: sign-extend the selected FPR word.
            if ((instruction & 0x7FFU) != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            destination = rt;
            result = signExtend32(static_cast<std::uint32_t>(fpr_[rd]));
            writeRegister = true;
        } else if (rs == 0x04U) { // MTC1: transfer the low GPR word to an FPR.
            if ((instruction & 0x7FFU) != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            fpr_[rd] = (fpr_[rd] & 0xFFFFFFFF00000000ULL) |
                       static_cast<std::uint32_t>(gpr_[rt]);
        } else if (rs == 0x01U) { // DMFC1: 64-bit transfer requires FR=1.
            if ((instruction & 0x7FFU) != 0U ||
                (cp0_.read(Cp0::kStatus) & Cp0::kStatusFr) == 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            destination = rt;
            result = fpr_[rd];
            writeRegister = true;
        } else if (rs == 0x05U) { // DMTC1: 64-bit transfer requires FR=1.
            if ((instruction & 0x7FFU) != 0U ||
                (cp0_.read(Cp0::kStatus) & Cp0::kStatusFr) == 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            fpr_[rd] = gpr_[rt];
        } else if (rs == 0x02U) { // CFC1: read FPU control register.
            if ((instruction & 0x7FFU) != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            std::uint32_t controlValue = 0;
            if (rd == 0U) controlValue = 0x00000B00U; // R4300 FIR identification.
            else if (rd == 31U) controlValue = fcr31_;
            else return takeException(ExceptionCode::ReservedInstruction);
            destination = rt;
            result = signExtend32(controlValue);
            writeRegister = true;
        } else if (rs == 0x06U) { // CTC1: write FPU control register.
            if ((instruction & 0x7FFU) != 0U || rd != 31U)
                return takeException(ExceptionCode::ReservedInstruction);
            // VR4300 FCR31 exposes FCC0, Cause, Enable, Flag and RM fields.
            // CTC1 may set or clear the Cause and sticky Flag bits; bits 31:24
            // and the unused condition-code fields are reserved.
            constexpr std::uint32_t kFcr31WritableMask = 0x0083FFFFU;
            fcr31_ = static_cast<std::uint32_t>(gpr_[rt]) &
                     kFcr31WritableMask;
        } else if (rs == 0x08U) { // BC1F/BC1T and likely variants (FCC0).
            if (inDelaySlot || (rt & 0x1CU) != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            const bool condition = (fcr31_ & (1U << 23U)) != 0U;
            const bool branchOnTrue = (rt & 0x01U) != 0U;
            const bool take = condition == branchOnTrue;
            const bool likely = (rt & 0x02U) != 0U;
            scheduleBranch = take;
            branchTarget = take ? branchRelative() : sequentialPc + 4U;
            annulDelaySlot = likely && !take;
            scheduleBranch = !annulDelaySlot;
        } else if (rs == 0x10U || rs == 0x11U || rs == 0x14U ||
                   rs == 0x15U) { // S/D/W/L arithmetic and conversions.
            const bool isWord = rs == 0x14U;
            const bool isLong = rs == 0x15U;
            const bool isDouble = rs == 0x11U;
            const bool fr = (cp0_.read(Cp0::kStatus) & Cp0::kStatusFr) != 0U;
            const unsigned ft = rt;
            const unsigned fs = rd;
            const unsigned fd = shift;
            const unsigned fpFunction = function;
            if ((!fr && ((isDouble && ((fs & 1U) != 0U ||
                                         ((fpFunction <= 0x07U ||
                                           (fpFunction >= 0x30U && fpFunction <= 0x3FU)) &&
                                          (ft & 1U) != 0U))) ||
                         (isLong && (fs & 1U) != 0U) ||
                         ((isWord || !isDouble) &&
                          (fpFunction == 0x21U || fpFunction == 0x25U) &&
                          (fd & 1U) != 0U) ||
                         ((fpFunction >= 0x08U && fpFunction <= 0x0BU) &&
                          (fd & 1U) != 0U) ||
                         (fpFunction == 0x25U && (fd & 1U) != 0U))))
                return takeException(ExceptionCode::ReservedInstruction);
            const auto readSingle = [&](unsigned index) {
                std::uint32_t bits = static_cast<std::uint32_t>(fpr_[index]);
                float value = 0.0F;
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            };
            const auto writeSingle = [&](unsigned index, float value) {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                fpr_[index] = (fpr_[index] & 0xFFFFFFFF00000000ULL) | bits;
            };
            const auto readDouble = [&](unsigned index) {
                std::uint64_t bits = 0;
                if (fr) {
                    bits = fpr_[index];
                } else {
                    bits = (static_cast<std::uint64_t>(
                                static_cast<std::uint32_t>(fpr_[index])) << 32U) |
                           static_cast<std::uint32_t>(fpr_[index + 1U]);
                }
                double value = 0.0;
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            };
            const auto readDoubleBits = [&](unsigned index) -> std::uint64_t {
                if (fr) return fpr_[index];
                return (static_cast<std::uint64_t>(
                            static_cast<std::uint32_t>(fpr_[index])) << 32U) |
                       static_cast<std::uint32_t>(fpr_[index + 1U]);
            };
            const auto readLong = [&](unsigned index) -> std::int64_t {
                const std::uint64_t bits = fr ? fpr_[index] :
                    (static_cast<std::uint64_t>(
                         static_cast<std::uint32_t>(fpr_[index])) << 32U) |
                    static_cast<std::uint32_t>(fpr_[index + 1U]);
                std::int64_t value = 0;
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            };
            const auto writeLong = [&](unsigned index, std::int64_t value) {
                const std::uint64_t bits = static_cast<std::uint64_t>(value);
                if (fr) {
                    fpr_[index] = bits;
                } else {
                    fpr_[index] = (fpr_[index] & 0xFFFFFFFF00000000ULL) |
                                  static_cast<std::uint32_t>(bits >> 32U);
                    fpr_[index + 1U] = (fpr_[index + 1U] & 0xFFFFFFFF00000000ULL) |
                                       static_cast<std::uint32_t>(bits);
                }
            };
            const auto convertLongToIeee = [&](std::int64_t source,
                                                  unsigned precision,
                                                  unsigned exponentBits,
                                                  unsigned bias) {
                const bool negative = source < 0;
                const std::uint64_t magnitude = negative
                    ? static_cast<std::uint64_t>(-(source + 1)) + 1ULL
                    : static_cast<std::uint64_t>(source);
                if (magnitude == 0U)
                    return std::pair<std::uint64_t, bool>{0U, false};
                unsigned exponent = 63U -
                    static_cast<unsigned>(__builtin_clzll(magnitude));
                const unsigned shift = exponent + 1U > precision
                    ? exponent + 1U - precision : 0U;
                // Normalize short integers by shifting their leading one to
                // the implicit-bit position. Only right shifts discard bits.
                std::uint64_t significand = shift == 0U
                    ? magnitude << (precision - exponent - 1U)
                    : magnitude >> shift;
                const std::uint64_t remainder = shift == 0U ? 0U :
                    magnitude & ((1ULL << shift) - 1ULL);
                const bool inexact = remainder != 0U;
                bool increment = false;
                if (inexact) {
                    switch (fcr31_ & 0x03U) {
                    case 0U: {
                        const std::uint64_t halfway = 1ULL << (shift - 1U);
                        increment = remainder > halfway ||
                            (remainder == halfway && (significand & 1ULL) != 0U);
                        break;
                    }
                    case 1U: increment = false; break;
                    case 2U: increment = !negative; break;
                    case 3U: increment = negative; break;
                    }
                }
                if (increment) {
                    ++significand;
                    if (significand == (1ULL << precision)) {
                        significand >>= 1U;
                        ++exponent;
                    }
                }
                const unsigned fractionBits = precision - 1U;
                const std::uint64_t sign = negative
                    ? (1ULL << (fractionBits + exponentBits)) : 0U;
                const std::uint64_t exponentField =
                    static_cast<std::uint64_t>(exponent + bias);
                const std::uint64_t fraction =
                    significand & ((1ULL << fractionBits) - 1ULL);
                return std::pair<std::uint64_t, bool>{
                    sign | (exponentField << fractionBits) | fraction, inexact};
            };
            const auto writeDouble = [&](unsigned index, double value) {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                if (fr) {
                    fpr_[index] = bits;
                } else {
                    fpr_[index] = (fpr_[index] & 0xFFFFFFFF00000000ULL) |
                                  static_cast<std::uint32_t>(bits >> 32U);
                    fpr_[index + 1U] = (fpr_[index + 1U] & 0xFFFFFFFF00000000ULL) |
                                       static_cast<std::uint32_t>(bits);
                }
            };
            if ((isWord || isLong) &&
                (ft != 0U ||
                 (isWord && fpFunction != 0x20U && fpFunction != 0x21U) ||
                 (isLong && fpFunction != 0x20U && fpFunction != 0x21U)))
                return takeException(ExceptionCode::ReservedInstruction);
            // Unary arithmetic and conversion encodings reserve ft as zero.
            // Do not silently execute malformed words as valid COP1 operations.
            const bool unaryOrConversion =
                (fpFunction >= 0x04U && fpFunction <= 0x0FU) ||
                fpFunction == 0x20U || fpFunction == 0x21U ||
                fpFunction == 0x24U || fpFunction == 0x25U;
            if (!isWord && !isLong && unaryOrConversion && ft != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            if (isLong && fpFunction != 0x20U && fpFunction != 0x21U)
                return takeException(ExceptionCode::ReservedInstruction);
            // VR4300 MIPS III long-format COP1 operations are available in
            // 64-bit User/Supervisor modes and in Kernel mode (including
            // 32-bit Kernel mode), but not in 32-bit User/Supervisor mode.
            const bool longFormatOperation = isLong ||
                (fpFunction >= 0x08U && fpFunction <= 0x0BU) ||
                fpFunction == 0x25U;
            if (longFormatOperation && !cp0_.kernelMode() &&
                !cp0_.supports64BitMode())
                return takeException(ExceptionCode::ReservedInstruction);
            // Cause describes the current COP1 operation. VR4300 MOV.fmt is
            // a pure bit-preserving transfer and leaves Cause/Flag unchanged.
            // Sticky Flags are otherwise retained until software clears them via CTC1.
            if (fpFunction != 0x06U)
                fcr31_ &= ~(0x3FU << 12U);
            if (isLong && (fpFunction == 0x20U || fpFunction == 0x21U)) {
                // CVT.S.L / CVT.D.L: signed 64-bit integer in the source FPR.
                const std::int64_t source = readLong(fs);
                if (fpFunction == 0x20U) {
                    const auto converted = convertLongToIeee(source, 24U, 8U, 127U);
                    if (converted.second) {
                        fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((fcr31_ & (1U << 7U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    const std::uint32_t bits =
                        static_cast<std::uint32_t>(converted.first);
                    float value = 0.0F;
                    std::memcpy(&value, &bits, sizeof(value));
                    writeSingle(fd, value);
                } else {
                    const auto converted = convertLongToIeee(source, 53U, 11U, 1023U);
                    if (converted.second) {
                        fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((fcr31_ & (1U << 7U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    double value = 0.0;
                    const std::uint64_t bits = converted.first;
                    std::memcpy(&value, &bits, sizeof(value));
                    writeDouble(fd, value);
                }
            } else if ((isDouble || (!isWord && !isLong)) &&
                       (fpFunction >= 0x08U && fpFunction <= 0x0BU)) {
                // ROUND.L / TRUNC.L / CEIL.L / FLOOR.L convert S or D to signed 64-bit.
                const double source = isDouble ? readDouble(fs) : readSingle(fs);
                double rounded = source;
                switch (fpFunction) {
                case 0x08U: rounded = roundNearestEven(source); break;
                case 0x09U: rounded = std::trunc(source); break;
                case 0x0AU: rounded = std::ceil(source); break;
                case 0x0BU: rounded = std::floor(source); break;
                default: break;
                }
                const long double wide = static_cast<long double>(rounded);
                const bool valid = std::isfinite(rounded) &&
                    wide >= -9223372036854775808.0L &&
                    wide < 9223372036854775808.0L;
                if (!valid) {
                    fcr31_ |= (1U << 16U) | (1U << 6U);
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                    writeLong(fd, std::numeric_limits<std::int64_t>::max());
                } else {
                    if (rounded != source) {
                        fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((fcr31_ & (1U << 7U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    writeLong(fd, static_cast<std::int64_t>(rounded));
                }
            } else if ((isDouble || (!isWord && !isLong)) && fpFunction == 0x25U) {
                // CVT.L.S / CVT.L.D obeys FCR31.RM.
                const double source = isDouble ? readDouble(fs) : readSingle(fs);
                double rounded = source;
                switch (fcr31_ & 0x03U) {
                case 0U: rounded = roundNearestEven(source); break;
                case 1U: rounded = std::trunc(source); break;
                case 2U: rounded = std::ceil(source); break;
                case 3U: rounded = std::floor(source); break;
                }
                const long double wide = static_cast<long double>(rounded);
                const bool valid = std::isfinite(rounded) &&
                    wide >= -9223372036854775808.0L &&
                    wide < 9223372036854775808.0L;
                if (!valid) {
                    fcr31_ |= (1U << 16U) | (1U << 6U);
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                    writeLong(fd, std::numeric_limits<std::int64_t>::max());
                } else {
                    if (rounded != source) {
                        fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((fcr31_ & (1U << 7U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    writeLong(fd, static_cast<std::int64_t>(rounded));
                }
            } else if (isWord && (fpFunction == 0x20U || fpFunction == 0x21U)) {
                // CVT.S.W / CVT.D.W: signed 32-bit integer in the source FPR.
                const auto source = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(fpr_[fs]));
                if (fpFunction == 0x20U) {
                    float converted = static_cast<float>(source);
                    const double exactSource = static_cast<double>(source);
                    const double nearestValue = static_cast<double>(converted);
                    const unsigned roundingMode =
                        static_cast<unsigned>(fcr31_ & 0x3U);
                    // CVT.S.W obeys FCR31.RM. The host cast supplies the
                    // nearest-even candidate; move by one representable
                    // single when a directed rounding mode requires it.
                    if (nearestValue != exactSource) {
                        const bool roundDown =
                            (roundingMode == 1U && source > 0 &&
                             nearestValue > exactSource) ||
                            (roundingMode == 3U && nearestValue > exactSource);
                        const bool roundUp =
                            (roundingMode == 2U && nearestValue < exactSource) ||
                            (roundingMode == 1U &&
                             source < 0 && nearestValue < exactSource);
                        if (roundDown) {
                            converted = std::nextafter(
                                converted, -std::numeric_limits<float>::infinity());
                        } else if (roundUp) {
                            converted = std::nextafter(
                                converted, std::numeric_limits<float>::infinity());
                        }
                    }
                    if (static_cast<double>(converted) != exactSource) {
                        fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((fcr31_ & (1U << 7U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    writeSingle(fd, converted);
                } else {
                    writeDouble(fd, static_cast<double>(source));
                }
            } else if (isDouble && fpFunction == 0x20U) {
                // CVT.S.D: detect overflow, underflow and inexact conversion.
                const double source = readDouble(fs);
                float converted = static_cast<float>(source);
                const bool finiteSource = std::isfinite(source);
                const bool overflow = finiteSource &&
                    std::fabs(source) > static_cast<double>(
                        std::numeric_limits<float>::max());
                const unsigned roundingMode =
                    static_cast<unsigned>(fcr31_ & 0x3U);
                // The host conversion supplies a nearest-even candidate.
                // Apply the R4300 FCR31 directed mode using the adjacent
                // representable single when nearest-even is on the wrong side.
                if (finiteSource && static_cast<double>(converted) != source) {
                    const double nearestValue = static_cast<double>(converted);
                    const bool roundDown =
                        (roundingMode == 1U && source > 0.0 &&
                         nearestValue > source) ||
                        (roundingMode == 3U && nearestValue > source);
                    const bool roundUp =
                        (roundingMode == 1U && source < 0.0 &&
                         nearestValue < source) ||
                        (roundingMode == 2U && nearestValue < source);
                    if (roundDown) {
                        converted = std::nextafter(
                            converted, -std::numeric_limits<float>::infinity());
                    } else if (roundUp) {
                        converted = std::nextafter(
                            converted, std::numeric_limits<float>::infinity());
                    }
                }
                const bool inexact = finiteSource &&
                    static_cast<double>(converted) != source;
                const bool underflow = inexact &&
                    (converted == 0.0F ||
                     std::fabs(converted) < std::numeric_limits<float>::min());
                if (overflow) {
                    fcr31_ |= (1U << 14U) | (1U << 4U);
                }
                if (underflow) {
                    fcr31_ |= (1U << 13U) | (1U << 3U);
                }
                if (inexact) {
                    fcr31_ |= (1U << 12U) | (1U << 2U);
                }
                if ((overflow && (fcr31_ & (1U << 9U)) != 0U) ||
                    (underflow && (fcr31_ & (1U << 8U)) != 0U) ||
                    (inexact && (fcr31_ & (1U << 7U)) != 0U))
                    return takeException(ExceptionCode::FloatingPoint);
                writeSingle(fd, converted);
            } else if (!isDouble && !isWord && !isLong &&
                       fpFunction == 0x21U) {
                // CVT.D.S is valid only with S-format input, not W-format.
                writeDouble(fd, static_cast<double>(readSingle(fs)));
            } else if (isDouble && fpFunction >= 0x0CU && fpFunction <= 0x0FU) {
                // ROUND.W.D / TRUNC.W.D / CEIL.W.D / FLOOR.W.D.
                const double source = readDouble(fs);
                double rounded = source;
                switch (fpFunction) {
                case 0x0C: rounded = roundNearestEven(source); break;
                case 0x0D: rounded = std::trunc(source); break;
                case 0x0E: rounded = std::ceil(source); break;
                case 0x0F: rounded = std::floor(source); break;
                default: break;
                }
                const bool valid = std::isfinite(rounded) &&
                    rounded >= static_cast<double>(INT32_MIN) &&
                    rounded <= static_cast<double>(INT32_MAX);
                if (!valid) {
                    fcr31_ |= (1U << 16U) | (1U << 6U);
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                } else if (rounded != source) {
                    fcr31_ |= (1U << 12U) | (1U << 2U);
                    if ((fcr31_ & (1U << 7U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                }
                const std::int32_t converted = valid
                    ? static_cast<std::int32_t>(rounded)
                    : static_cast<std::int32_t>(0x80000000U);
                fpr_[fd] = (fpr_[fd] & 0xFFFFFFFF00000000ULL) |
                           static_cast<std::uint32_t>(converted);
            } else if (!isDouble && fpFunction >= 0x0CU && fpFunction <= 0x0FU) {
                // ROUND.W.S / TRUNC.W.S / CEIL.W.S / FLOOR.W.S.
                const float source = readSingle(fs);
                float rounded = source;
                switch (fpFunction) {
                case 0x0C: rounded = roundNearestEven(source); break;
                case 0x0D: rounded = std::trunc(source); break;
                case 0x0E: rounded = std::ceil(source); break;
                case 0x0F: rounded = std::floor(source); break;
                default: break;
                }
                const bool valid = std::isfinite(rounded) &&
                    static_cast<double>(rounded) >= static_cast<double>(INT32_MIN) &&
                    static_cast<double>(rounded) <= static_cast<double>(INT32_MAX);
                if (!valid) {
                    fcr31_ |= (1U << 16U) | (1U << 6U);
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                } else if (rounded != source) {
                    fcr31_ |= (1U << 12U) | (1U << 2U);
                    if ((fcr31_ & (1U << 7U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                }
                const std::int32_t converted = valid
                    ? static_cast<std::int32_t>(rounded)
                    : static_cast<std::int32_t>(0x80000000U);
                fpr_[fd] = (fpr_[fd] & 0xFFFFFFFF00000000ULL) |
                           static_cast<std::uint32_t>(converted);
            } else if (fpFunction == 0x24U) {
                // CVT.W.S / CVT.W.D uses the FCR31 rounding mode.
                const double source = isDouble ? readDouble(fs) : readSingle(fs);
                double rounded = source;
                switch (fcr31_ & 0x03U) {
                case 0: rounded = roundNearestEven(source); break;
                case 1: rounded = std::trunc(source); break;
                case 2: rounded = std::ceil(source); break;
                case 3: rounded = std::floor(source); break;
                }
                const bool valid = std::isfinite(rounded) &&
                    rounded >= static_cast<double>(INT32_MIN) &&
                    rounded <= static_cast<double>(INT32_MAX);
                if (!valid) {
                    fcr31_ |= (1U << 16U) | (1U << 6U);
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                } else if (rounded != source) {
                    fcr31_ |= (1U << 12U) | (1U << 2U);
                    if ((fcr31_ & (1U << 7U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                }
                const std::int32_t converted = valid
                    ? static_cast<std::int32_t>(rounded)
                    : static_cast<std::int32_t>(0x80000000U);
                fpr_[fd] = (fpr_[fd] & 0xFFFFFFFF00000000ULL) |
                           static_cast<std::uint32_t>(converted);
            } else if (fpFunction >= 0x30U && fpFunction <= 0x3FU) {
                const std::uint32_t leftSingleBits = static_cast<std::uint32_t>(fpr_[fs]);
                const std::uint32_t rightSingleBits = static_cast<std::uint32_t>(fpr_[ft]);
                const std::uint64_t leftDoubleBits = readDoubleBits(fs);
                const std::uint64_t rightDoubleBits = readDoubleBits(ft);
                const bool signalingNaN = isDouble
                    ? (isSignalingNaN64(leftDoubleBits) || isSignalingNaN64(rightDoubleBits))
                    : (isSignalingNaN32(leftSingleBits) || isSignalingNaN32(rightSingleBits));
                const bool unordered = isDouble
                    ? (std::isnan(readDouble(fs)) || std::isnan(readDouble(ft)))
                    : (std::isnan(readSingle(fs)) || std::isnan(readSingle(ft)));
                const double left = isDouble ? readDouble(fs) : readSingle(fs);
                const double right = isDouble ? readDouble(ft) : readSingle(ft);
                const bool equal = !unordered && left == right;
                const bool less = !unordered && left < right;
                const unsigned predicate = fpFunction & 0x07U;
                const bool condition = (unordered && (predicate & 0x01U) != 0U) ||
                    (equal && (predicate & 0x02U) != 0U) ||
                    (less && (predicate & 0x04U) != 0U);
                if (signalingNaN || (unordered && (fpFunction & 0x08U) != 0U)) {
                    // Signaling NaNs always raise Invalid; signaling predicates
                    // also raise Invalid for quiet NaNs. Quiet predicates accept QNaN.
                    fcr31_ |= (1U << 16U);
                    fcr31_ |= (1U << 6U);
                    // Invalid-operation enable is FCR31 bit 11. Record the FPU
                    // state, then take the CPU Floating Point exception before
                    // changing FCC0 or completing this instruction.
                    if ((fcr31_ & (1U << 11U)) != 0U)
                        return takeException(ExceptionCode::FloatingPoint);
                }
                fcr31_ = condition ? (fcr31_ | (1U << 23U))
                                   : (fcr31_ & ~(1U << 23U));
            } else {
                if (isDouble) {
                    const double left = readDouble(fs);
                    const double right = readDouble(ft);
                    // The VR4300 raises Unimplemented Operation (E) for QNaN
                    // or denormal operands in computational instructions.
                    // This exception is unconditional and leaves fd unchanged.
                    if (fpFunction <= 0x04U &&
                        (isQuietNaN64(readDoubleBits(fs)) ||
                         (fpFunction <= 0x03U && isQuietNaN64(readDoubleBits(ft))) ||
                         isDenormal64(readDoubleBits(fs)) ||
                         (fpFunction <= 0x03U && isDenormal64(readDoubleBits(ft))))) {
                        fcr31_ |= (1U << 17U);
                        return takeException(ExceptionCode::FloatingPoint);
                    }
                    // Detect IEEE Invalid arithmetic before committing the result.
                    // This covers indeterminate infinities and zero/infinity forms.
                    const bool invalidAdd = fpFunction == 0x00U &&
                        std::isinf(left) && std::isinf(right) &&
                        std::signbit(left) != std::signbit(right);
                    const bool invalidSub = fpFunction == 0x01U &&
                        std::isinf(left) && std::isinf(right) &&
                        std::signbit(left) == std::signbit(right);
                    const bool invalidMul = fpFunction == 0x02U &&
                        ((left == 0.0 && std::isinf(right)) ||
                         (right == 0.0 && std::isinf(left)));
                    const bool invalidDiv = fpFunction == 0x03U &&
                        ((left == 0.0 && right == 0.0) ||
                         (std::isinf(left) && std::isinf(right)));
                    const bool invalidSqrt = fpFunction == 0x04U && left < 0.0;
                    const bool signalingNaN = fpFunction <= 0x04U &&
                        (isSignalingNaN64(readDoubleBits(fs)) ||
                         (fpFunction <= 0x03U && isSignalingNaN64(readDoubleBits(ft))));
                    if (invalidAdd || invalidSub || invalidMul || invalidDiv ||
                        invalidSqrt || signalingNaN) {
                        fcr31_ |= (1U << 16U) | (1U << 6U);
                        if ((fcr31_ & (1U << 11U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    // Division by zero is raised only for a finite, nonzero
                    // numerator and a zero denominator (IEEE-754 semantics).
                    if (fpFunction == 0x03U && std::isfinite(left) &&
                        left != 0.0 && right == 0.0) {
                        fcr31_ |= (1U << 15U) | (1U << 5U);
                        if ((fcr31_ & (1U << 10U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    double value = 0.0;
                    switch (fpFunction) {
                    case 0x00: value = left + right; break;
                    case 0x01: value = left - right; break;
                    case 0x02: value = left * right; break;
                    case 0x03: value = left / right; break;
                    case 0x04: value = std::sqrt(left); break;
                    case 0x05: value = std::fabs(left); break;
                    case 0x06: value = left; break;
                    case 0x07: value = -left; break;
                    default: return takeException(ExceptionCode::ReservedInstruction);
                    }
                    // SQRT.D can be inexact even for a finite, nonnegative
                    // operand. Correct the nearest host result for directed RM
                    // and update the architectural Inexact Cause/Flag.
                    if (fpFunction == 0x04U && std::isfinite(left) && left >= 0.0) {
                        const double residual = std::fma(value, value, -left);
                        if (residual != 0.0) {
                            const unsigned roundingMode = fcr31_ & 0x03U;
                            // residual = roundedRoot^2 - radicand:
                            // positive means the candidate is above the exact root.
                            if (((roundingMode == 1U || roundingMode == 3U) &&
                                 residual > 0.0) ||
                                (roundingMode == 2U && residual < 0.0)) {
                                value = std::nextafter(
                                    value, residual > 0.0
                                        ? -std::numeric_limits<double>::infinity()
                                        : std::numeric_limits<double>::infinity());
                            }
                            fcr31_ |= (1U << 12U) | (1U << 2U);
                            if ((fcr31_ & (1U << 7U)) != 0U)
                                return takeException(ExceptionCode::FloatingPoint);
                        }
                    }
                    // A finite-input arithmetic operation that produces infinity
                    // has overflowed the destination format. Record the IEEE
                    // Cause/Flag bits and trap before committing the FPR result
                    // when the corresponding FCR31 enable is set.
                    if (fpFunction <= 0x03U && std::isfinite(left) &&
                        std::isfinite(right)) {
                        const bool overflow = std::isinf(value) &&
                            !(fpFunction == 0x03U && right == 0.0);
                        bool inexact = overflow;
                        if (!overflow && std::isfinite(value)) {
                            long double residual = 0.0L;
                            if (fpFunction == 0x00U || fpFunction == 0x01U) {
                                // Extended precision preserves the exact residual
                                // at the normal/subnormal boundary; TwoSum's
                                // intermediate double operations can underflow.
                                const long double exactLeft =
                                    static_cast<long double>(left);
                                const long double exactRight =
                                    static_cast<long double>(right);
                                const long double exactResult =
                                    static_cast<long double>(value);
                                residual = fpFunction == 0x00U
                                    ? exactLeft + exactRight - exactResult
                                    : exactLeft - exactRight - exactResult;
                                // ADD.D and SUB.D obey FCR31's rounding mode.
                                // TwoSum gives the exact residual sign, allowing
                                // a single-ULP correction from the nearest result.
                                const unsigned roundingMode = fcr31_ & 0x03U;
                                // Exact cancellation has a rounding-mode-dependent
                                // zero sign: roundTowardNegative produces -0.0.
                                if (value == 0.0 && left != 0.0 &&
                                    (fpFunction == 0x00U
                                        ? exactLeft == -exactRight
                                        : exactLeft == exactRight)) {
                                    value = roundingMode == 3U ? -0.0 : 0.0;
                                }
                                if (residual != 0.0) {
                                    bool stepAway = false;
                                    double direction = 0.0;
                                    if (roundingMode == 1U) { // toward zero
                                        stepAway = (value > 0.0 && residual < 0.0) ||
                                                   (value < 0.0 && residual > 0.0);
                                        direction = value > 0.0
                                            ? -std::numeric_limits<double>::infinity()
                                            : std::numeric_limits<double>::infinity();
                                    } else if (roundingMode == 2U && residual > 0.0) {
                                        stepAway = true;
                                        direction = std::numeric_limits<double>::infinity();
                                    } else if (roundingMode == 3U && residual < 0.0) {
                                        stepAway = true;
                                        direction = -std::numeric_limits<double>::infinity();
                                    }
                                    if (stepAway)
                                        value = std::nextafter(value, direction);
                                }
                                // The extended host type may not have enough
                                // significand bits to retain a tiny operand when
                                // subtracting values near the normal boundary.
                                // Recover the exact residual when left - result
                                // is representable, then compare it with right.
                                const double recoveredResidual =
                                    std::fma(1.0, left, -value);
                                const bool exactByFma = fpFunction == 0x00U
                                    ? recoveredResidual == -right
                                    : recoveredResidual == right;
                                inexact = residual != 0.0 && !exactByFma;
                            } else if (fpFunction == 0x02U &&
                                       std::fabs(value) < std::numeric_limits<double>::min()) {
                                // The exact product residual may be smaller than
                                // the least subnormal and therefore round to zero
                                // inside FMA. Inspect the integer significands.
                                inexact = !isExactProduct(left, right, value);
                            } else if (fpFunction == 0x02U) {
                                residual = std::fma(left, right, -value);
                                inexact = residual != 0.0;
                            } else if (right != 0.0 &&
                                       std::fabs(value) < std::numeric_limits<double>::min()) {
                                // The quotient residual can be below the
                                // representable range; compare value * divisor
                                // with the dividend using exact significands.
                                inexact = !isExactProduct(value, right, left);
                            } else if (right != 0.0) {
                                residual = std::fma(-value, right, left);
                                inexact = residual != 0.0;
                            }
                        }
                        const bool underflow = inexact &&
                            (value == 0.0 ||
                             std::fabs(value) < std::numeric_limits<double>::min());
                        if (overflow)
                            fcr31_ |= (1U << 14U) | (1U << 4U);
                        if (underflow)
                            fcr31_ |= (1U << 13U) | (1U << 3U);
                        if (inexact)
                            fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((overflow && (fcr31_ & (1U << 9U)) != 0U) ||
                            (underflow && (fcr31_ & (1U << 8U)) != 0U) ||
                            (inexact && (fcr31_ & (1U << 7U)) != 0U))
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    writeDouble(fd, value);
                } else {
                    const float left = readSingle(fs);
                    const float right = readSingle(ft);
                    // Match the VR4300's unconditional Unimplemented Operation
                    // for QNaN and denormal computational operands.
                    const std::uint32_t leftBits = static_cast<std::uint32_t>(fpr_[fs]);
                    const std::uint32_t rightBits = static_cast<std::uint32_t>(fpr_[ft]);
                    if (fpFunction <= 0x04U &&
                        (isQuietNaN32(leftBits) ||
                         (fpFunction <= 0x03U && isQuietNaN32(rightBits)) ||
                         isDenormal32(leftBits) ||
                         (fpFunction <= 0x03U && isDenormal32(rightBits)))) {
                        fcr31_ |= (1U << 17U);
                        return takeException(ExceptionCode::FloatingPoint);
                    }
                    // Match the double path for all Invalid arithmetic forms.
                    const bool invalidAdd = fpFunction == 0x00U &&
                        std::isinf(left) && std::isinf(right) &&
                        std::signbit(left) != std::signbit(right);
                    const bool invalidSub = fpFunction == 0x01U &&
                        std::isinf(left) && std::isinf(right) &&
                        std::signbit(left) == std::signbit(right);
                    const bool invalidMul = fpFunction == 0x02U &&
                        ((left == 0.0F && std::isinf(right)) ||
                         (right == 0.0F && std::isinf(left)));
                    const bool invalidDiv = fpFunction == 0x03U &&
                        ((left == 0.0F && right == 0.0F) ||
                         (std::isinf(left) && std::isinf(right)));
                    const bool invalidSqrt = fpFunction == 0x04U && left < 0.0F;
                    const bool signalingNaN = fpFunction <= 0x04U &&
                        (isSignalingNaN32(static_cast<std::uint32_t>(fpr_[fs])) ||
                         (fpFunction <= 0x03U &&
                          isSignalingNaN32(static_cast<std::uint32_t>(fpr_[ft]))));
                    if (invalidAdd || invalidSub || invalidMul || invalidDiv ||
                        invalidSqrt || signalingNaN) {
                        fcr31_ |= (1U << 16U) | (1U << 6U);
                        if ((fcr31_ & (1U << 11U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    // Match the double-precision divide-by-zero handling.
                    if (fpFunction == 0x03U && std::isfinite(left) &&
                        left != 0.0F && right == 0.0F) {
                        fcr31_ |= (1U << 15U) | (1U << 5U);
                        if ((fcr31_ & (1U << 10U)) != 0U)
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    float value = 0.0F;
                    switch (fpFunction) {
                    case 0x00: value = left + right; break;
                    case 0x01: value = left - right; break;
                    case 0x02: value = left * right; break;
                    case 0x03: value = left / right; break;
                    case 0x04: value = std::sqrt(left); break;
                    case 0x05: value = std::fabs(left); break;
                    case 0x06: value = left; break;
                    case 0x07: value = -left; break;
                    default: return takeException(ExceptionCode::ReservedInstruction);
                    }
                    // SQRT.S also signals Inexact for irrational results.
                    // The product of two single values is exact in double.
                    if (fpFunction == 0x04U && std::isfinite(left) && left >= 0.0F) {
                        const double residual =
                            static_cast<double>(left) -
                            static_cast<double>(value) * static_cast<double>(value);
                        if (residual != 0.0) {
                            const unsigned roundingMode = fcr31_ & 0x03U;
                            if ((roundingMode == 2U && residual > 0.0) ||
                                ((roundingMode == 1U || roundingMode == 3U) &&
                                 residual < 0.0)) {
                                value = std::nextafter(
                                    value, residual > 0.0
                                        ? std::numeric_limits<float>::infinity()
                                        : -std::numeric_limits<float>::infinity());
                            }
                            fcr31_ |= (1U << 12U) | (1U << 2U);
                            if ((fcr31_ & (1U << 7U)) != 0U)
                                return takeException(ExceptionCode::FloatingPoint);
                        }
                    }
                    // Match the double path: finite operands producing an
                    // infinite arithmetic result signal destination overflow.
                    if (fpFunction <= 0x03U && std::isfinite(left) &&
                        std::isfinite(right)) {
                        // Float operands are exactly representable as double, and
                        // their add/subtract/multiply intermediates fit in double.
                        // Use that wider result to detect rounding in the R4300
                        // single-precision destination without relying on host fenv.
                        double exact = 0.0;
                        switch (fpFunction) {
                        case 0x00: exact = static_cast<double>(left) + static_cast<double>(right); break;
                        case 0x01: exact = static_cast<double>(left) - static_cast<double>(right); break;
                        case 0x02: exact = static_cast<double>(left) * static_cast<double>(right); break;
                        case 0x03: exact = static_cast<double>(left) / static_cast<double>(right); break;
                        default: break;
                        }
                        const bool overflow = std::isinf(value) &&
                            !(fpFunction == 0x03U && right == 0.0F);
                        const unsigned roundingMode = fcr31_ & 0x03U;
                        const bool positive = exact > 0.0;
                        if (overflow) {
                            // Directed rounding returns the largest finite value
                            // when the requested direction points into the range.
                            const bool roundToFinite =
                                roundingMode == 1U ||
                                (positive && roundingMode == 3U) ||
                                (!positive && roundingMode == 2U);
                            if (roundToFinite) {
                                value = std::copysign(
                                    std::numeric_limits<float>::max(),
                                    positive ? 1.0F : -1.0F);
                            }
                        }
                        double residual = exact - static_cast<double>(value);
                        if (fpFunction == 0x03U && right != 0.0F &&
                            std::isfinite(value)) {
                            // fma avoids intermediate rounding in dividend -
                            // roundedQuotient * divisor; correct for divisor sign.
                            residual = std::fma(-static_cast<double>(value),
                                                static_cast<double>(right),
                                                static_cast<double>(left));
                            if (std::signbit(right))
                                residual = -residual;
                        }
                        // Invalid operations and divide-by-zero can produce a NaN residual;
                        // that unordered residual must not be mistaken for Inexact.
                        const bool inexact = overflow ||
                            (std::isfinite(residual) && residual != 0.0);
                        if (!overflow && residual != 0.0) {
                            if ((fpFunction == 0x00U || fpFunction == 0x01U) &&
                                value == 0.0F && left != 0.0F &&
                                static_cast<double>(left) ==
                                    -(fpFunction == 0x00U
                                        ? static_cast<double>(right)
                                        : -static_cast<double>(right))) {
                                value = roundingMode == 3U ? -0.0F : 0.0F;
                            }
                            bool stepAway = false;
                            float direction = 0.0F;
                            if (roundingMode == 1U) {
                                stepAway = (value > 0.0F && residual < 0.0) ||
                                           (value < 0.0F && residual > 0.0);
                                direction = value > 0.0F
                                    ? -std::numeric_limits<float>::infinity()
                                    : std::numeric_limits<float>::infinity();
                            } else if (roundingMode == 2U && residual > 0.0) {
                                stepAway = true;
                                direction = std::numeric_limits<float>::infinity();
                            } else if (roundingMode == 3U && residual < 0.0) {
                                stepAway = true;
                                direction = -std::numeric_limits<float>::infinity();
                            }
                            if (stepAway)
                                value = std::nextafter(value, direction);
                        }
                        const bool underflow = inexact &&
                            (value == 0.0F ||
                             std::fabs(value) < std::numeric_limits<float>::min());
                        if (overflow)
                            fcr31_ |= (1U << 14U) | (1U << 4U);
                        if (underflow)
                            fcr31_ |= (1U << 13U) | (1U << 3U);
                        if (inexact)
                            fcr31_ |= (1U << 12U) | (1U << 2U);
                        if ((overflow && (fcr31_ & (1U << 9U)) != 0U) ||
                            (underflow && (fcr31_ & (1U << 8U)) != 0U) ||
                            (inexact && (fcr31_ & (1U << 7U)) != 0U))
                            return takeException(ExceptionCode::FloatingPoint);
                    }
                    writeSingle(fd, value);
                }
            }
        } else {
            return takeException(ExceptionCode::ReservedInstruction);
        }
        break;
    // COP0: MFC0, MTC0 and ERET (register select 0 only).
    case 0x10:
        // CP0 register transfers and TLB maintenance are ordinary instructions
        // and may occupy a branch delay slot. ERET is handled separately below
        // because it changes control flow.
        if (!cp0_.kernelMode())
            return takeException(ExceptionCode::CoprocessorUnusable);
        if (rs == 0x00) { // MFC0, select 0 only
            if ((instruction & 0x7FFU) != 0)
                return takeException(ExceptionCode::ReservedInstruction);
            destination = rt;
            result = signExtend32(static_cast<std::uint32_t>(cp0_.read(rd)));
            writeRegister = true;
        } else if (rs == 0x01) { // DMFC0, 64-bit transfer, select 0 only
            if ((instruction & 0x7FFU) != 0)
                return takeException(ExceptionCode::ReservedInstruction);
            destination = rt;
            result = cp0_.read(rd);
            writeRegister = true;
        } else if (rs == 0x04) { // MTC0, select 0 only
            if ((instruction & 0x7FFU) != 0 || !cp0_.write(rd, gpr_[rt]))
                return takeException(ExceptionCode::ReservedInstruction);
            if (rd == Cp0::kIndex || rd == Cp0::kEntryLo0 ||
                rd == Cp0::kEntryLo1 || rd == Cp0::kPageMask ||
                rd == Cp0::kWired || rd == Cp0::kEntryHi)
                recordCp0Write(rd, rt, gpr_[rt]);
        } else if (rs == 0x05) { // DMTC0, 64-bit transfer, select 0 only
            if ((instruction & 0x7FFU) != 0 || !cp0_.write(rd, gpr_[rt]))
                return takeException(ExceptionCode::ReservedInstruction);
            if (rd == Cp0::kIndex || rd == Cp0::kEntryLo0 ||
                rd == Cp0::kEntryLo1 || rd == Cp0::kPageMask ||
                rd == Cp0::kWired || rd == Cp0::kEntryHi)
                recordCp0Write(rd, rt, gpr_[rt]);
        } else if (rs == 0x10) { // COP0 privileged operations
            // ERET/TLB operations use only the CO function field; bits 25:6 are reserved.
            if ((instruction & 0x001FFFC0U) != 0U)
                return takeException(ExceptionCode::ReservedInstruction);
            if (function == 0x18) { // ERET
                if (inDelaySlot)
                    return takeException(ExceptionCode::ReservedInstruction);
                // ERET clears the architectural LLbit on either ERL or EXL return.
                reservationValid_ = false;
                doExceptionReturn = true;
            } else if (function == 0x08) { // TLBP
                bool multipleMatches = false;
                const int found = tlb_.probe(cp0_.read(Cp0::kEntryHi),
                    static_cast<std::uint8_t>(cp0_.read(Cp0::kEntryHi) & 0xFFU),
                    cp0_.supports64BitMode(), &multipleMatches);
                // The VR4300 raises the hardware-owned TLB shutdown flag when
                // a probe detects more than one matching translation.
                if (multipleMatches) cp0_.setTlbShutdown();
                cp0_.write(Cp0::kIndex, found < 0 ? 0x80000000ULL : static_cast<std::uint64_t>(found));
                recordTlbOperation(1U, found < 0 ? 0xFFFFFFFFULL : static_cast<std::uint64_t>(found));
            } else if (function == 0x01) { // TLBR
                TlbEntryData entry{};
                const auto index = static_cast<std::size_t>(cp0_.read(Cp0::kIndex) & 0x1FU);
                if (!tlb_.readEntry(index, entry)) return takeException(ExceptionCode::ReservedInstruction);
                const std::uint64_t evenLo = (static_cast<std::uint64_t>(entry.evenPfn) << 6U) | (static_cast<std::uint64_t>(entry.evenCache) << 3U) |
                    (entry.evenDirty ? 4ULL : 0ULL) | (entry.evenValid ? 2ULL : 0ULL) |
                    (entry.evenGlobal ? 1ULL : 0ULL);
                const std::uint64_t oddLo = (static_cast<std::uint64_t>(entry.oddPfn) << 6U) | (static_cast<std::uint64_t>(entry.oddCache) << 3U) |
                    (entry.oddDirty ? 4ULL : 0ULL) | (entry.oddValid ? 2ULL : 0ULL) |
                    (entry.oddGlobal ? 1ULL : 0ULL);
                cp0_.write(Cp0::kEntryHi, entry.virtualPairBase | entry.asid);
                cp0_.write(Cp0::kPageMask, entry.pageMask);
                cp0_.write(Cp0::kEntryLo0, evenLo);
                cp0_.write(Cp0::kEntryLo1, oddLo);
                recordTlbOperation(2U, index);
            } else if (function == 0x02 || function == 0x06) { // TLBWI / TLBWR
                const std::uint64_t entryHi = cp0_.read(Cp0::kEntryHi);
                const std::uint64_t evenLo = cp0_.read(Cp0::kEntryLo0);
                const std::uint64_t oddLo = cp0_.read(Cp0::kEntryLo1);
                const std::size_t index = static_cast<std::size_t>(
                    (function == 0x02 ? cp0_.read(Cp0::kIndex) : cp0_.read(Cp0::kRandom)) & 0x1FU);
                if (!tlb_.writeEntryWithGlobalBits(index, entryHi,
                    static_cast<std::uint8_t>(entryHi & 0xFFU),
                    static_cast<std::uint32_t>((evenLo >> 6U) & 0xFFFFFU),
                    static_cast<std::uint32_t>((oddLo >> 6U) & 0xFFFFFU),
                    (evenLo & 2ULL) != 0, (oddLo & 2ULL) != 0,
                    (evenLo & 4ULL) != 0, (oddLo & 4ULL) != 0,
                    (evenLo & 1ULL) != 0, (oddLo & 1ULL) != 0,
                    static_cast<std::uint32_t>(cp0_.read(Cp0::kPageMask)),
                    cp0_.supports64BitMode(),
                    static_cast<std::uint8_t>((evenLo >> 3U) & 0x07U),
                    static_cast<std::uint8_t>((oddLo >> 3U) & 0x07U)))
                    return takeException(ExceptionCode::ReservedInstruction);
                recordTlbOperation(function == 0x02 ? 3U : 4U, index);
            } else return takeException(ExceptionCode::ReservedInstruction);
        } else return takeException(ExceptionCode::ReservedInstruction);
        break;
    case 0x08: { // ADDI (signed 32-bit, traps on overflow)
        const auto sum = static_cast<std::int64_t>(static_cast<std::int32_t>(a)) +
                         static_cast<std::int64_t>(static_cast<std::int16_t>(immediate));
        if (sum < INT32_MIN || sum > INT32_MAX)
            return takeException(ExceptionCode::Overflow);
        destination = rt;
        result = signExtend32(static_cast<std::uint32_t>(sum));
        writeRegister = true;
        break;
    }
    case 0x09:
        destination = rt;
        result = signExtend32(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(signExtend16(immediate)));
        writeRegister = true;
        break;
    case 0x18: { // DADDI (signed 64-bit, traps on overflow)
        const std::uint64_t operand = signExtend16(immediate);
        const std::uint64_t sum = a + operand;
        if (addOverflow64(a, operand, sum)) return takeException(ExceptionCode::Overflow);
        destination = rt;
        result = sum;
        writeRegister = true;
        break;
    }
    case 0x19:
        destination = rt;
        result = a + signExtend16(immediate);
        writeRegister = true;
        break;
    case 0x0A: // SLTI
        destination = rt;
        result = static_cast<std::int64_t>(a) <
                 static_cast<std::int64_t>(static_cast<std::int16_t>(immediate));
        writeRegister = true;
        break;
    case 0x0B: // SLTIU compares against the sign-extended immediate as unsigned
        destination = rt;
        result = a < signExtend16(immediate);
        writeRegister = true;
        break;
    case 0x0C: destination = rt; result = a & immediate; writeRegister = true; break;
    case 0x0D: destination = rt; result = a | immediate; writeRegister = true; break;
    case 0x0E: destination = rt; result = a ^ immediate; writeRegister = true; break;
    case 0x0F: // LUI has a reserved-zero rs field.
        if (rs != 0U) return takeException(ExceptionCode::ReservedInstruction);
        destination = rt;
        result = signExtend32(static_cast<std::uint32_t>(immediate) << 16U);
        writeRegister = true;
        break;
    // R4300 CACHE operations supported by the current coherent-memory model.
    // CACHE still performs architectural privilege checks and virtual-address
    // translation even though this HLE core has no separately modeled cache.
    case 0x2F: {
        const std::uint64_t effective = a + signExtend16(immediate);
        // R4300 cache-op encodings: index invalidate/writeback, tag
        // load/store, hit invalidate/writeback, and instruction-cache fill.
        // Cache state is not separately modeled, so valid operations are
        // architectural no-ops over this coherent HLE memory system.
        switch (rt) {
        case 0x00U: case 0x01U: // Index invalidate I / index writeback-invalidate D
        case 0x04U: case 0x05U: // Index load tag I / D
        case 0x08U: case 0x09U: // Index store tag I / D
        case 0x10U: case 0x11U: // Hit invalidate I / D
        case 0x14U: case 0x15U: // Hit writeback-invalidate D / hit writeback D
        case 0x19U: // Hit writeback D
            break;
        default:
            return takeException(ExceptionCode::ReservedInstruction);
        }
        // VR4300 requires CU0 in User/Supervisor mode for CACHE.
        if (!cp0_.kernelMode() &&
            (cp0_.read(Cp0::kStatus) & Cp0::kStatusCu0) == 0U)
            return takeException(ExceptionCode::CoprocessorUnusable, 0, false, 0U);
        const VirtualAddressInfo addressInfo = classifyVirtualAddress(effective, cp0_);
        if (addressInfo.kind == VirtualAddressKind::Invalid)
            return takeException(ExceptionCode::AddressLoad, effective);
        if (tlbEnabled_ || addressInfo.forceTlb ||
            addressInfo.kind == VirtualAddressKind::Direct) {
            std::uint32_t physicalAddress = 0;
            bool multipleTlbMatches = false;
            const auto translation = tlb_.translate(
                effective, static_cast<std::uint8_t>(
                    cp0_.read(Cp0::kEntryHi) & 0xFFU), false, physicalAddress,
                cp0_.supports64BitMode(), &multipleTlbMatches);
            if (multipleTlbMatches) {
                cp0_.setTlbShutdown();
                return false;
            }
            if (translation == TlbResult::Miss)
                return takeException(ExceptionCode::TlbLoad, effective, true);
            if (translation == TlbResult::Invalid)
                return takeException(ExceptionCode::TlbLoad, effective);
            if (translation == TlbResult::Modified)
                return takeException(ExceptionCode::TlbModification, effective);
        }
        destination = 0;
        writeRegister = false;
        break;
    }
    // Integer loads use the selected physical memory interface; optional TLB
    // translation is applied before the bus or RDRAM access.
    case 0x1A: case 0x1B: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: case 0x30: case 0x31: case 0x34: case 0x35: case 0x37: {
        if ((opcode == 0x31 || opcode == 0x35) &&
            (cp0_.read(Cp0::kStatus) & Cp0::kStatusCu1) == 0U)
            return takeException(ExceptionCode::CoprocessorUnusable, 0, false, 1U);
        const bool cop1DoubleLoad = opcode == 0x35;
        const bool fr = (cp0_.read(Cp0::kStatus) & Cp0::kStatusFr) != 0U;
        if (cop1DoubleLoad && !fr && (rt & 1U) != 0U)
            return takeException(ExceptionCode::ReservedInstruction);
        const std::uint64_t effective = a + signExtend16(immediate);
        std::uint32_t address = static_cast<std::uint32_t>(effective);
        std::uint32_t physicalReadAddress = address;
        // Address errors have priority over TLB faults for data accesses.
        if ((opcode == 0x21 || opcode == 0x25) && (effective & 1U))
            return takeException(ExceptionCode::AddressLoad, effective);
        if ((opcode == 0x23 || opcode == 0x27 || opcode == 0x30 || opcode == 0x31) && (effective & 3U))
            return takeException(ExceptionCode::AddressLoad, effective);
        if ((opcode == 0x34 || opcode == 0x35 || opcode == 0x37) && (effective & 7U))
            return takeException(ExceptionCode::AddressLoad, effective);
        const VirtualAddressInfo addressInfo = classifyVirtualAddress(effective, cp0_);
        if (addressInfo.kind == VirtualAddressKind::Invalid)
            return takeException(ExceptionCode::AddressLoad, effective);
        // Direct segments always translate; mapped segments use the TLB
        // when enabled or when their architectural segment requires it.
        if (tlbEnabled_ || addressInfo.forceTlb ||
            addressInfo.kind == VirtualAddressKind::Direct) {
            std::uint32_t translated = 0;
            bool multipleTlbMatches = false;
            const auto translation = tlb_.translate(effective, static_cast<std::uint8_t>(
                cp0_.read(Cp0::kEntryHi) & 0xFFU), false, translated,
                cp0_.supports64BitMode(), &multipleTlbMatches);
            if (multipleTlbMatches) {
                cp0_.setTlbShutdown();
                return false;
            }
            if (translation == TlbResult::Miss)
                return takeException(ExceptionCode::TlbLoad, effective, true);
            if (translation == TlbResult::Invalid)
                return takeException(ExceptionCode::TlbLoad, effective);
            if (translation == TlbResult::Modified)                return takeException(ExceptionCode::TlbModification, effective);
            address = translated;
        }
        if (cp0_.watchMatches(address, false))
            return takeException(ExceptionCode::Watch);
        physicalReadAddress = address;
        if (opcode == 0x20 || opcode == 0x24) {
            std::uint8_t value = 0;
            if (!memory.read8(address, value)) return takeException(ExceptionCode::BusData, effective);
            result = opcode == 0x20
                ? static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(value)))
                : value;
        } else if (opcode == 0x21 || opcode == 0x25) {
            std::uint16_t value = 0;
            if (!memory.read16(address, value)) return takeException(ExceptionCode::BusData, effective);
            result = opcode == 0x21 ? signExtend16(value) : value;
        } else if (opcode == 0x1A || opcode == 0x1B) { // LDL / LDR (big-endian)
            std::uint64_t value = 0;
            const std::uint32_t aligned = address & ~7U;
            if (!memory.read64(aligned, value))
                return takeException(ExceptionCode::BusData, effective);
            physicalReadAddress = aligned;
            const unsigned byteOffset = address & 7U;
            if (opcode == 0x1A) {
                const unsigned shift = byteOffset * 8U;
                const std::uint64_t preserve = shift == 0U ? 0ULL :
                    ((1ULL << shift) - 1ULL);
                result = (b & preserve) | (value << shift);
            } else {
                const unsigned shift = (7U - byteOffset) * 8U;
                const std::uint64_t preserve = 0xFFFFFFFFFFFFFF00ULL << (byteOffset * 8U);
                result = (b & preserve) | (value >> shift);
            }
        } else if (opcode == 0x22 || opcode == 0x26) { // LWL / LWR (big-endian)
            std::uint32_t value = 0;
            if (!memory.read32(address & ~3U, value))
                return takeException(ExceptionCode::BusData, effective);
            physicalReadAddress = address & ~3U;
            const unsigned byteOffset = address & 3U;
            const std::uint32_t previous = static_cast<std::uint32_t>(b);
            std::uint32_t merged = 0;
            if (opcode == 0x22) {
                const unsigned shift = byteOffset * 8U;
                const std::uint32_t preserve = shift == 0U ? 0U :
                    ((1U << shift) - 1U);
                merged = (previous & preserve) | (value << shift);
            } else {
                const unsigned shift = (3U - byteOffset) * 8U;
                const std::uint32_t preserve = 0xFFFFFF00U << (byteOffset * 8U);
                merged = (previous & preserve) | (value >> shift);
            }
            result = signExtend32(merged);
        } else if (opcode == 0x23 || opcode == 0x27 || opcode == 0x30) {
            std::uint32_t value = 0;
            if (!memory.read32(address, value)) return takeException(ExceptionCode::BusData, effective);
            result = opcode == 0x23 || opcode == 0x30 ? signExtend32(value) : value;
            if (opcode == 0x30) {
                reservationValid_ = true;
                reservationAddress_ = address;
                reservationWriteEpoch_ = memoryWriteEpoch(memory, address);
                cp0_.write(Cp0::kLlAddr, address >> 4U);
            }
        } else if (opcode == 0x31) { // LWC1
            std::uint32_t value = 0;
            if (!memory.read32(address, value)) return takeException(ExceptionCode::BusData, effective);
            fpr_[rt] = (fpr_[rt] & 0xFFFFFFFF00000000ULL) | value;
        } else if (opcode == 0x35) { // LDC1
            std::uint64_t value = 0;
            if (!memory.read64(address, value)) return takeException(ExceptionCode::BusData, effective);
            if (fr) fpr_[rt] = value;
            else {
                fpr_[rt] = (fpr_[rt] & 0xFFFFFFFF00000000ULL) | static_cast<std::uint32_t>(value >> 32U);
                fpr_[rt + 1U] = (fpr_[rt + 1U] & 0xFFFFFFFF00000000ULL) | static_cast<std::uint32_t>(value);
            }
        } else {
            if (!memory.read64(address, result)) return takeException(ExceptionCode::BusData, effective);
            if (opcode == 0x34) {
                reservationValid_ = true;
                reservationAddress_ = address;
                reservationWriteEpoch_ = memoryWriteEpoch(memory, address);
                cp0_.write(Cp0::kLlAddr, address >> 4U);
            }
        }
        if (opcode != 0x31 && opcode != 0x35) {
            recordMemoryRead(pc_, instruction, static_cast<std::uint32_t>(effective),
                             physicalReadAddress, rs, a, rt, result);
            destination = rt;
            writeRegister = true;
        }
        break;
    }
    // Integer stores.
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x38: case 0x39: case 0x3C: case 0x3D: case 0x3F: {
        if ((opcode == 0x39 || opcode == 0x3D) &&
            (cp0_.read(Cp0::kStatus) & Cp0::kStatusCu1) == 0U)
            return takeException(ExceptionCode::CoprocessorUnusable, 0, false, 1U);
        const bool cop1DoubleStore = opcode == 0x3D;
        const bool fr = (cp0_.read(Cp0::kStatus) & Cp0::kStatusFr) != 0U;
        if (cop1DoubleStore && !fr && (rt & 1U) != 0U)
            return takeException(ExceptionCode::ReservedInstruction);
        // The VR4300 permits Config.EP/BE changes only before any store
        // instruction is executed during uncached post-reset initialization.
        cp0_.markStoreExecuted();
        const std::uint64_t effective = a + signExtend16(immediate);
        std::uint32_t address = static_cast<std::uint32_t>(effective);
        // Address errors have priority over TLB faults for data accesses.
        if (opcode == 0x29 && (effective & 1U))
            return takeException(ExceptionCode::AddressStore, effective);
        if ((opcode == 0x2B || opcode == 0x38 || opcode == 0x39) && (effective & 3U))
            return takeException(ExceptionCode::AddressStore, effective);
        if ((opcode == 0x3F || opcode == 0x3C || opcode == 0x3D) && (effective & 7U))
            return takeException(ExceptionCode::AddressStore, effective);
        const VirtualAddressInfo addressInfo = classifyVirtualAddress(effective, cp0_);
        if (addressInfo.kind == VirtualAddressKind::Invalid)
            return takeException(ExceptionCode::AddressStore, effective);
        if (tlbEnabled_ || addressInfo.forceTlb ||
            addressInfo.kind == VirtualAddressKind::Direct) {
            std::uint32_t translated = 0;
            bool multipleTlbMatches = false;
            const auto translation = tlb_.translate(effective, static_cast<std::uint8_t>(
                cp0_.read(Cp0::kEntryHi) & 0xFFU), true, translated,
                cp0_.supports64BitMode(), &multipleTlbMatches);
            if (multipleTlbMatches) {
                cp0_.setTlbShutdown();
                return false;
            }
            if (translation == TlbResult::Miss)
                return takeException(ExceptionCode::TlbStore, effective, true);
            if (translation == TlbResult::Invalid)
                return takeException(ExceptionCode::TlbStore, effective);
            if (translation == TlbResult::Modified)
                return takeException(ExceptionCode::TlbModification, effective);
            address = translated;
        }
        if (cp0_.watchMatches(address, true))
            return takeException(ExceptionCode::Watch);
        const std::uint32_t storeAddress = address;
        const unsigned storeWidth = (opcode == 0x28 ? 1U : opcode == 0x29 ? 2U :
                opcode == 0x38 || opcode == 0x2B || opcode == 0x2A || opcode == 0x2E || opcode == 0x39 ? 4U : 8U);
        bool stored = false;
        if (opcode == 0x38 || opcode == 0x3C) { // SC / SCD
            const bool reservationMatches = reservationValid_ && reservationAddress_ == address &&
                reservationWriteEpoch_ == memoryWriteEpoch(memory, address);
            reservationValid_ = false;
            if (reservationMatches) {
                stored = opcode == 0x38
                    ? memory.write32(address, static_cast<std::uint32_t>(b))
                    : memory.write64(address, b);
            }
            if (reservationMatches && !stored) return takeException(ExceptionCode::BusData, effective);
            destination = rt;
            result = reservationMatches ? 1U : 0U;
            writeRegister = true;
        }
        else if (opcode == 0x39) stored = memory.write32(address, static_cast<std::uint32_t>(fpr_[rt]));
        else if (opcode == 0x3D) {
            const std::uint64_t value = fr ? fpr_[rt] :
                ((static_cast<std::uint64_t>(static_cast<std::uint32_t>(fpr_[rt])) << 32U) |
                 static_cast<std::uint32_t>(fpr_[rt + 1U]));
            stored = memory.write64(address, value);
        }
        else if (opcode == 0x28) stored = memory.write8(address, static_cast<std::uint8_t>(b));
        else if (opcode == 0x29) stored = memory.write16(address, static_cast<std::uint16_t>(b));
        else if (opcode == 0x2A || opcode == 0x2E) { // SWL / SWR (big-endian)
            const std::uint32_t aligned = address & ~3U;
            std::uint32_t previous = 0;
            if (!memory.read32(aligned, previous))
                return takeException(ExceptionCode::BusData, effective);
            const unsigned byteOffset = address & 3U;
            std::uint32_t merged = 0;
            if (opcode == 0x2A) {
                const unsigned shift = byteOffset * 8U;
                const std::uint32_t preserve = byteOffset == 0U ? 0U :
                    (0xFFFFFFFFU << ((4U - byteOffset) * 8U));
                merged = (previous & preserve) |
                         (static_cast<std::uint32_t>(b) >> shift);
            } else {
                const unsigned shift = (3U - byteOffset) * 8U;
                const std::uint32_t preserve = 0x00FFFFFFU >> (byteOffset * 8U);
                merged = (previous & preserve) |
                         (static_cast<std::uint32_t>(b) << shift);
            }
            stored = memory.write32(aligned, merged);
        }
        else if (opcode == 0x2B) stored = memory.write32(address, static_cast<std::uint32_t>(b));
        else if (opcode == 0x2C || opcode == 0x2D) { // SDL / SDR (big-endian)
            const std::uint32_t aligned = address & ~7U;
            std::uint64_t previous = 0;
            if (!memory.read64(aligned, previous))
                return takeException(ExceptionCode::BusData, effective);
            const unsigned byteOffset = address & 7U;
            std::uint64_t merged = 0;
            if (opcode == 0x2C) {
                const unsigned shift = byteOffset * 8U;
                const std::uint64_t preserve = byteOffset == 0U ? 0ULL :
                    (0xFFFFFFFFFFFFFFFFULL << ((8U - byteOffset) * 8U));
                merged = (previous & preserve) | (b >> shift);
            } else {
                const unsigned shift = (7U - byteOffset) * 8U;
                const std::uint64_t preserve = 0x00FFFFFFFFFFFFFFULL >> (byteOffset * 8U);
                merged = (previous & preserve) | (b << shift);
            }
            stored = memory.write64(aligned, merged);
        }
        else stored = memory.write64(address, b);
        const bool touchesSiPif =
                (storeAddress >= 0x04800000U && storeAddress < 0x04800020U) ||
                (storeAddress < 0x1FC00800U &&
                 static_cast<std::uint64_t>(storeAddress) + storeWidth > 0x1FC007C0U);
        if (opcode != 0x38 && opcode != 0x3C && !stored) {
            // Preserve failed SI/PIF writes too: they are the key evidence when
            // an unimplemented device register raises a BusData exception.
            if (touchesSiPif)
                recordMemoryWrite(pc_, instruction, static_cast<std::uint32_t>(effective),
                                  storeAddress, 0U, rs, rt, a, b);
            return takeException(ExceptionCode::BusData, effective);
        }
        if (stored) {
            const std::uint64_t writeEnd = static_cast<std::uint64_t>(storeAddress) + storeWidth;
            // Keep the existing suspect-PTE trace and also capture CPU stores
            // to SP task registers. These writes identify whether cartridge
            // code ever starts an RSP task and retain the exact CPU PC/opcode.
            constexpr std::uint32_t kSuspectPteStart = 0x0005E180U;
            constexpr std::uint32_t kSuspectPteEnd = 0x0005E188U;
            constexpr std::uint32_t kRefillPteStart = 0x0005DBF0U;
            constexpr std::uint32_t kRefillPteEnd = 0x0005DBF8U;
            // The 0x7F0BC000 refill reads its leaf PTE from physical 0x5E1D0.
            // Watch that exact word because the log showed it changing from
            // invalid (0x1) to valid (0xDB9F) between refill attempts.
            constexpr std::uint32_t kTargetPteStart = 0x0005E1D0U;
            constexpr std::uint32_t kTargetPteEnd = 0x0005E1D8U;
            const bool writesSuspectPte = storeAddress < kSuspectPteEnd &&
                    writeEnd > kSuspectPteStart;
            // Capture the exact page-table words used by the cartridge's
            // refill handler; the previous trace watched a neighboring PTE
            // pair and could miss the value that became EntryLo0/EntryLo1.
            const bool writesRefillPte = storeAddress < kRefillPteEnd &&
                    writeEnd > kRefillPteStart;
            const bool writesTargetPte = storeAddress < kTargetPteEnd &&
                    writeEnd > kTargetPteStart;
            const bool writesSpRegister =
                    (storeAddress >= Bus::kSpMemAddr &&
                     storeAddress <= Bus::kSpDmaBusy) ||
                    storeAddress == Bus::kSpPc;
            // SI PIF DMA trigger registers are write-only. Preserve the CPU
            // store operand instead of requiring an MMIO readback that fails.
            const bool writesSiRegister =
                    storeAddress >= Bus::kSiBase &&
                    storeAddress < Bus::kSiBase + 0x20U;
            const bool writesInterruptAcknowledge =
                    (storeAddress <= Bus::kViCurrent &&
                     writeEnd > Bus::kViCurrent) ||
                    (storeAddress <= Bus::kPiStatus &&
                     writeEnd > Bus::kPiStatus);
            if (writesSuspectPte || writesRefillPte || writesTargetPte ||
                writesSpRegister || writesInterruptAcknowledge || touchesSiPif) {
                const std::uint32_t observedAddress = storeAddress & ~3U;
                std::uint32_t observed = 0;
                // MMIO registers are not backed by ordinary RDRAM. Preserve
                // write-only SP and SI register operands without readback.
                const bool haveObservedValue = (writesSpRegister || writesSiRegister)
                        ? (observed = static_cast<std::uint32_t>(b), true)
                        : memory.read32(observedAddress, observed);
                if (haveObservedValue)
                    recordMemoryWrite(pc_, instruction, static_cast<std::uint32_t>(effective),
                                      storeAddress, observed, rs, rt, a, b);
            }
        }
        // Keep LLbit across unrelated stores. RDRAM's reservation epoch invalidates
        // the link only when a write touches the reserved 16-byte granule; DMA
        // writes use the same epoch tracking. Exceptions and ERET clear it separately.
        break;
    }
    default: return takeException(ExceptionCode::ReservedInstruction);    }
    if (writeRegister && destination != 0) gpr_[destination] = result;
    gpr_[0] = 0;
    cp0_.tick();
    if (doExceptionReturn) {
        capturingTlbRefillHandler_ = false;
        const std::uint64_t returnTarget = cp0_.exceptionReturn();
        auto& snapshot = exceptionReturnSnapshot_;
        snapshot.valid = true;
        snapshot.instructionPc = pc_;
        snapshot.targetPc = returnTarget;
        snapshot.status = cp0_.read(Cp0::kStatus);
        snapshot.cause = cp0_.read(Cp0::kCause);
        snapshot.epc = cp0_.read(Cp0::kEpc);
        snapshot.entryHi = cp0_.read(Cp0::kEntryHi);
        snapshot.index = cp0_.read(Cp0::kIndex);
        snapshot.asid = static_cast<std::uint8_t>(snapshot.entryHi & 0xFFU);
        snapshot.tlbProbeIndex = tlb_.probe(returnTarget, snapshot.asid,
            cp0_.supports64BitMode());
        snapshot.physicalAddress = 0;
        snapshot.tlbResult = static_cast<std::uint8_t>(
            tlb_.translate(returnTarget, snapshot.asid, false, snapshot.physicalAddress,
                cp0_.supports64BitMode()));
        exceptionReturnHistory_[exceptionReturnHistoryNext_] = snapshot;
        exceptionReturnHistoryNext_ = (exceptionReturnHistoryNext_ + 1U) %
                                      kExceptionReturnHistoryCount;
        if (exceptionReturnHistorySize_ < kExceptionReturnHistoryCount)
            ++exceptionReturnHistorySize_;
        pc_ = returnTarget;
        pendingBranch_ = false;
        pendingBranchTarget_ = 0;
    } else if (annulDelaySlot) {
        pendingBranch_ = false;
        pendingBranchTarget_ = 0;
        pc_ = sequentialPc + 4U;
    } else if (inDelaySlot) {
        pendingBranch_ = false;
        pendingBranchTarget_ = 0;
        pc_ = oldBranchTarget;
    } else {
        pc_ = sequentialPc;
        if (scheduleBranch) {
            pendingBranch_ = true;
            pendingBranchTarget_ = branchTarget;
        }
    }
    ++executed_;
    return true;
}
bool MipsCpu::step(Rdram& memory) { return stepMemory(memory); }
bool MipsCpu::step(Bus& memory) {
    cp0_.setExternalInterrupt(memory.miInterruptPending());
    return stepMemory(memory);
}
}