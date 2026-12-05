#include "n64/bus.h"

#include <algorithm>
#include <new>

namespace m64plus::n64 {

Bus::Bus() { reset(); }

void Bus::reset() noexcept {
    rdram_.reset();
    spDmem_.fill(0);
    spImem_.fill(0);
    pifRam_.fill(0);
    miMode_ = 0;
    rdramModules_.fill(RdramModuleRegisters{});
    rdramGlobalRegisters_.fill(0U);
    for (std::size_t i = 0; i < rdramModules_.size(); ++i) {
        auto& chip = rdramModules_[i];
        chip.present = i < 2U; // Base N64 configuration: 4 MiB, two 2 MiB RDRAM chips.
        chip.deviceId = 0U;
        chip.decodedDeviceId = 0U;
        chip.delay = 0x23U;
        chip.writeDelay = 4U;
        chip.enabled = false;
        chip.ccInternal = 0x20U;
    }
    riMode_ = 0;
    riConfig_ = 0;
    riCurrentControl_ = 0;
    riSelect_ = 0;
    riRefresh_ = 0;
    riLatency_ = 0;
    riReadError_ = 0;
    riBankStatus_ = 0;
    riCurrentLoaded_ = false;
    repeatNextRdramWrite_ = false;
    rdramNoiseState_ = 0x6D2B79F5U;
    miInterrupt_ = 0;
    miInterruptMask_ = 0;
    viRegisters_.fill(0);
    aiRegisters_.fill(0);
    aiStatus_ = 0;
    aiFifo_.fill(0);
    aiFifoRead_ = aiFifoWrite_ = aiFifoCount_ = 0U;
    aiDmaPending_ = false;
    viClockRemainder_ = 0;
    viLineClock_ = 0;
    spMemAddr_ = 0;
    spDramAddr_ = 0;
    spReadLength_ = 0;
    spWriteLength_ = 0;
    spStatus_ = kSpHalt;
    spProgramCounter_ = 0;
    spStatusWriteCount_ = 0;
    spPcWriteCount_ = 0;
    spMemAddrWriteCount_ = 0;
    spReadLengthWriteCount_ = 0;
    spWriteLengthWriteCount_ = 0;
    lastSpStatusCommand_ = 0;
    spSemaphore_ = 0;
    spDmaBusy_ = false;
    dpStart_ = 0;
    dpEnd_ = 0;
    dpCurrent_ = 0;
    dpStatus_ = 0;
    dpClock_ = 0;
    dpBufferBusy_ = 0;
    dpPipeBusy_ = 0;
    dpTmem_ = 0;
    dpXbusDmemDma_ = false;
    piDramAddr_ = 0;
    piCartAddr_ = kCartridgeBase;
    piReadLength_ = 0;
    piWriteLength_ = 0;
    piStatus_ = 0;
    piDmaAttemptCount_ = 0;
    piDmaSuccessCount_ = 0;
    piDmaLastFailure_ = 0;
    piDmaLastBytesCopied_ = 0;
    piDmaLastDramAddress_ = 0;
    piDmaLastCartAddress_ = kCartridgeBase;
    piDmaLastLength_ = 0;
    piDmaHistory_ = {};
    piDmaHistoryNext_ = 0;
    piDmaHistorySize_ = 0;
    siDramAddr_ = 0;
    siStatus_ = 0;
    piDomainTiming_.fill(0);
}

bool Bus::loadCartridge(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr || size < 0x40U || size > kMaxCartridgeSize ||
        (size & 3U) != 0U) return false;
    const bool byteSwapped = data[0] == 0x37U && data[1] == 0x80U &&
        data[2] == 0x40U && data[3] == 0x12U;
    const bool wordSwapped = data[0] == 0x40U && data[1] == 0x12U &&
        data[2] == 0x37U && data[3] == 0x80U;
    const std::uint32_t magic = (static_cast<std::uint32_t>(data[0]) << 24U) |
        (static_cast<std::uint32_t>(data[1]) << 16U) |
        (static_cast<std::uint32_t>(data[2]) << 8U) | data[3];
    if (magic != kN64RomMagic && !byteSwapped && !wordSwapped) return false;
    try {
        std::vector<std::uint8_t> replacement(data, data + size);
        if (byteSwapped) {
            for (std::size_t i = 0; i < size; i += 2U)
                std::swap(replacement[i], replacement[i + 1U]);
        } else if (wordSwapped) {
            for (std::size_t i = 0; i < size; i += 4U)
                std::reverse(replacement.begin() + static_cast<std::ptrdiff_t>(i),
                             replacement.begin() + static_cast<std::ptrdiff_t>(i + 4U));
        }
        cartridge_.swap(replacement);
    } catch (const std::bad_alloc&) {
        return false;
    }
    return true;
}

void Bus::unloadCartridge() noexcept { cartridge_.clear(); }
std::size_t Bus::cartridgeSize() const noexcept { return cartridge_.size(); }

BusRegion Bus::region(std::uint32_t address) const noexcept {
    if (address >= kCartridgeBase &&
        static_cast<std::uint64_t>(address - kCartridgeBase) < cartridge_.size())
        return BusRegion::Cartridge;
    if (address < Rdram::kSize) return BusRegion::Rdram;
    if (address >= kRdramRegisterBase &&
        address < kRdramRegisterBase + kRdramRegisterSize)
        return BusRegion::RdramRegisters;
    if (address >= kSpDmemBase && address < kSpDmemBase + kSpMemorySize)
        return BusRegion::SpDmem;
    if (address >= kSpImemBase && address < kSpImemBase + kSpMemorySize)
        return BusRegion::SpImem;
    if (address >= kMiBase && address < kMiBase + 0x10U)
        return BusRegion::MiRegisters;
    if (address >= kRiBase && address < kRiBase + 0x20U)
        return BusRegion::RiRegisters;
    if (address >= kViBase && address < kViBase + 0x38U)
        return BusRegion::ViRegisters;
    if (address >= kAiBase && address < kAiBase + 0x18U)
        return BusRegion::AiRegisters;
    if (address >= kDpRegBase && address < kDpRegBase + 0x20U)
        return BusRegion::DpRegisters;
    if (address >= kPiBase && address < kPiBase + 0x34U)
        return BusRegion::PiRegisters;
    if (address >= kSiBase && address < kSiBase + 0x20U)
        return BusRegion::SiRegisters;
    if (address >= kPifRamBase &&
        static_cast<std::uint64_t>(address - kPifRamBase) < kPifRamSize)
        return BusRegion::PifRam;
    if (address >= kDdAbsentRead && address < kDdAbsentRead + 4U)
        return BusRegion::DdAbsent;
    if ((address >= kSpRegBase && address < kSpRegBase + 0x20U) ||
        (address >= kSpPc && address < kSpPc + 4U))
        return BusRegion::SpRegisters;
    return BusRegion::Unmapped;
}

bool Bus::rangeFits(std::uint32_t address, std::size_t width,
                    BusRegion& selected) const noexcept {
    if (width == 0 || width > UINT32_MAX ||
        static_cast<std::uint64_t>(address) + width - 1U > UINT32_MAX)
        return false;
    selected = region(address);
    if (selected == BusRegion::Unmapped) return false;
    const auto last = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(address) + width - 1U);
    return region(last) == selected;
}

