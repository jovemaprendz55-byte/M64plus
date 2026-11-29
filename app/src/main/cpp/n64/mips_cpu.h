#pragma once
#include <array>
#include <cstdint>
#include "n64/cp0.h"
#include "n64/tlb.h"
namespace m64plus::n64 {
class Rdram;
class Bus;
class MipsCpu final {
public:
    MipsCpu();
    void reset(std::uint64_t pc = 0);
    bool step(Rdram& memory);
    bool step(Bus& memory);
    void setTlbEnabled(bool enabled) noexcept;
    void setRegister(unsigned index, std::uint64_t value) noexcept;
    bool setCp0Register(unsigned index, std::uint64_t value) noexcept;
    std::uint64_t reg(unsigned index) const noexcept;
    std::uint64_t pc() const noexcept;
    std::uint64_t instructionsExecuted() const noexcept;
    bool hasLastException() const noexcept;
    std::uint64_t lastExceptionPc() const noexcept;
    std::uint32_t lastExceptionPhysicalAddress() const noexcept;
    std::uint32_t lastExceptionInstruction() const noexcept;
    std::uint8_t lastExceptionCode() const noexcept;
    const Cp0& cp0() const noexcept;
    bool readTlbEntry(std::size_t index, TlbEntryData& output) const noexcept;
private:
    template <typename Memory> bool stepMemory(Memory& memory);
    std::array<std::uint64_t, 32> gpr_{};
    std::array<std::uint64_t, 32> fpr_{};
    std::uint64_t hi_ = 0;
    std::uint64_t lo_ = 0;
    bool reservationValid_ = false;
    std::uint32_t reservationAddress_ = 0;
    std::uint64_t reservationWriteEpoch_ = 0;
    std::uint64_t pc_ = 0;
    std::uint64_t executed_ = 0;
    bool pendingBranch_ = false;
    std::uint64_t pendingBranchTarget_ = 0;
    Cp0 cp0_{};
    Tlb tlb_{};
    bool tlbEnabled_ = false;
    bool hasLastException_ = false;
    std::uint64_t lastExceptionPc_ = 0;
    std::uint32_t lastExceptionPhysicalAddress_ = 0;
    std::uint32_t lastExceptionInstruction_ = 0;
    std::uint8_t lastExceptionCode_ = 0;
};
}
