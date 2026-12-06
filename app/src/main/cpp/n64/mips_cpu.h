#pragma once
#include <array>
#include <cstdint>
#include "n64/cp0.h"
#include "n64/tlb.h"
namespace m64plus::n64 {
class Rdram;
class Bus;
struct Cp0WriteSnapshot {
    std::uint64_t pc = 0;
    std::uint64_t registerIndex = 0;
    std::uint64_t sourceRegister = 0;
    std::uint64_t sourceValue = 0;
    std::uint64_t resultValue = 0;
};

struct MemoryWriteSnapshot {
    std::uint64_t pc = 0;
    std::uint32_t instruction = 0;
    std::uint32_t virtualAddress = 0;
    std::uint32_t physicalAddress = 0;
    std::uint32_t observedWord = 0;
    std::uint64_t baseRegister = 0;
    std::uint64_t sourceRegister = 0;
    std::uint64_t baseValue = 0;
    std::uint64_t sourceValue = 0;
    static constexpr std::size_t kContextInstructionCount = 16;
    std::size_t instructionContextCount = 0;
    std::array<std::uint64_t, kContextInstructionCount * 14> instructionContext{};
};

struct MemoryReadSnapshot {
    static constexpr std::size_t kContextInstructionCount = 16;
    std::uint64_t pc = 0;
    std::uint32_t instruction = 0;
    std::uint32_t virtualAddress = 0;
    std::uint32_t physicalAddress = 0;
    std::uint64_t baseRegister = 0;
    std::uint64_t baseValue = 0;
    std::uint64_t targetRegister = 0;
    std::uint64_t loadedValue = 0;
    std::size_t instructionContextCount = 0;
    std::array<std::uint64_t, kContextInstructionCount * 14> instructionContext{};
};

struct InstructionSnapshot {
    std::uint64_t pc = 0;
    std::uint64_t instruction = 0;
    std::uint64_t t0 = 0;
    std::uint64_t t1 = 0;
    std::uint64_t v0 = 0;
    std::uint64_t v1 = 0;
    std::uint64_t a0 = 0;
    std::uint64_t k0 = 0;
    std::uint64_t k1 = 0;
    std::uint64_t t2 = 0;
    std::uint64_t t8 = 0;
    std::uint64_t sp = 0;
    std::uint64_t ra = 0;
    std::uint64_t a1 = 0;
    std::uint64_t a2 = 0;
    std::uint64_t a3 = 0;
    std::uint64_t gp = 0;
    std::uint64_t s3 = 0;
    std::uint64_t s4 = 0;
    std::uint64_t s5 = 0;
    std::uint64_t s6 = 0;
    std::uint64_t s7 = 0;
};

struct TlbOperationSnapshot {
    std::uint8_t operation = 0; // 1=TLBP, 2=TLBR, 3=TLBWI, 4=TLBWR
    std::uint64_t pc = 0;
    std::uint64_t executedAtOperation = 0;
    std::uint64_t entryHi = 0;
    std::uint64_t entryLo0 = 0;
    std::uint64_t entryLo1 = 0;
    std::uint64_t index = 0;
    std::uint64_t targetIndex = 0xFFFFFFFFULL;
    std::uint64_t random = 0;
    std::uint64_t pageMask = 0;
    std::uint64_t a0 = 0;
    std::uint64_t ra = 0;
    bool entry3Occupied = false;
    std::uint64_t entry3Vpn2 = 0;
    std::uint32_t entry3PageMask = 0;
    std::uint32_t entry3EvenPfn = 0;
    std::uint32_t entry3OddPfn = 0;
    bool entry3EvenValid = false;
    bool entry3OddValid = false;
    bool targetEntryRead = false;
    TlbEntryData targetEntry{};
};

struct ExceptionEventSnapshot {
    std::uint8_t code = 0;
    std::uint64_t pc = 0;
    std::uint64_t badAddress = 0;
    std::uint64_t cause = 0;
    std::uint64_t epc = 0;
    std::uint64_t status = 0;
    std::uint64_t vector = 0;
    bool tlbRefill = false;
    std::uint32_t miInterrupt = 0;
    std::uint32_t miInterruptMask = 0;
    bool miSnapshotValid = false;
};

struct ExceptionReturnSnapshot {
    bool valid = false;
    std::uint64_t instructionPc = 0;
    std::uint64_t targetPc = 0;
    std::uint64_t status = 0;
    std::uint64_t cause = 0;
    std::uint64_t epc = 0;
    std::uint64_t entryHi = 0;
    std::uint64_t index = 0;
    std::uint8_t asid = 0;
    int tlbProbeIndex = -2;
    std::uint8_t tlbResult = 0;
    std::uint32_t physicalAddress = 0;
};

class MipsCpu final {
public:
    static constexpr std::size_t kTlbHistoryCount = 64;
    static constexpr std::size_t kCp0WriteHistoryCount = 32;
    static constexpr std::size_t kInstructionHistoryCount = 64;
    static constexpr std::size_t kInitialInstructionTraceCount = 64;
    static constexpr std::size_t kMemoryWriteHistoryCount = 16;
     static constexpr std::size_t kSpMemoryWriteHistoryCount = 16;
    static constexpr std::size_t kRefillTraceCount = 128;
    static constexpr std::size_t kMemoryReadHistoryCount = 128;
    static constexpr std::size_t kFirstFaultTraceCount = 16;
    static constexpr std::size_t kWaitLoopTraceCount = 16;
    static constexpr std::size_t kExceptionHistoryCount = 16;
    static constexpr std::size_t kExceptionReturnHistoryCount = 16;
    MipsCpu();
    void reset(std::uint64_t pc = 0);
    bool step(Rdram& memory);
    bool step(Bus& memory);
    // Queue a hardware NMI; it is accepted at the next instruction boundary.
    void requestNmi() noexcept;
    void setTlbEnabled(bool enabled) noexcept;
    bool tlbEnabled() const noexcept;
    void setHaltOnException(bool enabled) noexcept;
    // Resume one latched exception vector; the next exception can halt again.
    bool resumeTlbRefillHandler() noexcept;
    void setRegister(unsigned index, std::uint64_t value) noexcept;
    bool setCp0Register(unsigned index, std::uint64_t value) noexcept;
    std::uint64_t reg(unsigned index) const noexcept;
    std::uint64_t fpr(unsigned index) const noexcept;
    std::uint64_t pc() const noexcept;
    std::uint64_t instructionsExecuted() const noexcept;
    bool hasLastException() const noexcept;
    bool lastExceptionTlbRefill() const noexcept;
    bool haltedOnException() const noexcept;
    void clearLastException() noexcept;
    std::uint64_t lastExceptionPc() const noexcept;
    std::uint32_t lastExceptionPhysicalAddress() const noexcept;
    std::uint32_t lastExceptionInstruction() const noexcept;
    std::uint8_t lastExceptionCode() const noexcept;
    std::uint64_t lastExceptionCause() const noexcept;
    std::uint64_t lastExceptionEpc() const noexcept;
    std::uint64_t lastExceptionStatus() const noexcept;
    std::uint64_t lastExceptionBadVAddr() const noexcept;
    bool hasFirstNonInterruptException() const noexcept;
    std::uint64_t firstFaultPc() const noexcept;
    std::uint64_t firstFaultExecuted() const noexcept;
    std::uint32_t firstFaultInstruction() const noexcept;
    std::uint32_t firstFaultPhysicalAddress() const noexcept;
    std::uint8_t firstFaultCode() const noexcept;
    std::uint64_t firstFaultCause() const noexcept;
    std::uint64_t firstFaultEpc() const noexcept;
    std::uint64_t firstFaultBadVAddr() const noexcept;
    std::uint64_t firstFaultEntryHi() const noexcept;
    std::uint64_t firstFaultContext() const noexcept;
    std::uint64_t firstFaultXContext() const noexcept;
    std::uint64_t firstFaultPageMask() const noexcept;
    std::uint64_t firstFaultEntryLo0() const noexcept;
    std::uint64_t firstFaultEntryLo1() const noexcept;
    bool firstFaultTlbChecked() const noexcept;
    int firstFaultTlbProbeIndex() const noexcept;
    std::uint8_t firstFaultTlbAsid() const noexcept;
    std::uint8_t firstFaultTlbResult() const noexcept;
    std::uint64_t firstFaultRegister(unsigned index) const noexcept;
    std::size_t firstFaultInstructionCount() const noexcept;
    bool readFirstFaultInstruction(std::size_t index, InstructionSnapshot& output) const noexcept;
    bool readFirstFaultTlbEntry(std::size_t index, TlbEntryData& output) const noexcept;
    bool readPreFirstFaultTlbWrite(std::size_t index, TlbOperationSnapshot& output) const noexcept;
    const Cp0& cp0() const noexcept;
    const ExceptionReturnSnapshot& lastExceptionReturn() const noexcept;
    bool readExceptionEvent(std::size_t chronologicalIndex, ExceptionEventSnapshot& output) const noexcept;
    bool readExceptionReturn(std::size_t chronologicalIndex, ExceptionReturnSnapshot& output) const noexcept;
    bool readTlbEntry(std::size_t index, TlbEntryData& output) const noexcept;
    bool readTlbOperation(std::size_t chronologicalIndex,
                          TlbOperationSnapshot& output) const noexcept;
    bool readCp0Write(std::size_t chronologicalIndex,
                      Cp0WriteSnapshot& output) const noexcept;
    bool readInstruction(std::size_t chronologicalIndex,
                         InstructionSnapshot& output) const noexcept;
    std::size_t initialInstructionTraceCount() const noexcept;
    bool readInitialInstruction(std::size_t index,
                                InstructionSnapshot& output) const noexcept;
    std::size_t waitLoopInstructionCount() const noexcept;
    bool readWaitLoopInstruction(std::size_t index,
                                 InstructionSnapshot& output) const noexcept;
    bool readMemoryWrite(std::size_t chronologicalIndex,
                         MemoryWriteSnapshot& output) const noexcept;
    bool readSpMemoryWrite(std::size_t chronologicalIndex,
                           MemoryWriteSnapshot& output) const noexcept;
    bool readRefillInstruction(std::size_t chronologicalIndex,
                               InstructionSnapshot& output) const noexcept;
    bool readMemoryRead(std::size_t chronologicalIndex,
                        MemoryReadSnapshot& output) const noexcept;
private:
    template <typename Memory> bool stepMemory(Memory& memory);
    std::array<std::uint64_t, 32> gpr_{};
    std::array<std::uint64_t, 32> fpr_{};
    std::uint32_t fcr31_ = 0;
    std::uint64_t hi_ = 0;
    std::uint64_t lo_ = 0;
    bool reservationValid_ = false;
    bool pendingNmi_ = false;
    std::uint32_t reservationAddress_ = 0;
    std::uint64_t reservationWriteEpoch_ = 0;
    std::uint64_t pc_ = 0;
    std::uint64_t executed_ = 0;
    bool pendingBranch_ = false;
    std::uint64_t pendingBranchTarget_ = 0;
    Cp0 cp0_{};
    ExceptionReturnSnapshot exceptionReturnSnapshot_{};
    std::array<ExceptionEventSnapshot, kExceptionHistoryCount> exceptionHistory_{};
    std::size_t exceptionHistoryNext_ = 0;
    std::size_t exceptionHistorySize_ = 0;
    std::array<ExceptionReturnSnapshot, kExceptionReturnHistoryCount> exceptionReturnHistory_{};
    std::size_t exceptionReturnHistoryNext_ = 0;
    std::size_t exceptionReturnHistorySize_ = 0;
    Tlb tlb_{};
    std::array<TlbOperationSnapshot, kTlbHistoryCount> tlbHistory_{};
    std::size_t tlbHistoryNext_ = 0;
    std::size_t tlbHistorySize_ = 0;
    void recordTlbOperation(std::uint8_t operation, std::uint64_t targetIndex) noexcept;
    void recordCp0Write(unsigned registerIndex, unsigned sourceRegister,
                        std::uint64_t sourceValue) noexcept;
    std::array<Cp0WriteSnapshot, kCp0WriteHistoryCount> cp0WriteHistory_{};
    std::size_t cp0WriteHistoryNext_ = 0;
    std::size_t cp0WriteHistorySize_ = 0;
    std::array<InstructionSnapshot, kInstructionHistoryCount> instructionHistory_{};
    std::array<InstructionSnapshot, kInitialInstructionTraceCount> initialInstructionTrace_{};
    std::size_t initialInstructionTraceSize_ = 0;
    std::size_t instructionHistoryNext_ = 0;
    std::size_t instructionHistorySize_ = 0;
    std::array<InstructionSnapshot, kWaitLoopTraceCount> waitLoopTrace_{};
    std::size_t waitLoopTraceSize_ = 0;
    bool hasWaitLoopTrace_ = false;
    std::array<InstructionSnapshot, kRefillTraceCount> refillHistory_{};
    std::size_t refillHistoryNext_ = 0;
    std::size_t refillHistorySize_ = 0;
    bool capturingTlbRefillHandler_ = false;
    std::array<MemoryReadSnapshot, kMemoryReadHistoryCount> memoryReadHistory_{};
    std::size_t memoryReadHistoryNext_ = 0;
    std::size_t memoryReadHistorySize_ = 0;
    void recordMemoryRead(std::uint64_t pc, std::uint32_t instruction,
                          std::uint32_t virtualAddress, std::uint32_t physicalAddress,
                          unsigned baseRegister, std::uint64_t baseValue,
                          unsigned targetRegister, std::uint64_t loadedValue) noexcept;
    void recordInstruction(std::uint64_t pc, std::uint32_t instruction) noexcept;
    void recordMemoryWrite(std::uint64_t pc, std::uint32_t instruction,
                           std::uint32_t virtualAddress, std::uint32_t physicalAddress,
                           std::uint32_t observedWord, unsigned baseRegister,
                           unsigned sourceRegister, std::uint64_t baseValue,
                           std::uint64_t sourceValue) noexcept;
    std::array<MemoryWriteSnapshot, kMemoryWriteHistoryCount> memoryWriteHistory_{};
    std::size_t memoryWriteHistoryNext_ = 0;
    std::size_t memoryWriteHistorySize_ = 0;
    std::array<MemoryWriteSnapshot, kSpMemoryWriteHistoryCount> spMemoryWriteHistory_{};
    std::size_t spMemoryWriteHistoryNext_ = 0;
    std::size_t spMemoryWriteHistorySize_ = 0;
    bool tlbEnabled_ = false;
    bool hasLastException_ = false;
    bool lastExceptionTlbRefill_ = false;
    bool haltOnExceptionEnabled_ = false;
    bool haltedOnException_ = false;
    std::uint64_t lastExceptionPc_ = 0;
    std::uint32_t lastExceptionPhysicalAddress_ = 0;
    std::uint32_t lastExceptionInstruction_ = 0;
    std::uint8_t lastExceptionCode_ = 0;
    std::uint64_t lastExceptionCause_ = 0;
    std::uint64_t lastExceptionEpc_ = 0;
    std::uint64_t lastExceptionStatus_ = 0;
    std::uint64_t lastExceptionBadVAddr_ = 0;
    bool hasFirstNonInterruptException_ = false;
    std::uint64_t firstFaultPc_ = 0;
    std::uint64_t firstFaultExecuted_ = 0;
    std::uint32_t firstFaultInstruction_ = 0;
    std::uint32_t firstFaultPhysicalAddress_ = 0;
    std::uint8_t firstFaultCode_ = 0;
    std::uint64_t firstFaultCause_ = 0;
    std::uint64_t firstFaultEpc_ = 0;
    std::uint64_t firstFaultBadVAddr_ = 0;
    std::uint64_t firstFaultEntryHi_ = 0;
    std::uint64_t firstFaultContext_ = 0;
    std::uint64_t firstFaultXContext_ = 0;
    std::uint64_t firstFaultPageMask_ = 0;
    std::uint64_t firstFaultEntryLo0_ = 0;
    std::uint64_t firstFaultEntryLo1_ = 0;
    bool firstFaultTlbChecked_ = false;
    int firstFaultTlbProbeIndex_ = -2;
    std::uint8_t firstFaultTlbAsid_ = 0;
    std::uint8_t firstFaultTlbResult_ = 0;
    std::array<std::uint64_t, 32> firstFaultRegisters_{};
    std::array<InstructionSnapshot, kFirstFaultTraceCount> firstFaultTrace_{};
    std::size_t firstFaultTraceSize_ = 0;
    std::array<TlbEntryData, 32> firstFaultTlbEntries_{};
    std::array<TlbOperationSnapshot, 32> preFirstFaultTlbWrites_{};
    std::array<bool, 32> preFirstFaultTlbWriteValid_{};
};
}