bool Bus::rdramMappingIsIdentity() const noexcept {
    bool anyEnabled = false;
    bool allPresentChipsReady = true;
    for (std::size_t i = 0; i < rdramModules_.size(); ++i) {
        const auto& chip = rdramModules_[i];
        if (!chip.present) continue;
        if (chip.enabled) anyEnabled = true;
        if (!chip.enabled || chip.decodedDeviceId != i * 2U ||
            chip.ccValue < chip.ccHigh) allPresentChipsReady = false;
    }
    // Keep flat RAM before IPL3 enables any physical chip. Once a chip is
    // enabled, Ares only exposes mapped RDRAM while RI is active (CURRENT_LOAD
    // latched and RI_SELECT == 0x14); then enforce IDs and stable CC values.
    const bool riActive = riCurrentLoaded_ && riSelect_ == 0x14U;
    return !anyEnabled || (riActive && allPresentChipsReady);
}

bool Bus::translateRdramAddress(std::uint32_t address, std::uint32_t& mapped,
                               std::size_t& chipIndex) const noexcept {
    constexpr std::uint32_t chipSize = 2U * 1024U * 1024U;
    const std::uint32_t device = address / chipSize;
    for (std::size_t i = 0; i < rdramModules_.size(); ++i) {
        const auto& chip = rdramModules_[i];
        if (!chip.present || !chip.enabled) continue;
        if ((chip.decodedDeviceId >> 1U) != device) continue;
        mapped = static_cast<std::uint32_t>(i * chipSize) + (address & (chipSize - 1U));
        chipIndex = i;
        return true;
    }
    return false;
}

bool Bus::readByte(std::uint32_t address, std::uint8_t& value) const noexcept {
    switch (region(address)) {
    case BusRegion::Rdram:
        return rdram_.read8(address, value);
    case BusRegion::Cartridge:
        value = cartridge_[address - kCartridgeBase];
        return true;
    case BusRegion::PifRam:
        value = pifRam_[address - kPifRamBase];
        return true;
    case BusRegion::DdAbsent:
        return false; // The absent 64DD read window is handled as a 32-bit open-bus value.
    case BusRegion::SpDmem:
        value = spDmem_[address - kSpDmemBase];
        return true;
    case BusRegion::SpImem:
        value = spImem_[address - kSpImemBase];
        return true;
    case BusRegion::MiRegisters:
    case BusRegion::RiRegisters:
    case BusRegion::RdramRegisters:
    case BusRegion::ViRegisters:
    case BusRegion::AiRegisters:
    case BusRegion::SpRegisters:
    case BusRegion::DpRegisters:
    case BusRegion::PiRegisters:
    case BusRegion::SiRegisters:
        return false; // Device registers require aligned 32-bit accesses.
    case BusRegion::Unmapped:
        return false;
    }
    return false;
}

bool Bus::writeByte(std::uint32_t address, std::uint8_t value) noexcept {
    switch (region(address)) {
    case BusRegion::Rdram:
        return rdram_.write8(address, value);
    case BusRegion::Cartridge:
        return false; // Cartridge ROM is read-only.
    case BusRegion::PifRam:
        pifRam_[address - kPifRamBase] = value;
        return true;
    case BusRegion::DdAbsent:
        return false; // Writes to the absent 64DD device are not modeled.
    case BusRegion::SpDmem:
        spDmem_[address - kSpDmemBase] = value;
        return true;
    case BusRegion::SpImem:
        spImem_[address - kSpImemBase] = value;
        return true;
    case BusRegion::MiRegisters:
    case BusRegion::RiRegisters:
    case BusRegion::RdramRegisters:
    case BusRegion::ViRegisters:
    case BusRegion::AiRegisters:
    case BusRegion::SpRegisters:
    case BusRegion::DpRegisters:
    case BusRegion::PiRegisters:
    case BusRegion::SiRegisters:
        return false; // Device registers require aligned 32-bit accesses.
    case BusRegion::Unmapped:
        return false;
    }
    return false;
}

bool Bus::readBytes(std::uint32_t address, std::uint8_t* output,
                    std::size_t width) const noexcept {
    BusRegion selected = BusRegion::Unmapped;
    if (output == nullptr || !rangeFits(address, width, selected)) return false;
    if (selected == BusRegion::DdAbsent) {
        if (width != 4U || (address & 3U) != 0U) return false;
        std::fill(output, output + width, 0xFFU);
        return true;
    }
    if (selected == BusRegion::Rdram) {
        const bool anyEnabled = std::any_of(rdramModules_.begin(), rdramModules_.end(),
            [](const RdramModuleRegisters& chip) { return chip.present && chip.enabled; });
        const bool riActive = riCurrentLoaded_ && riSelect_ == 0x14U;
        if (anyEnabled && !riActive) {
            std::fill(output, output + width, 0U);
            return true;
        }
        std::uint32_t mapped = address;
        std::size_t chipIndex = 0U;
        const bool identity = rdramMappingIsIdentity();
        if (!identity && !translateRdramAddress(address, mapped, chipIndex)) {
            std::fill(output, output + width, 0U);
            return true;
        }
        std::uint64_t data = 0U;
        for (std::size_t i = 0; i < width; ++i) {
            std::uint8_t byte = 0U;
            if (!rdram_.read8(mapped + static_cast<std::uint32_t>(i), byte)) return false;
            data = (data << 8U) | byte;
        }
        if (!identity) {
            const auto& chip = rdramModules_[chipIndex];
            const std::uint32_t progress =
                (static_cast<std::uint32_t>(chip.ccValue - chip.ccLow) * 256U) /
                static_cast<std::uint32_t>(chip.ccHigh - chip.ccLow);
            if (chip.ccValue <= chip.ccLow) {
                data = 0U;
            } else if (chip.ccValue < chip.ccHigh) {
                for (std::size_t bit = 0; bit < width * 8U; ++bit) {
                    const std::uint64_t mask = std::uint64_t{1} << bit;
                    if ((data & mask) == 0U) continue;
                    rdramNoiseState_ ^= rdramNoiseState_ << 13U;
                    rdramNoiseState_ ^= rdramNoiseState_ >> 17U;
                    rdramNoiseState_ ^= rdramNoiseState_ << 5U;
                    if ((rdramNoiseState_ & 0xFFU) >= progress) data &= ~mask;
                }
            }
        }
        for (std::size_t i = 0; i < width; ++i)
            output[i] = static_cast<std::uint8_t>(data >> ((width - 1U - i) * 8U));
        return true;
    }
    if (selected == BusRegion::MiRegisters || selected == BusRegion::RiRegisters || selected == BusRegion::RdramRegisters || selected == BusRegion::ViRegisters || selected == BusRegion::AiRegisters || selected == BusRegion::SpRegisters || selected == BusRegion::DpRegisters || selected == BusRegion::PiRegisters || selected == BusRegion::SiRegisters) {
        if (width != 4U || (address & 3U) != 0) return false;
        std::uint32_t value = 0;
        const bool ok = selected == BusRegion::MiRegisters
            ? readMiRegister(address, value)
             : selected == BusRegion::RiRegisters ? readRiRegister(address, value)
            : selected == BusRegion::RdramRegisters ? readRdramRegister(address, value)
            : selected == BusRegion::ViRegisters ? readViRegister(address, value)
            : selected == BusRegion::AiRegisters ? readAiRegister(address, value)
            : selected == BusRegion::SpRegisters ? readSpRegister(address, value)
            : selected == BusRegion::DpRegisters ? readDpRegister(address, value)
            : selected == BusRegion::PiRegisters ? readPiRegister(address, value)
            : readSiRegister(address, value);
        if (!ok) return false;
        output[0] = static_cast<std::uint8_t>(value >> 24U);
        output[1] = static_cast<std::uint8_t>(value >> 16U);
        output[2] = static_cast<std::uint8_t>(value >> 8U);
        output[3] = static_cast<std::uint8_t>(value);
        return true;
    }
    for (std::size_t i = 0; i < width; ++i) {
        if (!readByte(address + static_cast<std::uint32_t>(i), output[i]))
            return false;
    }
    return true;
}

