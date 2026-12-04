#pragma once
#include <array>
#include <cstdint>

namespace m64plus::n64 {

enum class ExceptionCode : std::uint8_t {
    Interrupt = 0, TlbModification = 1, TlbLoad = 2, TlbStore = 3,
    AddressLoad = 4, AddressStore = 5, BusInstruction = 6, BusData = 7,
    Syscall = 8, Breakpoint = 9, ReservedInstruction = 10,
    CoprocessorUnusable = 11, Overflow = 12, Trap = 13, FloatingPoint = 15, Watch = 23
};

class Cp0 final {
public:
    static constexpr unsigned kIndex = 0;
    static constexpr unsigned kRandom = 1;
    static constexpr unsigned kEntryLo0 = 2;
    static constexpr unsigned kEntryLo1 = 3;
    static constexpr unsigned kContext = 4;
    static constexpr unsigned kPageMask = 5;
    static constexpr unsigned kWired = 6;
    static constexpr unsigned kBadVAddr = 8;
    static constexpr unsigned kCount = 9;
    static constexpr unsigned kEntryHi = 10;
    static constexpr unsigned kCompare = 11;
    static constexpr unsigned kStatus = 12;
    static constexpr unsigned kCause = 13;
    static constexpr unsigned kEpc = 14;
    static constexpr unsigned kPrId = 15;
    static constexpr unsigned kConfig = 16;
    static constexpr unsigned kLlAddr = 17;
    static constexpr unsigned kWatchLo = 18;
    static constexpr unsigned kWatchHi = 19;
    static constexpr unsigned kTagLo = 28;
    static constexpr unsigned kTagHi = 29;
    static constexpr unsigned kErrorEpc = 30;
    static constexpr unsigned kXContext = 20;
    static constexpr std::uint64_t kStatusExl = 1ULL << 1U;
    static constexpr std::uint64_t kStatusErl = 1ULL << 2U;
    static constexpr std::uint64_t kStatusKsuMask = 3ULL << 3U;
    static constexpr std::uint64_t kStatusUx = 1ULL << 5U;
    static constexpr std::uint64_t kStatusSx = 1ULL << 6U;
    static constexpr std::uint64_t kStatusKx = 1ULL << 7U;
    static constexpr std::uint64_t kStatusFr = 1ULL << 26U;
    static constexpr std::uint64_t kStatusBev = 1ULL << 22U;
    static constexpr std::uint64_t kStatusIe = 1ULL;
    static constexpr std::uint64_t kStatusCu0 = 1ULL << 28U;
    static constexpr std::uint64_t kStatusCu1 = 1ULL << 29U;

    Cp0();
    void reset() noexcept;
    std::uint64_t read(unsigned index) const noexcept;
    bool write(unsigned index, std::uint64_t value) noexcept;
    // Lock Config.EP/BE after the first executed store instruction.
    void markStoreExecuted() noexcept;
    // Advance the architectural timers independently for future cycle scheduling.
    void tickCount() noexcept;
    void tickRandom() noexcept;
    // Hardware sets TS after a multiple-match TLB access; software cannot clear it.
    // Compatibility helper: one legacy CPU-step tick advances both counters.
    void tick() noexcept;
    void setExternalInterrupt(bool asserted) noexcept;
    bool interruptRequested() const noexcept;
    bool kernelMode() const noexcept;
    bool supervisorMode() const noexcept;
    // True when the current privilege level is configured for 64-bit operation.
    bool supports64BitMode() const noexcept;
    // Detects an enabled WatchLo match against a translated physical address.
    bool watchMatches(std::uint32_t physicalAddress, bool isStore) const noexcept;
    std::uint64_t raiseException(ExceptionCode code, std::uint64_t instructionPc,
                                 bool inDelaySlot = false,
                                 std::uint64_t badAddress = 0,
                                 bool tlbRefill = false,
                                 bool extendedTlbRefill = false,
                                 unsigned coprocessorNumber = 0) noexcept;
    // Hardware NMI entry; bypasses EXL/ERL/IE masking and uses ErrorEPC.
    std::uint64_t raiseNmi(std::uint64_t restartPc) noexcept;
    std::uint64_t exceptionReturn() noexcept;
    bool exceptionLevel() const noexcept;
    void setTlbShutdown() noexcept;
private:
    std::array<std::uint64_t, 32> registers_{};
    bool storeInstructionSeen_ = false;
};

} // namespace m64plus::n64
