#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <vector>
#include "n64/rdram.h"

namespace m64plus::n64 {

struct PiDmaSnapshot {
    std::uint32_t dramAddress = 0;
    std::uint32_t cartridgeAddress = 0;
    std::uint32_t requestedBytes = 0;
    std::uint32_t copiedBytes = 0;
    std::uint32_t failureCode = 0;
};

enum class BusRegion : std::uint8_t {
    Rdram,
    SpDmem,
    SpImem,
    MiRegisters,
    RiRegisters,
    RdramRegisters,
    ViRegisters,
    AiRegisters,
    SpRegisters,
    DpRegisters,
    PiRegisters,
    SiRegisters,
    PifRam,
    DdAbsent,
    Cartridge,
    Unmapped
};

class Bus final {
public:
    static constexpr std::uint32_t kRdramBase = 0x00000000U;
    static constexpr std::uint32_t kCartridgeBase = 0x10000000U;
    static constexpr std::size_t kMaxCartridgeSize = 64U * 1024U * 1024U;
    static constexpr std::uint32_t kN64RomMagic = 0x80371240U;
    static constexpr std::uint32_t kSpDmemBase = 0x04000000U;
    static constexpr std::uint32_t kSpImemBase = 0x04001000U;
    static constexpr std::size_t kSpMemorySize = 4096U;
    static constexpr std::uint32_t kRdramRegisterBase = 0x03F00000U;
    static constexpr std::uint32_t kRdramRegisterSize = 0x00100000U;
    static constexpr std::uint32_t kRdramGlobalConfig = 0x00080000U;
    static constexpr std::uint32_t kRdramModuleStride = 0x00000800U;
    static constexpr std::uint32_t kRdramModuleWindowSize = 0x00000400U;
    static constexpr std::uint32_t kRdramDeviceType = 0x00U;
    static constexpr std::uint32_t kRdramDeviceId = 0x04U;
    static constexpr std::uint32_t kRdramDelay = 0x08U;
    static constexpr std::uint32_t kRdramMode = 0x0CU;
    static constexpr std::uint32_t kRdramRefInterval = 0x10U;
    static constexpr std::uint32_t kRdramRefRow = 0x14U;
    static constexpr std::uint32_t kRdramRasInterval = 0x18U;
    static constexpr std::uint32_t kRdramMinInterval = 0x1CU;
    static constexpr std::uint32_t kRdramAddressSelect = 0x20U;
    static constexpr std::uint32_t kRdramDeviceManufacturer = 0x24U;
    static constexpr std::size_t kRdramModuleCount = 4U;
    static constexpr std::uint32_t kRdramDeviceType2MiB = 0xB0190000U;
    static constexpr std::uint32_t kRdramManufacturerNec = 0x00000500U;
    static constexpr std::uint32_t kRiBase = 0x04700000U;
    static constexpr std::uint32_t kRiMode = kRiBase + 0x00U;
    static constexpr std::uint32_t kRiConfig = kRiBase + 0x04U;
    static constexpr std::uint32_t kRiCurrentLoad = kRiBase + 0x08U;
    static constexpr std::uint32_t kRiSelect = kRiBase + 0x0CU;
    static constexpr std::uint32_t kRiRefresh = kRiBase + 0x10U;
    static constexpr std::uint32_t kRiLatency = kRiBase + 0x14U;
    static constexpr std::uint32_t kRiReadError = kRiBase + 0x18U;
    static constexpr std::uint32_t kRiWriteError = kRiBase + 0x1CU;
    static constexpr std::uint32_t kMiBase = 0x04300000U;
    static constexpr std::uint32_t kMiMode = kMiBase + 0x00U;
    static constexpr std::uint32_t kMiVersion = kMiBase + 0x04U;
    static constexpr std::uint32_t kMiInterrupt = kMiBase + 0x08U;
    static constexpr std::uint32_t kMiInterruptMask = kMiBase + 0x0CU;
    static constexpr std::uint32_t kMiVersionValue = 0x02020102U;
    static constexpr std::uint32_t kMiInitLengthMask = 0x007FU;
    static constexpr std::uint32_t kMiInitMode = 0x0080U;
    static constexpr std::uint32_t kMiSetInit = 0x0100U;
    static constexpr std::uint32_t kMiClearEbus = 0x0200U;
    static constexpr std::uint32_t kMiSetEbus = 0x0400U;
    static constexpr std::uint32_t kMiClearDpInterrupt = 0x0800U;
    static constexpr std::uint32_t kMiClearRdram = 0x1000U;
    static constexpr std::uint32_t kMiSetRdram = 0x2000U;
    static constexpr std::uint32_t kMiEbusMode = 0x0100U;
    static constexpr std::uint32_t kMiRdramMode = 0x0200U;
    static constexpr std::uint32_t kViBase = 0x04400000U;
    static constexpr std::uint32_t kViStatus = kViBase + 0x00U;
    static constexpr std::uint32_t kViOrigin = kViBase + 0x04U;
    static constexpr std::uint32_t kViWidth = kViBase + 0x08U;
    static constexpr std::uint32_t kViIntr = kViBase + 0x0CU;
    static constexpr std::uint32_t kViCurrent = kViBase + 0x10U;
    static constexpr std::uint32_t kViBurst = kViBase + 0x14U;
    static constexpr std::uint32_t kViVSync = kViBase + 0x18U;
    static constexpr std::uint32_t kViHSync = kViBase + 0x1CU;
    static constexpr std::uint32_t kViLeap = kViBase + 0x20U;
    static constexpr std::uint32_t kViHStart = kViBase + 0x24U;
    static constexpr std::uint32_t kViVStart = kViBase + 0x28U;
    static constexpr std::uint32_t kViVBurst = kViBase + 0x2CU;
    static constexpr std::uint32_t kViXScale = kViBase + 0x30U;
    static constexpr std::uint32_t kViYScale = kViBase + 0x34U;
    static constexpr std::uint32_t kAiBase = 0x04500000U;
    static constexpr std::uint32_t kAiDramAddr = kAiBase + 0x00U;
    static constexpr std::uint32_t kAiLength = kAiBase + 0x04U;
    static constexpr std::uint32_t kAiControl = kAiBase + 0x08U;
    static constexpr std::uint32_t kAiStatus = kAiBase + 0x0CU;
    static constexpr std::uint32_t kAiDacRate = kAiBase + 0x10U;
    static constexpr std::uint32_t kAiBitRate = kAiBase + 0x14U;
    static constexpr std::uint32_t kAiStatusDmaBusy = 1U << 0U;
    static constexpr std::uint32_t kAiStatusFifoFull = 1U << 1U;
    static constexpr std::uint32_t kSpRegBase = 0x04040000U;
    static constexpr std::uint32_t kSpPc = 0x04080000U;
    static constexpr std::uint32_t kDpRegBase = 0x04100000U;
    static constexpr std::uint32_t kPiBase = 0x04600000U;
    static constexpr std::uint32_t kSiBase = 0x04800000U;
    static constexpr std::uint32_t kDdAbsentRead = 0x05000508U;
    static constexpr std::uint32_t kPifRamBase = 0x1FC007C0U;
    static constexpr std::size_t kPifRamSize = 64U;
    static constexpr std::uint32_t kSiDramAddr = kSiBase + 0x00U;
    static constexpr std::uint32_t kSiPifAddrRd64b = kSiBase + 0x04U;
    static constexpr std::uint32_t kSiPifAddrWr64b = kSiBase + 0x10U;
    static constexpr std::uint32_t kSiStatus = kSiBase + 0x18U;
    static constexpr std::size_t kSiDmaSize = kPifRamSize;
    static constexpr std::uint32_t kSiStatusDmaBusy = 1U << 0U;
    static constexpr std::uint32_t kSiStatusReadBusy = 1U << 1U;
    static constexpr std::uint32_t kSiStatusDmaError = 1U << 3U;
    static constexpr std::uint32_t kSiStatusInterrupt = 1U << 12U;
    static constexpr std::uint32_t kPiDramAddr = kPiBase + 0x00U;
    static constexpr std::uint32_t kPiCartAddr = kPiBase + 0x04U;
    static constexpr std::uint32_t kPiReadLength = kPiBase + 0x08U;
    static constexpr std::uint32_t kPiWriteLength = kPiBase + 0x0CU;
    static constexpr std::uint32_t kPiStatus = kPiBase + 0x10U;
    static constexpr std::uint32_t kPiDomain1Latency = kPiBase + 0x14U;
    static constexpr std::uint32_t kPiDomain1Pulse = kPiBase + 0x18U;
    static constexpr std::uint32_t kPiDomain1Page = kPiBase + 0x1CU;
    static constexpr std::uint32_t kPiDomain1Release = kPiBase + 0x20U;
    static constexpr std::uint32_t kPiDomain2Latency = kPiBase + 0x24U;
    static constexpr std::uint32_t kPiDomain2Pulse = kPiBase + 0x28U;
    static constexpr std::uint32_t kPiDomain2Page = kPiBase + 0x2CU;
    static constexpr std::uint32_t kPiDomain2Release = kPiBase + 0x30U;
    static constexpr std::uint32_t kPiStatusDmaBusy = 1U << 0U;
    static constexpr std::uint32_t kPiStatusIoBusy = 1U << 1U;
    static constexpr std::uint32_t kPiStatusError = 1U << 2U;
    static constexpr std::uint32_t kPiStatusInterrupt = 1U << 3U;
    static constexpr std::uint32_t kDpStart = kDpRegBase + 0x00U;
    static constexpr std::uint32_t kDpEnd = kDpRegBase + 0x04U;
    static constexpr std::uint32_t kDpCurrent = kDpRegBase + 0x08U;
    static constexpr std::uint32_t kDpStatus = kDpRegBase + 0x0CU;
    static constexpr std::uint32_t kDpClock = kDpRegBase + 0x10U;
    static constexpr std::uint32_t kDpBufferBusy = kDpRegBase + 0x14U;
    static constexpr std::uint32_t kDpPipeBusy = kDpRegBase + 0x18U;
    static constexpr std::uint32_t kDpTmem = kDpRegBase + 0x1CU;
    static constexpr std::uint32_t kDpXbusDmemDma = 1U << 0U;
    static constexpr std::uint32_t kDpFreeze = 1U << 1U;
    static constexpr std::uint32_t kDpFlush = 1U << 2U;
    static constexpr std::uint32_t kSpMemAddr = kSpRegBase + 0x00U;
    static constexpr std::uint32_t kSpDramAddr = kSpRegBase + 0x04U;
    static constexpr std::uint32_t kSpReadLength = kSpRegBase + 0x08U;
    static constexpr std::uint32_t kSpWriteLength = kSpRegBase + 0x0CU;
    static constexpr std::uint32_t kSpStatus = kSpRegBase + 0x10U;
    static constexpr std::uint32_t kSpDmaFull = kSpRegBase + 0x14U;
    static constexpr std::uint32_t kSpDmaBusy = kSpRegBase + 0x18U;
    static constexpr std::uint32_t kSpSemaphore = kSpRegBase + 0x1CU;
    static constexpr std::uint32_t kSpHalt = 1U;
    static constexpr std::uint32_t kSpBroke = 2U;
    static constexpr std::uint32_t kSpSingleStep = 1U << 5U;
    static constexpr std::uint32_t kSpInterruptOnBreak = 1U << 6U;
    static constexpr std::uint32_t kSpSignal0 = 1U << 7U;
    static constexpr std::uint32_t kSpClearSingleStep = 1U << 5U;
    static constexpr std::uint32_t kSpSetSingleStep = 1U << 6U;
    static constexpr std::uint32_t kSpClearInterruptOnBreak = 1U << 7U;
    static constexpr std::uint32_t kSpSetInterruptOnBreak = 1U << 8U;