bool Bus::writeBytes(std::uint32_t address, const std::uint8_t* input,
                     std::size_t width) noexcept {
    BusRegion selected = BusRegion::Unmapped;
    if (input == nullptr || !rangeFits(address, width, selected)) return false;
    if (selected == BusRegion::Rdram) {
        const bool anyEnabled = std::any_of(rdramModules_.begin(), rdramModules_.end(),
            [](const RdramModuleRegisters& chip) { return chip.present && chip.enabled; });
        const bool riActive = riCurrentLoaded_ && riSelect_ == 0x14U;
        if (anyEnabled && !riActive) return true;
        std::uint32_t mapped = address;
        std::size_t chipIndex = 0U;
        if (!rdramMappingIsIdentity() &&
            !translateRdramAddress(address, mapped, chipIndex)) return true;
        for (std::size_t i = 0; i < width; ++i)
            if (!rdram_.write8(mapped + static_cast<std::uint32_t>(i), input[i]))
                return false;
        return true;
    }
    if (selected == BusRegion::MiRegisters || selected == BusRegion::RiRegisters || selected == BusRegion::RdramRegisters || selected == BusRegion::ViRegisters || selected == BusRegion::AiRegisters || selected == BusRegion::SpRegisters || selected == BusRegion::DpRegisters || selected == BusRegion::PiRegisters || selected == BusRegion::SiRegisters) {
        if (width != 4U || (address & 3U) != 0) return false;
        const std::uint32_t value = (static_cast<std::uint32_t>(input[0]) << 24U) |
            (static_cast<std::uint32_t>(input[1]) << 16U) |
            (static_cast<std::uint32_t>(input[2]) << 8U) | input[3];
        if (selected == BusRegion::RdramRegisters) {
            const std::uint8_t repeatLength = repeatNextRdramWrite_ ? 16U : 0U;
            repeatNextRdramWrite_ = false;
            return writeRdramRegister(address, value, repeatLength);
        }
        return selected == BusRegion::MiRegisters
            ? writeMiRegister(address, value)
            : selected == BusRegion::RiRegisters ? writeRiRegister(address, value)
            : selected == BusRegion::ViRegisters ? writeViRegister(address, value)
            : selected == BusRegion::AiRegisters ? writeAiRegister(address, value)
            : selected == BusRegion::SpRegisters ? writeSpRegister(address, value)
            : selected == BusRegion::DpRegisters ? writeDpRegister(address, value)
            : selected == BusRegion::PiRegisters ? writePiRegister(address, value)
            : writeSiRegister(address, value);
    }
    for (std::size_t i = 0; i < width; ++i) {
        if (!writeByte(address + static_cast<std::uint32_t>(i), input[i]))
            return false;
    }
    return true;
}

bool Bus::read8(std::uint32_t address, std::uint8_t& value) const noexcept {
    return readBytes(address, &value, sizeof(value));
}

bool Bus::read16(std::uint32_t address, std::uint16_t& value) const noexcept {
    std::uint8_t bytes[2]{};
    if (!readBytes(address, bytes, sizeof(bytes))) return false;
    value = (static_cast<std::uint16_t>(bytes[0]) << 8U) |
            static_cast<std::uint16_t>(bytes[1]);
    return true;
}

bool Bus::read32(std::uint32_t address, std::uint32_t& value) const noexcept {
    std::uint8_t bytes[4]{};
    if (!readBytes(address, bytes, sizeof(bytes))) return false;
    value = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
            (static_cast<std::uint32_t>(bytes[1]) << 16U) |
            (static_cast<std::uint32_t>(bytes[2]) << 8U) |
            static_cast<std::uint32_t>(bytes[3]);
    return true;
}

bool Bus::read64(std::uint32_t address, std::uint64_t& value) const noexcept {
    std::uint8_t bytes[8]{};
    if (!readBytes(address, bytes, sizeof(bytes))) return false;
    value = 0;
    for (const auto byte : bytes) value = (value << 8U) | byte;
    return true;
}

bool Bus::write8(std::uint32_t address, std::uint8_t value) noexcept {
    return writeBytes(address, &value, sizeof(value));
}

bool Bus::write16(std::uint32_t address, std::uint16_t value) noexcept {
    const std::uint8_t bytes[] = {
        static_cast<std::uint8_t>(value >> 8U),
        static_cast<std::uint8_t>(value)
    };
    return writeBytes(address, bytes, sizeof(bytes));
}

bool Bus::write32(std::uint32_t address, std::uint32_t value) noexcept {
    const std::uint8_t bytes[] = {
        static_cast<std::uint8_t>(value >> 24U),
        static_cast<std::uint8_t>(value >> 16U),
        static_cast<std::uint8_t>(value >> 8U),
        static_cast<std::uint8_t>(value)
    };
    return writeBytes(address, bytes, sizeof(bytes));
}

bool Bus::write64(std::uint32_t address, std::uint64_t value) noexcept {
    std::uint8_t bytes[8]{};
    for (std::size_t i = 0; i < sizeof(bytes); ++i)
        bytes[i] = static_cast<std::uint8_t>(value >> ((7U - i) * 8U));
    return writeBytes(address, bytes, sizeof(bytes));
}


bool Bus::readMiRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kMiMode: value = miMode_; return true;
    case kMiVersion: value = kMiVersionValue; return true;
    case kMiInterrupt: value = miInterrupt_; return true;
    case kMiInterruptMask: value = miInterruptMask_; return true;
    default: return false;
    }
}


bool Bus::readRiRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kRiMode: value = riMode_; return true;
    case kRiConfig: value = riConfig_; return true;
    case kRiCurrentLoad:
        value = (riReadError_ & 1U) | 0x6U |
            (riMode_ & 0x8U) | (riSelect_ & 0x10U);
        return true;
    case kRiSelect: value = riSelect_; return true;
    case kRiRefresh: value = riRefresh_; return true;
    case kRiLatency: value = riLatency_; return true;
    case kRiReadError: value = riReadError_; return true;
    case kRiWriteError: value = riBankStatus_; return true;
    default: return false;
    }
}

bool Bus::writeRiRegister(std::uint32_t address, std::uint32_t value) noexcept {
    switch (address) {
    case kRiMode: riMode_ = value; return true;
    case kRiConfig: riConfig_ = value; return true;
    case kRiCurrentLoad: riCurrentControl_ = value; riCurrentLoaded_ = true; return true;
    case kRiSelect: riSelect_ = value; return true;
    case kRiRefresh: riRefresh_ = value; return true;
    case kRiLatency: riLatency_ = value; return true;
    case kRiWriteError: riBankStatus_ = 0x00FFU; return true;
    case kRiReadError: riReadError_ = 0U; return true;
    default: return false;
    }
}

bool Bus::readRdramRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    if (!riCurrentLoaded_ || riSelect_ != 0x14U ||
        ((address >> 19U) & 1U) != 0U) { value = 0U; return true; }
    const std::uint32_t select = (address >> 10U) & 0x1FFU;
    const std::uint32_t offset = address & 0x3FFU;
    if (offset >= 0x200U) { value = 0U; return true; }
    const std::size_t index = (offset >> 2U) & 0x0FU;
    if (index >= 10U) { value = 0U; return true; }

    const RdramModuleRegisters* selected = nullptr;
    bool seenDisabled = false;
    for (const auto& chip : rdramModules_) {
        if (!chip.present) continue;
        const bool match = (chip.decodedDeviceId & ~1U) == (select & ~1U);
        if (chip.enabled) {
            if (match) { selected = &chip; break; }
        } else if (!seenDisabled) {
            seenDisabled = true;
            if (match) { selected = &chip; break; }
        }
    }
    if (selected == nullptr || !selected->enabled) { value = 0U; return true; }
    switch (index) {
    case 0U: value = 0xB4190010U; return true;
    case 1U: value = selected->deviceId; return true;
    case 2U: value = (selected->delay & 0x38381838U) | 0x03030203U; return true;
    case 3U: {
        const std::uint32_t mode = selected->mode;
        std::uint32_t cci = 0U;
        cci |= ((mode >> 6U) & 1U) << 0U;
        cci |= ((mode >> 14U) & 1U) << 1U;
        cci |= ((mode >> 22U) & 1U) << 2U;
        cci |= ((mode >> 7U) & 1U) << 3U;
        cci |= ((mode >> 15U) & 1U) << 4U;
        cci |= ((mode >> 23U) & 1U) << 5U;
        cci ^= 0x3FU;
        if ((mode & (1U << 31U)) != 0U) cci = selected->ccInternal;
        const std::uint32_t encodedCci = cci ^ 0x3FU;
        std::uint32_t encoded = 0U;
        encoded |= ((encodedCci >> 0U) & 1U) << 6U;
        encoded |= ((encodedCci >> 1U) & 1U) << 14U;
        encoded |= ((encodedCci >> 2U) & 1U) << 22U;
        encoded |= ((encodedCci >> 3U) & 1U) << 7U;
        encoded |= ((encodedCci >> 4U) & 1U) << 15U;
        encoded |= ((encodedCci >> 5U) & 1U) << 23U;
        value = ((mode & ~0x00C0C0C0U) | encoded) ^ 0xC0C0C0C0U;
        return true;
    }
    case 4U: value = selected->refInterval; return true;
    case 5U: value = selected->refRow; return true;
    case 6U: value = selected->rasInterval; return true;
    case 7U: value = selected->minInterval; return true;
    case 8U: value = selected->addressSelect; return true;
    case 9U: value = 0x500U; return true;
    default: value = 0U; return true;
    }
}

bool Bus::writeRdramRegister(std::uint32_t address, std::uint32_t value,
                             std::uint8_t repeatLength) noexcept {
    if (!riCurrentLoaded_ || riSelect_ != 0x14U) return true;
    const bool broadcast = ((address >> 19U) & 1U) != 0U;
    const std::uint32_t select = (address >> 10U) & 0x1FFU;
    const std::uint32_t offset = address & 0x3FFU;
    if (offset >= 0x200U) return true;
    const std::size_t index = (offset >> 2U) & 0x0FU;
    if (index >= 10U) return true;

    auto writeChip = [index, value, repeatLength](RdramModuleRegisters& chip) noexcept {
        if (!chip.present) return;
        std::uint32_t data = value;
        if (chip.writeDelay != 1U) {
            if (repeatLength < 16U) return;
            data = (data << 16U) | (data >> 16U);
        }
        switch (index) {
        case 0U: break;
        case 1U: {
            chip.deviceId = data;
            const std::uint32_t id = data;
            chip.decodedDeviceId = static_cast<std::uint16_t>(
                ((id >> 26U) & 0x3FU) | (((id >> 23U) & 1U) << 6U) |
                (((id >> 8U) & 0xFFU) << 7U) | (((id >> 7U) & 1U) << 15U));
            break;
        }
        case 2U:
            chip.delay = data & 0x38381838U;
            chip.writeDelay = static_cast<std::uint8_t>((chip.delay >> 3U) & 7U);
            break;
        case 3U: {
            chip.mode = data;
            chip.enabled = (data & (1U << 25U)) != 0U;
            std::uint32_t cci = 0U;
            cci |= ((data >> 6U) & 1U) << 0U;
            cci |= ((data >> 14U) & 1U) << 1U;
            cci |= ((data >> 22U) & 1U) << 2U;
            cci |= ((data >> 7U) & 1U) << 3U;
            cci |= ((data >> 15U) & 1U) << 4U;
            cci |= ((data >> 23U) & 1U) << 5U;
            chip.ccValue = static_cast<std::uint8_t>(cci ^ 0x3FU);
            if ((data & (1U << 31U)) != 0U)
                chip.ccInternal = chip.ccValue;
            break;
        }
        case 4U: chip.refInterval = data; break;
        case 5U: chip.refRow = data; break;
        case 6U: chip.rasInterval = data; break;
        case 7U: chip.minInterval = data; break;
        case 8U: chip.addressSelect = data; break;
        default: break;
        }
    };

    if (broadcast) {
        for (auto& chip : rdramModules_) writeChip(chip);
        return true;
    }

    RdramModuleRegisters* selected = nullptr;
    bool seenDisabled = false;
    for (auto& chip : rdramModules_) {
        if (!chip.present) continue;
        const bool match = (chip.decodedDeviceId & ~1U) == (select & ~1U);
        if (chip.enabled) {
            if (match) { selected = &chip; break; }
        } else if (!seenDisabled) {
            seenDisabled = true;
            if (match) { selected = &chip; break; }
        }
    }
    if (selected != nullptr) writeChip(*selected);
    return true;
}

bool Bus::readAiRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    if (address < kAiBase || address >= kAiBase + 0x18U ||
        ((address - kAiBase) & 3U) != 0U) return false;
    if (address == kAiStatus) {
        value = aiStatus_;
        return true;
    }
    value = aiRegisters_[(address - kAiBase) / 4U];
    return true;
}