    Bus();
    void reset() noexcept;
    // Loads .z64, byte-swapped .v64, or word-swapped .n64; stores canonical big-endian bytes.
    bool loadCartridge(const std::uint8_t* data, std::size_t size);
    void unloadCartridge() noexcept;
    std::size_t cartridgeSize() const noexcept;
    // Changes after successful writes to RDRAM, including DMA transfers.
    std::uint64_t rdramWriteEpoch() const noexcept { return rdram_.writeEpoch(); }
    std::uint64_t rdramReservationEpoch(std::uint32_t address) const noexcept {
        return rdram_.reservationEpoch(address);
    }

    BusRegion region(std::uint32_t address) const noexcept;
    bool read8(std::uint32_t address, std::uint8_t& value) const noexcept;
    bool read16(std::uint32_t address, std::uint16_t& value) const noexcept;
    bool read32(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool read64(std::uint32_t address, std::uint64_t& value) const noexcept;
    bool write8(std::uint32_t address, std::uint8_t value) noexcept;
    bool write16(std::uint32_t address, std::uint16_t value) noexcept;
    bool write32(std::uint32_t address, std::uint32_t value) noexcept;
    bool write64(std::uint32_t address, std::uint64_t value) noexcept;

    Rdram& rdram() noexcept;
    const Rdram& rdram() const noexcept;
    void setMiInterrupt(unsigned source, bool asserted) noexcept;
    std::uint32_t miInterruptMask() const noexcept;
    bool miInterruptPending() const noexcept;
    // Advances the initial NTSC VI timing model using modeled CP0 Count ticks.
    void advanceViCountTicks(std::uint64_t countTicks) noexcept;
    // Pull interleaved signed 16-bit stereo samples queued by AI DMA.
    std::size_t readAiSamples(std::int16_t* output, std::size_t sampleCount) noexcept;
    std::uint32_t aiSampleRate() const noexcept;
    // Inspect the next command word without advancing DPC_CURRENT.
    bool peekDpCommand(std::uint64_t& command) const noexcept;
    // Consume a complete command atomically; DPC_CURRENT advances only on success.
    bool readDpCommandWords(std::uint64_t* words, std::size_t count) noexcept;
    // Convenience wrapper for consuming one 64-bit word.
    bool readDpCommand(std::uint64_t& command) noexcept;
    std::uint32_t dpCommandsRemaining() const noexcept;
    bool spHalted() const noexcept { return (spStatus_ & kSpHalt) != 0U; }
    bool spBroke() const noexcept { return (spStatus_ & kSpBroke) != 0U; }
    std::uint64_t spStatusWriteCount() const noexcept { return spStatusWriteCount_; }
    std::uint64_t spPcWriteCount() const noexcept { return spPcWriteCount_; }
    std::uint64_t spMemAddrWriteCount() const noexcept { return spMemAddrWriteCount_; }
    std::uint64_t spReadLengthWriteCount() const noexcept { return spReadLengthWriteCount_; }
    std::uint64_t spWriteLengthWriteCount() const noexcept { return spWriteLengthWriteCount_; }
    std::uint32_t lastSpStatusCommand() const noexcept { return lastSpStatusCommand_; }
    static constexpr std::size_t kPiDmaHistoryCount = 8U;
    std::size_t piDmaHistorySize() const noexcept { return piDmaHistorySize_; }
    bool readPiDmaHistory(std::size_t index, PiDmaSnapshot& output) const noexcept;
    std::uint64_t piDmaAttemptCount() const noexcept { return piDmaAttemptCount_; }
    std::uint64_t piDmaSuccessCount() const noexcept { return piDmaSuccessCount_; }
    std::uint32_t piDmaLastFailure() const noexcept { return piDmaLastFailure_; }
    std::uint32_t piDmaLastBytesCopied() const noexcept { return piDmaLastBytesCopied_; }
    std::uint32_t piDmaLastDramAddress() const noexcept { return piDmaLastDramAddress_; }
    std::uint32_t piDmaLastCartAddress() const noexcept { return piDmaLastCartAddress_; }
    std::uint32_t piDmaLastLength() const noexcept { return piDmaLastLength_; }
    std::uint32_t spProgramCounter() const noexcept { return spProgramCounter_; }
    void setSpProgramCounter(std::uint32_t pc) noexcept { spProgramCounter_ = pc & 0x0FFCU; }
    void signalSpBreak() noexcept {
        spStatus_ |= kSpHalt | kSpBroke;
        if ((spStatus_ & kSpInterruptOnBreak) != 0U) setMiInterrupt(0U, true);
    }

private:
    bool rangeFits(std::uint32_t address, std::size_t width,
                   BusRegion& selected) const noexcept;
    bool rdramMappingIsIdentity() const noexcept;
    bool translateRdramAddress(std::uint32_t address, std::uint32_t& mapped,
                               std::size_t& chipIndex) const noexcept;
    bool readBytes(std::uint32_t address, std::uint8_t* output,
                   std::size_t width) const noexcept;
    bool writeBytes(std::uint32_t address, const std::uint8_t* input,
                    std::size_t width) noexcept;
    bool readByte(std::uint32_t address, std::uint8_t& value) const noexcept;
    bool readMiRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool readRiRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool readRdramRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeRdramRegister(std::uint32_t address, std::uint32_t value,
                            std::uint8_t repeatLength = 0U) noexcept;
    bool writeRiRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readViRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeViRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readAiRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeAiRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool performAiDma() noexcept;
    bool writeMiRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readSpRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeSpRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readDpRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeDpRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readPiRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writePiRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool readSiRegister(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool writeSiRegister(std::uint32_t address, std::uint32_t value) noexcept;
    bool performSiDma(bool pifToRdram) noexcept;
    bool performPiCartridgeToRdramDma(std::uint32_t lengthRegister) noexcept;
    void recordPiDmaHistory() noexcept;
    bool performSpDma(std::uint32_t lengthRegister, bool dramToSp) noexcept;
    bool writeByte(std::uint32_t address, std::uint8_t value) noexcept;

    struct RdramModuleRegisters {
        std::uint32_t deviceId = 0;
        std::uint32_t delay = 0;
        std::uint32_t mode = 0;
        std::uint32_t refInterval = 0;
        std::uint32_t refRow = 0;
        std::uint32_t rasInterval = 0;
        std::uint32_t minInterval = 0;
        std::uint32_t addressSelect = 0;
        bool present = false;
        bool enabled = false;
        std::uint16_t decodedDeviceId = 0;
        std::uint8_t writeDelay = 1;
        std::uint8_t ccInternal = 0x20;
        std::uint8_t ccValue = 0;
        std::uint8_t ccLow = 8;
        std::uint8_t ccHigh = 14;
    };
    Rdram rdram_{};
    std::array<RdramModuleRegisters, kRdramModuleCount> rdramModules_{};
    std::array<std::uint32_t, 10> rdramGlobalRegisters_{};
    std::vector<std::uint8_t> cartridge_{};
    std::array<std::uint8_t, kSpMemorySize> spDmem_{};
    std::array<std::uint8_t, kSpMemorySize> spImem_{};
    std::array<std::uint8_t, kPifRamSize> pifRam_{};
    std::uint32_t miMode_ = 0;
    std::uint32_t riMode_ = 0;
    std::uint32_t riConfig_ = 0;
    std::uint32_t riCurrentControl_ = 0;
    std::uint32_t riSelect_ = 0;
    std::uint32_t riRefresh_ = 0;
    std::uint32_t riLatency_ = 0;
    std::uint32_t riReadError_ = 0;
    std::uint32_t riBankStatus_ = 0;
    bool riCurrentLoaded_ = false;
    bool repeatNextRdramWrite_ = false;
    mutable std::uint32_t rdramNoiseState_ = 0x6D2B79F5U;
    std::uint32_t miInterrupt_ = 0;
    std::uint32_t miInterruptMask_ = 0;
    std::array<std::uint32_t, 14> viRegisters_{};
    std::array<std::uint32_t, 6> aiRegisters_{};
    std::uint32_t aiStatus_ = 0;
    static constexpr std::size_t kAiFifoSamples = 65536U;
    std::array<std::int16_t, kAiFifoSamples> aiFifo_{};
    std::size_t aiFifoRead_ = 0U;
    std::size_t aiFifoWrite_ = 0U;
    std::size_t aiFifoCount_ = 0U;
    bool aiDmaPending_ = false;
    std::uint64_t viClockRemainder_ = 0;
    std::uint64_t viLineClock_ = 0;
    std::uint32_t spMemAddr_ = 0;
    std::uint32_t spDramAddr_ = 0;
    std::uint32_t spReadLength_ = 0;
    std::uint32_t spWriteLength_ = 0;
    std::uint32_t spStatus_ = kSpHalt;
    std::uint32_t spProgramCounter_ = 0;
    std::uint64_t spStatusWriteCount_ = 0;
    std::uint64_t spPcWriteCount_ = 0;
    std::uint64_t spMemAddrWriteCount_ = 0;
    std::uint64_t spReadLengthWriteCount_ = 0;
    std::uint64_t spWriteLengthWriteCount_ = 0;
    std::uint32_t lastSpStatusCommand_ = 0;
    mutable std::uint32_t spSemaphore_ = 0;
    bool spDmaBusy_ = false;
    std::uint32_t dpStart_ = 0;
    std::uint32_t dpEnd_ = 0;
    std::uint32_t dpCurrent_ = 0;
    std::uint32_t dpStatus_ = 0;
    std::uint32_t dpClock_ = 0;
    std::uint32_t dpBufferBusy_ = 0;
    std::uint32_t dpPipeBusy_ = 0;
    std::uint32_t dpTmem_ = 0;
    bool dpXbusDmemDma_ = false;
    std::uint32_t piDramAddr_ = 0;
    std::uint32_t piCartAddr_ = kCartridgeBase;
    std::uint32_t piReadLength_ = 0;
    std::uint32_t piWriteLength_ = 0;
    std::uint32_t piStatus_ = 0;
    std::uint64_t piDmaAttemptCount_ = 0;
    std::uint64_t piDmaSuccessCount_ = 0;
    std::uint32_t piDmaLastFailure_ = 0;
    std::uint32_t piDmaLastBytesCopied_ = 0;
    std::uint32_t piDmaLastDramAddress_ = 0;
    std::uint32_t piDmaLastCartAddress_ = kCartridgeBase;
    std::uint32_t piDmaLastLength_ = 0;
    std::array<PiDmaSnapshot, kPiDmaHistoryCount> piDmaHistory_{};
    std::size_t piDmaHistoryNext_ = 0;
    std::size_t piDmaHistorySize_ = 0;
    std::uint32_t siDramAddr_ = 0;
    std::uint32_t siStatus_ = 0;
    std::array<std::uint32_t, 8> piDomainTiming_{};
};

} // namespace m64plus::n64