bool Bus::writeAiRegister(std::uint32_t address, std::uint32_t value) noexcept {
    if (address < kAiBase || address >= kAiBase + 0x18U ||
        ((address - kAiBase) & 3U) != 0U) return false;
    switch (address) {
    case kAiDramAddr:
        aiRegisters_[0] = value & 0x00FFFFF8U;
        return true;
    case kAiLength:
        aiRegisters_[1] = value & 0x0003FFF8U;
        return performAiDma();
    case kAiControl:
        aiRegisters_[2] = value & 1U;
        return true;
    case kAiStatus:
        // AI_STATUS is write-to-acknowledge, not a writable data register.
        aiStatus_ &= ~kAiStatusFifoFull;
        if (aiFifoCount_ == 0U) {
            aiStatus_ &= ~kAiStatusDmaBusy;
            aiDmaPending_ = false;
        }
        setMiInterrupt(2U, false);
        return true;
    case kAiDacRate:
        aiRegisters_[4] = value & 0x3FFFU;
        return true;
    case kAiBitRate:
        aiRegisters_[5] = value & 0xFU;
        return true;
    default:
        return false;
    }
}


bool Bus::performAiDma() noexcept {
    const std::size_t requested = static_cast<std::size_t>(aiRegisters_[1] & 0x0003FFF8U);
    if (requested == 0U) return true;
    // AI transfers big-endian, interleaved signed 16-bit stereo PCM.
    const std::size_t byteCount = requested & ~std::size_t(3U);
    const std::size_t sampleCount = byteCount / 2U;
    if (sampleCount > kAiFifoSamples - aiFifoCount_) {
        aiStatus_ |= kAiStatusFifoFull;
        return true;
    }
    const std::uint32_t address = aiRegisters_[0] & 0x00FFFFF8U;
    if (static_cast<std::uint64_t>(address) + byteCount > Rdram::kSize) {
        aiStatus_ |= kAiStatusFifoFull;
        return true;
    }
    aiStatus_ |= kAiStatusDmaBusy;
    aiDmaPending_ = true;
    for (std::size_t i = 0; i < sampleCount; ++i) {
        std::uint16_t raw = 0U;
        if (!rdram_.read16(address + static_cast<std::uint32_t>(i * 2U), raw)) {
            aiStatus_ |= kAiStatusFifoFull;
            return false;
        }
        aiFifo_[aiFifoWrite_] = static_cast<std::int16_t>(raw);
        aiFifoWrite_ = (aiFifoWrite_ + 1U) % kAiFifoSamples;
        ++aiFifoCount_;
    }
    aiRegisters_[0] = (address + static_cast<std::uint32_t>(byteCount)) & 0x00FFFFFFU;
    return true;
}

std::size_t Bus::readAiSamples(std::int16_t* output, std::size_t sampleCount) noexcept {
    if (output == nullptr || sampleCount == 0U) return 0U;
    const std::size_t count = std::min(sampleCount, aiFifoCount_);
    for (std::size_t i = 0; i < count; ++i) {
        output[i] = aiFifo_[aiFifoRead_];
        aiFifoRead_ = (aiFifoRead_ + 1U) % kAiFifoSamples;
    }
    aiFifoCount_ -= count;
    if (aiFifoCount_ == 0U && aiDmaPending_) {
        aiStatus_ &= ~kAiStatusDmaBusy;
        aiDmaPending_ = false;
        setMiInterrupt(2U, true);
    }
    return count;
}

std::uint32_t Bus::aiSampleRate() const noexcept {
    constexpr std::uint64_t kN64NtscClock = 48681812ULL;
    if ((aiRegisters_[4] & 0x3FFFU) == 0U) return 32000U;
    return static_cast<std::uint32_t>(kN64NtscClock /
        (static_cast<std::uint64_t>(aiRegisters_[4] & 0x3FFFU) + 1ULL));
}

bool Bus::readViRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    if (address < kViBase || address > kViYScale || ((address - kViBase) & 3U) != 0U)
        return false;
    const std::size_t index = (address - kViBase) / 4U;
    value = viRegisters_[index];
    return true;
}

bool Bus::writeViRegister(std::uint32_t address, std::uint32_t value) noexcept {
    if (address < kViBase || address > kViYScale || ((address - kViBase) & 3U) != 0U)
        return false;
    const std::size_t index = (address - kViBase) / 4U;
    // VI_CURRENT is read-only; writing it acknowledges the VI interrupt.
    if (address == kViCurrent) {
        setMiInterrupt(3U, false);
        return true;
    }
    viRegisters_[index] = address == kViOrigin ? (value & 0x00FFFFFFU) : value;
    if (address == kViIntr && viRegisters_[4] == value) setMiInterrupt(3U, true);
    return true;
}

bool Bus::writeMiRegister(std::uint32_t address, std::uint32_t value) noexcept {
    switch (address) {
    case kMiMode:
        // MI_MODE is a command register on writes and a state register on reads.
        // Keep the seven-bit init length, while translating write-one commands
        // into the corresponding readable mode bits.
        miMode_ = (miMode_ & ~kMiInitLengthMask) | (value & kMiInitLengthMask);
        if ((value & kMiSetInit) != 0U) {
            miMode_ |= kMiInitMode;
            if ((value & kMiInitLengthMask) == 15U) repeatNextRdramWrite_ = true;
        }
        if ((value & kMiClearEbus) != 0U) miMode_ &= ~kMiEbusMode;
        if ((value & kMiSetEbus) != 0U) miMode_ |= kMiEbusMode;
        if ((value & kMiClearRdram) != 0U) miMode_ &= ~kMiRdramMode;
        if ((value & kMiSetRdram) != 0U) miMode_ |= kMiRdramMode;
        if ((value & kMiClearDpInterrupt) != 0U) setMiInterrupt(5U, false);
        // MI_CLR_INIT is bit 7 and shares its position with the readable
        // INIT_MODE state. It is a write command, so clear it after SET handling.
        if ((value & kMiInitMode) != 0U && (value & kMiSetInit) == 0U)
            miMode_ &= ~kMiInitMode;
        return true;
    case kMiVersion:
    case kMiInterrupt:
        return true; // Hardware-visible read-only registers.
    case kMiInterruptMask:
        for (unsigned source = 0; source < 6U; ++source) {
            const std::uint32_t clearBit = 1U << (source * 2U);
            const std::uint32_t setBit = 1U << (source * 2U + 1U);
            if ((value & clearBit) != 0) miInterruptMask_ &= ~(1U << source);
            if ((value & setBit) != 0) miInterruptMask_ |= 1U << source;
        }
        return true;
    default:
        return false;
    }
}


bool Bus::readSpRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kSpPc: value = spProgramCounter_; return true;
    case kSpMemAddr: value = spMemAddr_; return true;
    case kSpDramAddr: value = spDramAddr_; return true;
    case kSpReadLength: value = spReadLength_; return true;
    case kSpWriteLength: value = spWriteLength_; return true;
    case kSpStatus: value = spStatus_; return true;
    case kSpDmaFull: value = 0; return true;
    case kSpDmaBusy: value = spDmaBusy_ ? 1U : 0U; return true;
    case kSpSemaphore:
        value = spSemaphore_;
        spSemaphore_ = 1U;
        return true;
    default: return false;
    }
}

bool Bus::writeSpRegister(std::uint32_t address, std::uint32_t value) noexcept {
    // Trace CPU-visible SP task setup writes for stalled-RSP diagnostics.
    switch (address) {
    case kSpStatus: ++spStatusWriteCount_; lastSpStatusCommand_ = value; break;
    case kSpPc: ++spPcWriteCount_; break;
    case kSpMemAddr: ++spMemAddrWriteCount_; break;
    case kSpReadLength: ++spReadLengthWriteCount_; break;
    case kSpWriteLength: ++spWriteLengthWriteCount_; break;
    default: break;
    }
    switch (address) {
    case kSpPc: spProgramCounter_ = value & 0x0FFCU; return true;
    case kSpMemAddr: spMemAddr_ = value & 0x1FFFU; return true;
    case kSpDramAddr: spDramAddr_ = value & 0x00FFFFFFU; return true;
    case kSpReadLength:
        spReadLength_ = value & 0x00FFFFFFU;
        return performSpDma(spReadLength_, true);
    case kSpWriteLength:
        spWriteLength_ = value & 0x00FFFFFFU;
        return performSpDma(spWriteLength_, false);
    case kSpStatus:
        if ((value & (1U << 0U)) != 0) spStatus_ &= ~kSpHalt;
        if ((value & (1U << 1U)) != 0) spStatus_ |= kSpHalt;
        if ((value & (1U << 2U)) != 0) spStatus_ &= ~kSpBroke;
        if ((value & (1U << 3U)) != 0) setMiInterrupt(0, false);
        if ((value & (1U << 4U)) != 0) setMiInterrupt(0, true);
        if ((value & kSpClearSingleStep) != 0) spStatus_ &= ~kSpSingleStep;
        if ((value & kSpSetSingleStep) != 0) spStatus_ |= kSpSingleStep;
        if ((value & kSpClearInterruptOnBreak) != 0)
            spStatus_ &= ~kSpInterruptOnBreak;
        if ((value & kSpSetInterruptOnBreak) != 0)
            spStatus_ |= kSpInterruptOnBreak;
        for (unsigned signal = 0; signal < 8U; ++signal) {
            const std::uint32_t statusBit = kSpSignal0 << signal;
            const std::uint32_t clearCommand = 1U << (9U + signal * 2U);
            const std::uint32_t setCommand = 1U << (10U + signal * 2U);
            if ((value & clearCommand) != 0) spStatus_ &= ~statusBit;
            if ((value & setCommand) != 0) spStatus_ |= statusBit;
        }
        return true;
    case kSpDmaFull: return true;
    case kSpDmaBusy: return false;
    case kSpSemaphore: spSemaphore_ = 0; return true;
    default: return false;
    }
}


bool Bus::performSpDma(std::uint32_t lengthRegister, bool dramToSp) noexcept {
    // SP DMA length is encoded as (length - 1), (count - 1), and row skip.
    // Transfers are rounded up to an 8-byte boundary.
    const std::uint32_t rowLength = ((lengthRegister & 0x0FFFU) + 8U) & ~7U;
    const std::uint32_t rowCount = ((lengthRegister >> 12U) & 0xFFU) + 1U;
    const std::uint32_t rowSkip = (lengthRegister >> 20U) & 0x0FFFU;
    if (rowLength == 0U || spDmaBusy_) return false;

    const std::uint64_t rowStride =
        static_cast<std::uint64_t>(rowLength) + rowSkip;
    for (std::uint32_t row = 0; row < rowCount; ++row) {
        const std::uint64_t dramStart =
            static_cast<std::uint64_t>(spDramAddr_) + row * rowStride;
        if (dramStart + rowLength > Rdram::kSize) return false;
    }

    spDmaBusy_ = true;
    std::uint32_t spAddress = spMemAddr_ & 0x1FFFU;
    for (std::uint32_t row = 0; row < rowCount; ++row) {
        const std::uint32_t dramStart = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(spDramAddr_) + row * rowStride);
        for (std::uint32_t byte = 0; byte < rowLength; ++byte) {
            const std::uint32_t spOffset = spAddress & 0x0FFFU;
            auto& spMemory = (spAddress & 0x1000U) != 0U ? spImem_ : spDmem_;
            if (dramToSp) {
                std::uint8_t value = 0;
                if (!read8(dramStart + byte, value)) {
                    spDmaBusy_ = false;
                    return false;
                }
                spMemory[spOffset] = value;
            } else {
                if (!write8(dramStart + byte, spMemory[spOffset])) {
                    spDmaBusy_ = false;
                    return false;
                }
            }
            spAddress = (spAddress + 1U) & 0x1FFFU;
        }
    }
    spMemAddr_ = spAddress;
    spDramAddr_ = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(spDramAddr_) + rowCount * rowStride) & 0x00FFFFFFU;
    spDmaBusy_ = false;
    return true;
}



std::uint32_t Bus::dpCommandsRemaining() const noexcept {
    if (dpCurrent_ >= dpEnd_) return 0U;
    return (dpEnd_ - dpCurrent_) / 8U;
}

bool Bus::peekDpCommand(std::uint64_t& command) const noexcept {
    if ((dpStatus_ & kDpFreeze) != 0U || dpCurrent_ > dpEnd_ ||
        dpEnd_ - dpCurrent_ < 8U || (dpCurrent_ & 7U) != 0U)
        return false;

    if (dpXbusDmemDma_) {
        const std::uint32_t dmemAddress =
            kSpDmemBase + (dpCurrent_ & 0x0FF8U);
        return read64(dmemAddress, command);
    }
    return read64(dpCurrent_, command);
}

bool Bus::readDpCommandWords(std::uint64_t* words, std::size_t count) noexcept {
    if (words == nullptr || count == 0U ||
        (dpStatus_ & kDpFreeze) != 0U || dpCurrent_ > dpEnd_ ||
        (dpCurrent_ & 7U) != 0U ||
        count > static_cast<std::size_t>((dpEnd_ - dpCurrent_) / 8U) ||
        count > static_cast<std::size_t>(UINT32_MAX / 8U))
        return false;

    const std::uint64_t byteCount = static_cast<std::uint64_t>(count) * 8U;
    if (!dpXbusDmemDma_ &&
        static_cast<std::uint64_t>(dpCurrent_) + byteCount > Rdram::kSize)
        return false;

    // Validate the complete range before writing output or moving the cursor.
    // XBUS accesses wrap inside the 4 KiB SP DMEM window.
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t address = dpXbusDmemDma_
            ? kSpDmemBase + ((dpCurrent_ + static_cast<std::uint32_t>(i * 8U)) & 0x0FF8U)
            : dpCurrent_ + static_cast<std::uint32_t>(i * 8U);
        std::uint64_t value = 0;
        if (!read64(address, value)) return false;
        words[i] = value;
    }

    dpCurrent_ += static_cast<std::uint32_t>(byteCount);
    return true;
}

bool Bus::readDpCommand(std::uint64_t& command) noexcept {
    return readDpCommandWords(&command, 1U);
}

bool Bus::readDpRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kDpStart: value = dpStart_; return true;
    case kDpEnd: value = dpEnd_; return true;
    case kDpCurrent: value = dpCurrent_; return true;
    case kDpStatus: value = dpStatus_; return true;
    case kDpClock: value = dpClock_; return true;
    case kDpBufferBusy: value = dpBufferBusy_; return true;
    case kDpPipeBusy: value = dpPipeBusy_; return true;
    case kDpTmem: value = dpTmem_; return true;
    default: return false;
    }
}

bool Bus::writeDpRegister(std::uint32_t address, std::uint32_t value) noexcept {
    switch (address) {
    case kDpStart:
        dpStart_ = value & 0x00FFFFF8U;
        dpCurrent_ = dpStart_;
        return true;
    case kDpEnd:
        // Publish the exclusive end address; the RDP pulls commands through readDpCommand().
        dpEnd_ = value & 0x00FFFFF8U;
        return true;
    case kDpCurrent:
    case kDpClock:
    case kDpBufferBusy:
    case kDpPipeBusy:
    case kDpTmem:
        return true; // Read-only hardware registers ignore writes.
    case kDpStatus:
        if ((value & (1U << 0U)) != 0U) dpXbusDmemDma_ = false;
        if ((value & (1U << 1U)) != 0U) dpXbusDmemDma_ = true;
        dpStatus_ = (dpStatus_ & ~kDpXbusDmemDma) |
            (dpXbusDmemDma_ ? kDpXbusDmemDma : 0U);
        if ((value & (1U << 2U)) != 0U) dpStatus_ &= ~kDpFreeze;
        if ((value & (1U << 3U)) != 0U) dpStatus_ |= kDpFreeze;
        if ((value & (1U << 4U)) != 0U) dpStatus_ &= ~kDpFlush;
        if ((value & (1U << 5U)) != 0U) dpStatus_ |= kDpFlush;
        if ((value & (1U << 6U)) != 0U) dpTmem_ = 0;
        if ((value & (1U << 7U)) != 0U) dpPipeBusy_ = 0;
        if ((value & (1U << 8U)) != 0U) dpBufferBusy_ = 0;
        if ((value & (1U << 9U)) != 0U) dpClock_ = 0;
        return true;
    default:
        return false;
    }
}

bool Bus::readSiRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kSiDramAddr:
        value = siDramAddr_;
        return true;
    case kSiStatus:
        value = siStatus_;
        return true;
    default:
        return false;
    }
}

bool Bus::writeSiRegister(std::uint32_t address, std::uint32_t value) noexcept {
    switch (address) {
    case kSiDramAddr:
        siDramAddr_ = value & 0x00FFFFFFU;
        return true;
    case kSiPifAddrRd64b:
        (void)value;
        return performSiDma(true);
    case kSiPifAddrWr64b:
        (void)value;
        return performSiDma(false);
    case kSiStatus:
        // Any write acknowledges the SI interrupt and DMA error flags.
        (void)value;
        siStatus_ &= ~(kSiStatusInterrupt | kSiStatusDmaError);
        setMiInterrupt(1U, false);
        return true;
    default:
        return false;
    }
}

bool Bus::performSiDma(bool pifToRdram) noexcept {
    constexpr std::uint32_t kDramAddressMask = 0x00FFFFFFU;
    if ((siStatus_ & (kSiStatusDmaBusy | kSiStatusReadBusy)) != 0U) {
        siStatus_ |= kSiStatusDmaError;
        return false;
    }

    const std::uint32_t dramAddress = siDramAddr_ & kDramAddressMask;
    if ((dramAddress & 7U) != 0U ||
        static_cast<std::uint64_t>(dramAddress) + kSiDmaSize > Rdram::kSize) {
        siStatus_ |= kSiStatusDmaError;
        return false;
    }

    std::array<std::uint8_t, kSiDmaSize> transfer{};
    siStatus_ |= kSiStatusDmaBusy;
    if (pifToRdram) {
        transfer = pifRam_;
        for (std::size_t i = 0; i < transfer.size(); ++i) {
            if (!write8(dramAddress + static_cast<std::uint32_t>(i), transfer[i])) {
                siStatus_ &= ~kSiStatusDmaBusy;
                siStatus_ |= kSiStatusDmaError;
                return false;
            }
        }
    } else {
        for (std::size_t i = 0; i < transfer.size(); ++i) {
            if (!read8(dramAddress + static_cast<std::uint32_t>(i), transfer[i])) {
                siStatus_ &= ~kSiStatusDmaBusy;
                siStatus_ |= kSiStatusDmaError;
                return false;
            }
        }
        pifRam_ = transfer;
    }

    siStatus_ &= ~(kSiStatusDmaBusy | kSiStatusDmaError);
    siStatus_ |= kSiStatusInterrupt;
    setMiInterrupt(1U, true);
    return true;
}

bool Bus::readPiRegister(std::uint32_t address, std::uint32_t& value) const noexcept {
    switch (address) {
    case kPiDramAddr: value = piDramAddr_; return true;
    case kPiCartAddr: value = piCartAddr_; return true;
    case kPiReadLength: value = piReadLength_; return true;
    case kPiWriteLength: value = piWriteLength_; return true;
    case kPiStatus: value = piStatus_; return true;
    case kPiDomain1Latency: value = piDomainTiming_[0]; return true;
    case kPiDomain1Pulse: value = piDomainTiming_[1]; return true;
    case kPiDomain1Page: value = piDomainTiming_[2]; return true;
    case kPiDomain1Release: value = piDomainTiming_[3]; return true;
    case kPiDomain2Latency: value = piDomainTiming_[4]; return true;
    case kPiDomain2Pulse: value = piDomainTiming_[5]; return true;
    case kPiDomain2Page: value = piDomainTiming_[6]; return true;
    case kPiDomain2Release: value = piDomainTiming_[7]; return true;
    default: return false;
    }
}

bool Bus::writePiRegister(std::uint32_t address, std::uint32_t value) noexcept {
    switch (address) {
    case kPiDramAddr:
        piDramAddr_ = value & 0x00FFFFFFU;
        return true;
    case kPiCartAddr:
        piCartAddr_ = value;
        return true;
    case kPiReadLength:
        // PI_RD_LEN transfers from RDRAM toward the cartridge bus. This
        // implementation models read-only ROM and deliberately rejects writes.
        piReadLength_ = value & 0x00FFFFFFU;
        piStatus_ |= kPiStatusError;
        return false;
    case kPiWriteLength:
        piWriteLength_ = value & 0x00FFFFFFU;
        if (!performPiCartridgeToRdramDma(piWriteLength_)) {
            piStatus_ |= kPiStatusError;
            return false;
        }
        return true;
    case kPiStatus:
        if ((value & 1U) != 0U) {
            piStatus_ &= ~(kPiStatusDmaBusy | kPiStatusIoBusy | kPiStatusError);
        }
        if ((value & 2U) != 0U) {
            piStatus_ &= ~kPiStatusInterrupt;
            setMiInterrupt(4U, false);
        }
        return true;
    case kPiDomain1Latency: piDomainTiming_[0] = value & 0xFFU; return true;
    case kPiDomain1Pulse: piDomainTiming_[1] = value & 0xFFU; return true;
    case kPiDomain1Page: piDomainTiming_[2] = value & 0x0FU; return true;
    case kPiDomain1Release: piDomainTiming_[3] = value & 0x03U; return true;
    case kPiDomain2Latency: piDomainTiming_[4] = value & 0xFFU; return true;
    case kPiDomain2Pulse: piDomainTiming_[5] = value & 0xFFU; return true;
    case kPiDomain2Page: piDomainTiming_[6] = value & 0x0FU; return true;
    case kPiDomain2Release: piDomainTiming_[7] = value & 0x03U; return true;
    default: return false;
    }
}

bool Bus::performPiCartridgeToRdramDma(std::uint32_t lengthRegister) noexcept {
    const std::uint64_t length = static_cast<std::uint64_t>(lengthRegister) + 1U;
    ++piDmaAttemptCount_;
    piDmaLastDramAddress_ = piDramAddr_;
    piDmaLastCartAddress_ = piCartAddr_;
    piDmaLastLength_ = length <= 0xFFFFFFFFULL
        ? static_cast<std::uint32_t>(length) : 0xFFFFFFFFU;
    piDmaLastBytesCopied_ = 0;
    piDmaLastFailure_ = 0;
    // Failure codes: 1=RDRAM alignment, 2=cart alignment, 3=odd length,
    // 4=cart address below ROM, 5=RDRAM start out of range,
    // 6=RDRAM end out of range, 7=ROM range, 8=RDRAM write failed.
    if ((piDramAddr_ & 7U) != 0U) piDmaLastFailure_ = 1U;
    else if ((piCartAddr_ & 1U) != 0U) piDmaLastFailure_ = 2U;
    else if ((length & 1U) != 0U) piDmaLastFailure_ = 3U;
    else if (piCartAddr_ < kCartridgeBase) piDmaLastFailure_ = 4U;
    else if (piDramAddr_ >= Rdram::kSize) piDmaLastFailure_ = 5U;
    else if (static_cast<std::uint64_t>(piDramAddr_) + length > Rdram::kSize)
        piDmaLastFailure_ = 6U;
    if (piDmaLastFailure_ != 0U) {
        recordPiDmaHistory();
        return false;
    }
    const std::uint64_t cartridgeOffset =
        static_cast<std::uint64_t>(piCartAddr_) - kCartridgeBase;
    if (cartridgeOffset + length > cartridge_.size()) {
        piDmaLastFailure_ = 7U;
        recordPiDmaHistory();
        return false;
    }

    piStatus_ |= kPiStatusDmaBusy | kPiStatusIoBusy;
    for (std::uint64_t i = 0; i < length; ++i) {
        if (!write8(piDramAddr_ + static_cast<std::uint32_t>(i),
                    cartridge_[static_cast<std::size_t>(cartridgeOffset + i)])) {
            piStatus_ &= ~(kPiStatusDmaBusy | kPiStatusIoBusy);
            piDmaLastFailure_ = 8U;
            recordPiDmaHistory();
            return false;
        }
        ++piDmaLastBytesCopied_;
    }
    piDramAddr_ = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(piDramAddr_) + length) & 0x00FFFFFFU;
    piCartAddr_ = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(piCartAddr_) + length);
    piStatus_ &= ~(kPiStatusDmaBusy | kPiStatusIoBusy | kPiStatusError);
    piStatus_ |= kPiStatusInterrupt;
    ++piDmaSuccessCount_;
    setMiInterrupt(4U, true);
    recordPiDmaHistory();
    return true;
}

void Bus::recordPiDmaHistory() noexcept {
    piDmaHistory_[piDmaHistoryNext_] = PiDmaSnapshot{
        piDmaLastDramAddress_, piDmaLastCartAddress_, piDmaLastLength_,
        piDmaLastBytesCopied_, piDmaLastFailure_};
    piDmaHistoryNext_ = (piDmaHistoryNext_ + 1U) % kPiDmaHistoryCount;
    if (piDmaHistorySize_ < kPiDmaHistoryCount) ++piDmaHistorySize_;
}

bool Bus::readPiDmaHistory(std::size_t index, PiDmaSnapshot& output) const noexcept {
    if (index >= piDmaHistorySize_) return false;
    const std::size_t oldest =
        (piDmaHistoryNext_ + kPiDmaHistoryCount - piDmaHistorySize_) %
        kPiDmaHistoryCount;
    output = piDmaHistory_[(oldest + index) % kPiDmaHistoryCount];
    return true;
}

void Bus::setMiInterrupt(unsigned source, bool asserted) noexcept {
    if (source >= 6U) return;
    const std::uint32_t bit = 1U << source;
    if (asserted) miInterrupt_ |= bit;
    else miInterrupt_ &= ~bit;
}

std::uint32_t Bus::miInterruptMask() const noexcept { return miInterruptMask_; }

bool Bus::miInterruptPending() const noexcept {
    return (miInterrupt_ & miInterruptMask_) != 0;
}

// The existing CPU core advances CP0 Count once per emulated instruction.
// Use that modeled tick as the timing source until per-instruction cycle costs
// are implemented. NTSC VI/CP0 ratio is 1428/1375 VI clocks per Count tick.
void Bus::advanceViCountTicks(std::uint64_t countTicks) noexcept {
    constexpr std::uint64_t kViClocksNumerator = 1428U;
    constexpr std::uint64_t kCountTicksDenominator = 1375U;
    const std::uint64_t horizontalTotal =
        static_cast<std::uint64_t>(viRegisters_[7] & 0x0FFFU) + 1U;
    const std::uint64_t verticalTotal =
        static_cast<std::uint64_t>(viRegisters_[6] & 0x03FFU) + 1U;
    if (horizontalTotal == 1U || verticalTotal == 1U || countTicks == 0U) return;

    // Split multiplication to avoid overflowing on long-running sessions.
    const std::uint64_t whole = countTicks / kCountTicksDenominator;
    const std::uint64_t remainder = countTicks % kCountTicksDenominator;
    const std::uint64_t viClocks = whole * kViClocksNumerator +
        (remainder * kViClocksNumerator + viClockRemainder_) /
            kCountTicksDenominator;
    viClockRemainder_ =
        (remainder * kViClocksNumerator + viClockRemainder_) %
            kCountTicksDenominator;

    viLineClock_ += viClocks;
    while (viLineClock_ >= horizontalTotal) {
        viLineClock_ -= horizontalTotal;
        const std::uint32_t current = viRegisters_[4];
        const std::uint32_t next = current + 2U;
        viRegisters_[4] = next > viRegisters_[6]
            ? next - static_cast<std::uint32_t>(verticalTotal)
            : next;
        if (viRegisters_[4] == viRegisters_[3]) setMiInterrupt(3U, true);
    }
}

Rdram& Bus::rdram() noexcept { return rdram_; }
const Rdram& Bus::rdram() const noexcept { return rdram_; }

} // namespace m64plus::n64
