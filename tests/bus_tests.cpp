#include "n64/bus.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

using m64plus::n64::Bus;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}


void testAiRegisterWindowAndStatusAcknowledge() {
    Bus bus;
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.region(Bus::kAiStatus) == m64plus::n64::BusRegion::AiRegisters,
            "AI register window is mapped");
    require(bus.read32(Bus::kAiStatus, value) && value == 0U,
            "AI status resets to idle");
    require(bus.write32(Bus::kAiDramAddr, 0x0012345FU),
            "AI DRAM address accepts register write");
    require(bus.read32(Bus::kAiDramAddr, value) && value == 0x00123458U,
            "AI DRAM address is aligned to eight bytes");
    require(bus.write32(Bus::kAiLength, 0x12345U),
            "AI length register accepts write");
    require(bus.read32(Bus::kAiLength, value) && value == 0x12340U,
            "AI length is aligned and masked");
    require(bus.write32(Bus::kAiControl, 3U) &&
            bus.read32(Bus::kAiControl, value) && value == 1U,
            "AI control exposes only the enable bit");
    require(bus.write32(Bus::kAiDacRate, 0xFFFFFFFFU) &&
            bus.read32(Bus::kAiDacRate, value) && value == 0x3FFFU,
            "AI DAC rate is masked to fourteen bits");
    require(bus.write32(Bus::kAiBitRate, 0xFFFFFFFFU) &&
            bus.read32(Bus::kAiBitRate, value) && value == 0xFU,
            "AI bit rate is masked to four bits");
    require(bus.write32(Bus::kAiStatus, 0U),
            "AI status write acknowledges without a bus error");
    require(bus.read32(Bus::kAiStatus, value) &&
            value == Bus::kAiStatusDmaBusy,
            "AI status acknowledge preserves busy while FIFO still has samples");
    std::int16_t drainedSamples[4096]{};
    while (bus.readAiSamples(drainedSamples, 4096U) == 4096U) {}
    require(bus.read32(Bus::kAiStatus, value) && value == 0U,
            "AI DMA becomes idle after the queued samples are consumed");
    require(bus.region(Bus::kAiBase + 0x18U) == m64plus::n64::BusRegion::Unmapped,
            "AI mapping stops after the six defined registers");
    bus.reset();
    require(bus.read32(Bus::kAiDramAddr, value) && value == 0U &&
            bus.read32(Bus::kAiStatus, value) && value == 0U,
            "AI registers return to reset values");
}

void testMiInitAndRdramModeCommands() {
    Bus bus;
    std::uint32_t value = 0U;
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "MI_SET_INIT enters init mode with length 15");
    require(bus.read32(Bus::kMiMode, value) &&
            value == (Bus::kMiInitMode | 15U),
            "MI_MODE exposes init state and init length");

    require(bus.write32(Bus::kMiMode, Bus::kMiClearRdram),
            "MI_CLR_RDRAM selects normal register access");
    require(bus.read32(Bus::kMiMode, value) &&
            (value & Bus::kMiRdramMode) == 0U,
            "MI_CLR_RDRAM clears readable RDRAM mode");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetRdram),
            "MI_SET_RDRAM selects RDRAM register access");
    require(bus.read32(Bus::kMiMode, value) &&
            (value & Bus::kMiRdramMode) != 0U &&
            (value & Bus::kMiInitMode) != 0U,
            "MI_SET_RDRAM sets RDRAM mode without dropping active init mode");

    require(bus.write32(Bus::kMiMode, Bus::kMiClearEbus),
            "MI_CLR_EBUS clears EBUS test mode");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetEbus),
            "MI_SET_EBUS enables EBUS test mode");
    require(bus.read32(Bus::kMiMode, value) &&
            (value & Bus::kMiEbusMode) != 0U,
            "MI_MODE exposes EBUS test state");

    require(bus.write32(Bus::kMiMode, Bus::kMiInitMode),
            "MI_CLR_INIT exits init mode");
    require(bus.read32(Bus::kMiMode, value) &&
            (value & Bus::kMiInitMode) == 0U,
            "MI_CLR_INIT clears init state");
}

void testRiRegisterWindowAndCurrentControlLatch() {
    Bus bus;
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.region(Bus::kRiMode) == m64plus::n64::BusRegion::RiRegisters,
            "RI registers have a dedicated bus region");
    require(bus.read32(Bus::kRiSelect, value) && value == 0U,
            "RI_SELECT starts at zero so IPL3 does not take the NMI path");
    require(bus.write32(Bus::kRiConfig, 0x40U) &&
            bus.read32(Bus::kRiConfig, value) && value == 0x40U,
            "RI_CONFIG stores the automatic current-control setting");
    require(bus.write32(Bus::kRiCurrentLoad, 0U) &&
            bus.read32(Bus::kRiCurrentLoad, value) && value == 0x6U,
            "RI_CURRENT_LOAD exposes the hardware mixed-bit readback");
    require(bus.write32(Bus::kRiSelect, 0x14U) &&
            bus.read32(Bus::kRiSelect, value) && value == 0x14U,
            "RI_SELECT stores receive and transmit selection");
    require(bus.write32(Bus::kRiMode, 0x0EU) &&
            bus.read32(Bus::kRiMode, value) && value == 0x0EU,
            "RI_MODE stores standby and stop-active flags");
    require(bus.write32(Bus::kRiRefresh, 0x45678U) &&
            bus.read32(Bus::kRiRefresh, value) && value == 0x45678U,
            "RI_REFRESH stores refresh configuration");
    require(bus.write32(Bus::kRiLatency, 0xFU) &&
            bus.read32(Bus::kRiLatency, value) && value == 0xFU,
            "RI_LATENCY stores DMA latency");
    require(bus.read32(Bus::kRiReadError, value) && value == 0U,
            "RI read-error status starts clear");
    require(bus.write32(Bus::kRiWriteError, 0xFFFFFFFFU),
            "RI_WERROR accepts write-to-clear");
    require(!bus.read32(Bus::kRiBase + 0x20U, value),
            "undefined RI register offsets remain unmapped");
    bus.reset();
    require(bus.read32(Bus::kRiSelect, value) && value == 0U,
            "RI reset clears selected device state");
}

void testRdramRegisterWindowsAndMiReadGate() {
    Bus bus;
    std::uint32_t value = 0U;
    constexpr std::uint32_t base = Bus::kRdramRegisterBase;
    constexpr std::uint32_t firstResponder = base + 0x8000U; // select 0x20
    require(bus.region(base) == m64plus::n64::BusRegion::RdramRegisters,
            "RDRAM register window has a dedicated bus region");

    // RDRAM register access is controlled by the RI current-load/select handshake.
    require(bus.write32(Bus::kRiCurrentLoad, 0U), "latch RI current control");
    require(bus.write32(Bus::kRiSelect, 0x14U), "select active RDRAM interface");

    // Match IPL3: configure the power-on write delay using MI's repeated write.
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "arm 16-byte initialization write");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDelay,
                        0x00080000U),
            "broadcast repeated delay initialization to physical chips");

    // IPL3 broadcasts DEVICE_ID 0x80000000, which decodes to selector 0x20.
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDeviceId,
                        0x80000000U),
            "broadcast the initial IPL3 device ID to all present chips");

    // IPL3 selects the first responder at 0x20, moves it to ID 0, then
    // accesses its module window through selector 0.
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0U),
            "assign the first IPL3 device ID through selector 0x20");
    require(bus.write32(base + Bus::kRdramMode, 1U << 25U),
            "enable first physical RDRAM chip through selector zero");
    require(bus.read32(base + Bus::kRdramDeviceType, value) &&
            value == 0xB4190010U,
            "first IPL3-selected chip reports its device type");
    require(bus.read32(base + Bus::kRdramDeviceManufacturer, value) &&
            value == Bus::kRdramManufacturerNec,
            "enabled chip reports NEC manufacturer ID");

    // Ares models auto-current as a latched CC value, not as a fixed power-on
    // constant. IPL3 reads this value back while converting manual CC to auto.
    constexpr std::uint32_t autoMode =
        (1U << 31U) | (1U << 25U) | (1U << 6U) |
        (1U << 15U) | (1U << 22U);
    require(bus.write32(base + Bus::kRdramMode, autoMode),
            "program automatic RDRAM current-control value");
    std::uint32_t expectedCci = 0U;
    expectedCci |= ((autoMode >> 6U) & 1U) << 0U;
    expectedCci |= ((autoMode >> 14U) & 1U) << 1U;
    expectedCci |= ((autoMode >> 22U) & 1U) << 2U;
    expectedCci |= ((autoMode >> 7U) & 1U) << 3U;
    expectedCci |= ((autoMode >> 15U) & 1U) << 4U;
    expectedCci |= ((autoMode >> 23U) & 1U) << 5U;
    expectedCci ^= 0x3FU;
    const std::uint32_t encodedValue = expectedCci ^ 0x3FU;
    std::uint32_t encodedCci = 0U;
    encodedCci |= ((encodedValue >> 0U) & 1U) << 6U;
    encodedCci |= ((encodedValue >> 1U) & 1U) << 14U;
    encodedCci |= ((encodedValue >> 2U) & 1U) << 22U;
    encodedCci |= ((encodedValue >> 3U) & 1U) << 7U;
    encodedCci |= ((encodedValue >> 4U) & 1U) << 15U;
    encodedCci |= ((encodedValue >> 5U) & 1U) << 23U;
    const std::uint32_t expectedMode =
        ((autoMode & ~0x00C0C0C0U) | encodedCci) ^ 0xC0C0C0C0U;
    require(bus.read32(base + Bus::kRdramMode, value) && value == expectedMode,
            "automatic RDRAM current-control value reads back its programmed CC");

    // The next IPL3 iteration still selects 0x20, so it reaches the next
    // disabled chip; that chip is moved to ID 2 and enabled at window +0x800.
    constexpr std::uint32_t secondChip = base + 0x800U;
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0x08000000U),
            "assign DEVICE_ID 2 to the next disabled physical chip");
    require(bus.write32(secondChip + Bus::kRdramMode, 1U << 25U),
            "enable second physical RDRAM chip through selector two");
    require(bus.read32(secondChip + Bus::kRdramDeviceType, value) &&
            value == 0xB4190010U,
            "second IPL3-selected chip reports its device type");
    require(bus.read32(base + 4U * Bus::kRdramModuleStride +
                       Bus::kRdramDeviceType, value) && value == 0U,
            "unpopulated chip slots do not respond");

    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramRefRow, 0x55U),
            "broadcast RDRAM refresh-row configuration");
    require(bus.read32(base + Bus::kRdramDeviceType, value) &&
            value == 0xB4190010U,
            "broadcast configuration does not disable selected chips");
    require(bus.rdram().size() == 8U * 1024U * 1024U,
            "RDRAM backing store remains 8 MiB for current expansion-capable model");
    bus.reset();
    require(bus.read32(base + Bus::kRdramDeviceType, value) && value == 0U,
            "RDRAM chips return disabled after reset");
}
void testRdramCurrentControlAffectsMemoryReadback() {
    Bus bus;
    constexpr std::uint32_t base = Bus::kRdramRegisterBase;
    constexpr std::uint32_t firstResponder = base + 0x8000U;
    require(bus.write32(Bus::kRiCurrentLoad, 0U), "latch RI current control for CC test");
    require(bus.write32(Bus::kRiSelect, 0x14U), "activate RI for CC test");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "arm repeated delay write for CC test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDelay, 0x00080000U),
            "initialize RDRAM write delay for CC test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDeviceId, 0x80000000U),
            "broadcast initial RDRAM device ID for CC test");
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0U),
            "assign physical chip zero for CC test");

    const auto modeForCci = [](std::uint32_t cci) {
        const std::uint32_t encoded = cci ^ 0x3FU;
        std::uint32_t mode = 1U << 25U;
        mode |= ((encoded >> 0U) & 1U) << 6U;
        mode |= ((encoded >> 1U) & 1U) << 14U;
        mode |= ((encoded >> 2U) & 1U) << 22U;
        mode |= ((encoded >> 3U) & 1U) << 7U;
        mode |= ((encoded >> 4U) & 1U) << 15U;
        mode |= ((encoded >> 5U) & 1U) << 23U;
        return mode;
    };

    require(bus.write32(base + Bus::kRdramMode, modeForCci(0U)),
            "enable chip with deliberately insufficient manual CC");
    require(bus.write32(0U, 0xFFFFFFFFU), "write calibration pattern at CC zero");
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.read32(0U, value) && value == 0U,
            "CC below the low threshold loses all read data during calibration");

    require(bus.write32(base + Bus::kRdramMode, modeForCci(14U)),
            "raise manual CC to the stable threshold");
    require(bus.read32(0U, value) && value == 0xFFFFFFFFU,
            "CC at the stable threshold preserves all written bits");
}

void testMiVersionRegisterReportsRcpRevision() {
    Bus bus;
    std::uint32_t value = 0U;
    require(bus.read32(Bus::kMiVersion, value),
            "MI_VERSION register is readable");
    require(value == 0x02020102U,
            "MI_VERSION reports the N64 RCP revision");
    require(bus.write32(Bus::kMiVersion, 0xFFFFFFFFU),
            "writes to read-only MI_VERSION are ignored");
    require(bus.read32(Bus::kMiVersion, value) && value == 0x02020102U,
            "MI_VERSION remains unchanged after a write");
}

void testMiModeAcknowledgesOnlyDpInterrupt() {
    Bus bus;
    constexpr std::uint32_t dpSource = 1U << 5U;
    constexpr std::uint32_t spSource = 1U << 0U;
    constexpr std::uint32_t enableDp = 1U << 11U;
    constexpr std::uint32_t enableSp = 1U << 1U;

    bus.setMiInterrupt(5U, true);
    bus.setMiInterrupt(0U, true);
    require(bus.write32(Bus::kMiInterruptMask, enableDp | enableSp),
            "enable DP and SP interrupt sources");
    require(bus.miInterruptPending(),
            "DP and SP interrupts are pending before MI_MODE acknowledgement");

    require(bus.write32(Bus::kMiMode, 1U << 11U),
            "MI_MODE bit 11 acknowledges the DP interrupt");
    std::uint32_t pending = 0U;
    require(bus.read32(Bus::kMiInterrupt, pending),
            "read MI interrupt register after DP acknowledgement");
    require((pending & dpSource) == 0U,
            "MI_MODE DP acknowledgement clears the DP interrupt source");
    require((pending & spSource) != 0U,
            "MI_MODE DP acknowledgement preserves the unrelated SP interrupt");
    require(bus.miInterruptPending(),
            "unrelated enabled SP interrupt remains pending");
}

void testMiInterruptRegisterReflectsSourcesAndIsReadOnly() {
    Bus bus;
    std::uint32_t pending = 0U;
    for (unsigned source = 0U; source < 6U; ++source) {
        const std::uint32_t sourceBit = 1U << source;
        bus.setMiInterrupt(source, true);
        require(bus.read32(Bus::kMiInterrupt, pending),
                "MI interrupt register is readable");
        require((pending & sourceBit) != 0U,
                "MI interrupt register exposes asserted source");
        bus.setMiInterrupt(source, false);
        require(bus.read32(Bus::kMiInterrupt, pending) &&
                (pending & sourceBit) == 0U,
                "MI interrupt register clears deasserted source");
    }
    require(bus.write32(Bus::kMiInterrupt, 0xFFFFFFFFU),
            "writes to read-only MI interrupt register are ignored");
    require(bus.read32(Bus::kMiInterrupt, pending) && pending == 0U,
            "MI interrupt register remains clear after ignored write");
}

void testMiInterruptSourcesRemainIndependent() {
    Bus bus;
    constexpr std::uint32_t source0 = 1U << 0U;
    constexpr std::uint32_t source2 = 1U << 2U;
    constexpr std::uint32_t setMask0 = 1U << 1U;
    constexpr std::uint32_t setMask2 = 1U << 5U;
    constexpr std::uint32_t clearMask0 = 1U << 0U;

    bus.setMiInterrupt(0U, true);
    bus.setMiInterrupt(2U, true);
    std::uint32_t pending = 0U;
    require(bus.read32(Bus::kMiInterrupt, pending) &&
            pending == (source0 | source2),
            "multiple MI interrupt sources can remain asserted together");

    require(bus.write32(Bus::kMiInterruptMask, setMask0),
            "enable only first asserted MI source");
    require(bus.miInterruptPending(),
            "one enabled source makes combined MI interrupt pending");
    require(bus.write32(Bus::kMiInterruptMask, clearMask0),
            "disable first MI source without acknowledging it");
    require(!bus.miInterruptPending(),
            "masked second source does not trigger combined pending state");
    require(bus.read32(Bus::kMiInterrupt, pending) &&
            pending == (source0 | source2),
            "mask changes do not clear asserted interrupt sources");

    require(bus.write32(Bus::kMiInterruptMask, setMask2),
            "enable second asserted MI source");
    require(bus.miInterruptPending(),
            "second source independently triggers pending state");
    bus.setMiInterrupt(0U, false);
    require(bus.miInterruptPending(),
            "deasserting first source does not clear enabled second source");
    bus.setMiInterrupt(2U, false);
    require(!bus.miInterruptPending(),
            "combined pending state clears after all enabled sources deassert");
}

void testMiInterruptMaskSetAndClearCommands() {
    Bus bus;
    std::uint32_t mask = 0U;
    for (unsigned source = 0U; source < 6U; ++source) {
        const std::uint32_t sourceBit = 1U << source;
        const std::uint32_t setCommand = 1U << (source * 2U + 1U);
        const std::uint32_t clearCommand = 1U << (source * 2U);
        bus.setMiInterrupt(source, true);
        require(bus.write32(Bus::kMiInterruptMask, setCommand),
                "MI interrupt mask accepts per-source set command");
        require(bus.read32(Bus::kMiInterruptMask, mask) &&
                (mask & sourceBit) != 0U,
                "MI interrupt mask enables selected source");
        require(bus.miInterruptPending(),
                "enabled asserted MI source becomes pending");
        require(bus.write32(Bus::kMiInterruptMask, clearCommand),
                "MI interrupt mask accepts per-source clear command");
        require(bus.read32(Bus::kMiInterruptMask, mask) &&
                (mask & sourceBit) == 0U,
                "MI interrupt mask disables selected source");
        require(!bus.miInterruptPending(),
                "disabled MI source is not reported pending");
        bus.setMiInterrupt(source, false);
    }
}


void testMiResetClearsInterruptSourcesAndMasks() {
    Bus bus;
    constexpr std::uint32_t spSource = 1U << 0U;
    constexpr std::uint32_t piSource = 1U << 4U;
    constexpr std::uint32_t enableSp = 1U << 1U;
    constexpr std::uint32_t enablePi = 1U << 9U;

    bus.setMiInterrupt(0U, true);
    bus.setMiInterrupt(4U, true);
    require(bus.write32(Bus::kMiInterruptMask, enableSp | enablePi),
            "enable SP and PI interrupts before reset");
    require(bus.miInterruptPending(),
            "enabled SP and PI sources assert combined interrupt before reset");

    bus.reset();

    std::uint32_t value = 0U;
    require(bus.read32(Bus::kMiInterrupt, value) && value == 0U,
            "MI reset clears all asserted interrupt sources");
    require(bus.read32(Bus::kMiInterruptMask, value) && value == 0U,
            "MI reset disables all interrupt masks");
    require(!bus.miInterruptPending(),
            "MI reset deasserts combined interrupt output");

    bus.setMiInterrupt(0U, true);
    require(!bus.miInterruptPending(),
            "an asserted source remains masked after reset");
    require(bus.read32(Bus::kMiInterrupt, value) && value == spSource,
            "new SP source can assert after reset");
    require((value & piSource) == 0U,
            "stale PI source does not survive reset");
}


void testViRegisterWindowAndCurrentRead() {
    Bus bus;
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.region(Bus::kViCurrent) == m64plus::n64::BusRegion::ViRegisters,
            "VI_CURRENT belongs to the Video Interface bus region");
    require(bus.read32(Bus::kViCurrent, value) && value == 0U,
            "VI_CURRENT is readable with deterministic reset scanline");
    require(bus.write32(Bus::kViCurrent, 0x12345678U),
            "writes to read-only VI_CURRENT are ignored");
    require(bus.read32(Bus::kViCurrent, value) && value == 0U,
            "VI_CURRENT remains hardware-owned after a write");
    require(bus.write32(Bus::kViStatus, 0x00000003U) &&
            bus.read32(Bus::kViStatus, value) && value == 0x00000003U,
            "VI_STATUS stores display configuration");
    require(bus.write32(Bus::kViOrigin, 0x00123450U) &&
            bus.read32(Bus::kViOrigin, value) && value == 0x00123450U,
            "VI_ORIGIN stores framebuffer origin");
    require(bus.write32(Bus::kViWidth, 320U) &&
            bus.read32(Bus::kViWidth, value) && value == 320U,
            "VI_WIDTH stores horizontal framebuffer width");
    require(bus.read32(Bus::kViYScale, value) && value == 0U,
            "last VI register is inside the mapped register window");
    require(!bus.read32(Bus::kViBase + 0x38U, value),
            "address immediately after VI register window remains unmapped");
    bus.reset();
    require(bus.read32(Bus::kViStatus, value) && value == 0U,
            "VI reset clears display configuration");
}

void testDpRegisterWindow() {
    Bus bus;
    std::uint32_t value = 0;
    require(bus.region(Bus::kDpStart) == m64plus::n64::BusRegion::DpRegisters,
            "DPC registers have a dedicated bus region");
    require(bus.write32(Bus::kDpStart, 0x00123457U), "write DPC_START");
    require(bus.read32(Bus::kDpStart, value) && value == 0x00123450U,
            "DPC_START is eight-byte aligned");
    require(bus.read32(Bus::kDpCurrent, value) && value == 0x00123450U,
            "DPC_START initializes DPC_CURRENT");
    require(bus.write32(Bus::kDpEnd, 0x00123807U), "write DPC_END");
    require(bus.read32(Bus::kDpEnd, value) && value == 0x00123800U,
            "DPC_END stores aligned command-list end");
    require(bus.read32(Bus::kDpCurrent, value) && value == 0x00123450U,
            "writing DPC_END does not pretend RDP consumed commands");
    require(bus.write32(Bus::kDpStatus, 1U << 1U), "set DPC XBUS mode");
    require(bus.read32(Bus::kDpStatus, value) &&
            (value & Bus::kDpXbusDmemDma) != 0U, "DPC XBUS status set");
    require(bus.write32(Bus::kDpStatus, 1U << 0U), "clear DPC XBUS mode");
    require(bus.read32(Bus::kDpStatus, value) &&
            (value & Bus::kDpXbusDmemDma) == 0U, "DPC XBUS status cleared");
    require(bus.write32(Bus::kDpStatus, 1U << 3U), "freeze DPC");
    require(bus.read32(Bus::kDpStatus, value) &&
            (value & Bus::kDpFreeze) != 0U, "DPC freeze status set");
    require(bus.write32(Bus::kDpStatus, 1U << 2U), "unfreeze DPC");
    require(bus.read32(Bus::kDpStatus, value) &&
            (value & Bus::kDpFreeze) == 0U, "DPC freeze status cleared");
    require(bus.write32(Bus::kDpClock, 99U), "ignore write to read-only DPC clock");
    require(bus.read32(Bus::kDpClock, value) && value == 0U,
            "DPC clock remains read-only and zero without RDP");
    require(!bus.read32(Bus::kDpRegBase + 0x20U, value),
            "address after DPC register window remains unmapped");
}


void testDpCommandStreamFromRdramAndDmem() {
    Bus bus;
    std::uint64_t command = 0;
    require(bus.write64(0x200U, 0x123456789ABCDEF0ULL), "seed first RDP command in RDRAM");
    require(bus.write64(0x208U, 0xFEDCBA9876543210ULL), "seed second RDP command in RDRAM");
    require(bus.write32(Bus::kDpStart, 0x200U), "set DPC_START for RDRAM list");
    require(bus.write32(Bus::kDpEnd, 0x210U), "set DPC_END for RDRAM list");
    require(bus.dpCommandsRemaining() == 2U, "DPC reports two pending 64-bit commands");
    require(bus.readDpCommand(command) && command == 0x123456789ABCDEF0ULL,
            "DPC fetches first big-endian command from RDRAM");
    require(bus.dpCommandsRemaining() == 1U, "DPC advances by eight bytes");
    require(bus.readDpCommand(command) && command == 0xFEDCBA9876543210ULL,
            "DPC fetches second command from RDRAM");
    require(bus.dpCommandsRemaining() == 0U, "DPC reaches exclusive end address");
    require(!bus.readDpCommand(command), "DPC does not read beyond DPC_END");

    require(bus.write64(Bus::kSpDmemBase + 0x20U, 0x8877665544332211ULL),
            "seed command in SP DMEM");
    require(bus.write32(Bus::kDpStart, 0x20U), "set DPC_START for XBUS list");
    require(bus.write32(Bus::kDpEnd, 0x28U), "set DPC_END for XBUS list");
    require(bus.write32(Bus::kDpStatus, 1U << 1U), "enable XBUS DMEM DMA");
    require(bus.readDpCommand(command) && command == 0x8877665544332211ULL,
            "DPC fetches command from SP DMEM in XBUS mode");
    require(bus.dpCommandsRemaining() == 0U, "XBUS command advances DPC_CURRENT");

    require(bus.write32(Bus::kDpStart, 0x20U), "reset XBUS command cursor");
    require(bus.write32(Bus::kDpEnd, 0x28U), "republish XBUS command end");
    require(bus.write32(Bus::kDpStatus, 1U << 3U), "freeze DPC command stream");
    require(!bus.readDpCommand(command), "frozen DPC does not fetch commands");
    require(bus.dpCommandsRemaining() == 1U, "freeze preserves command cursor");
    require(bus.write32(Bus::kDpStatus, 1U << 2U), "unfreeze DPC command stream");
    require(bus.readDpCommand(command), "unfrozen DPC resumes command fetch");
}

void testDpMultiwordCommandIsAtomic() {
    Bus bus;
    constexpr std::uint64_t first = 0x2400000012345678ULL;
    constexpr std::uint64_t second = 0x9ABCDEF001020304ULL;
    require(bus.write64(0x300U, first), "seed first texture-rectangle word");
    require(bus.write64(0x308U, second), "seed second texture-rectangle word");
    require(bus.write32(Bus::kDpStart, 0x300U), "set DPC_START for partial command");
    require(bus.write32(Bus::kDpEnd, 0x308U), "publish only one word of command");

    std::uint64_t header = 0;
    require(bus.peekDpCommand(header) && header == first,
            "peek reads command header without consuming it");
    std::uint64_t words[2] = {0xAAAAAAAAAAAAAAAAULL, 0xBBBBBBBBBBBBBBBBULL};
    require(!bus.readDpCommandWords(words, 2U),
            "incomplete multiword command is not consumed");
    std::uint32_t current = 0;
    require(bus.read32(Bus::kDpCurrent, current) && current == 0x300U,
            "failed atomic read preserves DPC_CURRENT");
    require(words[0] == 0xAAAAAAAAAAAAAAAAULL &&
            words[1] == 0xBBBBBBBBBBBBBBBBULL,
            "failed atomic read does not modify output buffer");

    require(bus.write32(Bus::kDpEnd, 0x310U), "publish complete two-word command");
    require(bus.readDpCommandWords(words, 2U), "consume complete multiword command");
    require(words[0] == first && words[1] == second,
            "multiword command words preserve big-endian order");
    require(bus.read32(Bus::kDpCurrent, current) && current == 0x310U,
            "successful atomic read advances by full command length");
}

void testDramToSpAndSpToDram() {
    Bus bus;
    for (std::uint32_t i = 0; i < 16; ++i)
        require(bus.rdram().write8(0x100U + i, static_cast<std::uint8_t>(0xA0U + i)),
                "seed RDRAM");

    require(bus.write32(Bus::kSpMemAddr, 0x00000020U), "set SP DMEM address");
    require(bus.write32(Bus::kSpDramAddr, 0x100U), "set DRAM address");
    require(bus.write32(Bus::kSpReadLength, 7U), "trigger DRAM-to-SP DMA");
    for (std::uint32_t i = 0; i < 8; ++i) {
        std::uint8_t actual = 0;
        require(bus.read8(Bus::kSpDmemBase + 0x20U + i, actual), "read DMEM");
        require(actual == 0xA0U + i, "DRAM-to-SP copied bytes");
    }

    require(bus.write32(Bus::kSpMemAddr, 0x00000020U), "reset SP address");
    require(bus.write32(Bus::kSpDramAddr, 0x200U), "set destination DRAM address");
    require(bus.write32(Bus::kSpWriteLength, 7U), "trigger SP-to-DRAM DMA");
    for (std::uint32_t i = 0; i < 8; ++i) {
        std::uint8_t actual = 0;
        require(bus.rdram().read8(0x200U + i, actual), "read copied RDRAM");
        require(actual == 0xA0U + i, "SP-to-DRAM copied bytes");
    }
}


void testRdramWriteEpochTracksDirectAndSpDmaWrites() {
    Bus bus;
    const std::uint64_t initialEpoch = bus.rdram().writeEpoch();
    require(bus.rdram().write8(0x700U, 0xA5U),
            "direct RDRAM write succeeds for epoch test");
    const std::uint64_t directEpoch = bus.rdram().writeEpoch();
    require(directEpoch > initialEpoch,
            "direct RDRAM write advances reservation generation");

    require(bus.write8(Bus::kSpDmemBase + 0x40U, 0x5AU),
            "seed SP DMEM for DMA epoch test");
    require(bus.write32(Bus::kSpMemAddr, 0x40U),
            "set SP DMA source for epoch test");
    require(bus.write32(Bus::kSpDramAddr, 0x780U),
            "set RDRAM DMA destination for epoch test");
    require(bus.write32(Bus::kSpWriteLength, 0U),
            "trigger one-byte SP-to-RDRAM DMA");
    require(bus.rdram().writeEpoch() > directEpoch,
            "SP DMA write advances RDRAM reservation generation");
}

void testRowsAndSkip() {
    Bus bus;
    for (std::uint32_t i = 0; i < 24; ++i)
        require(bus.rdram().write8(0x300U + i, static_cast<std::uint8_t>(i + 1U)),
                "seed rows");

    require(bus.write32(Bus::kSpMemAddr, 0x40U), "set row destination");
    require(bus.write32(Bus::kSpDramAddr, 0x300U), "set row source");
    // Two 8-byte rows; skip 8 bytes in RDRAM between rows.
    require(bus.write32(Bus::kSpReadLength, 0x00801007U), "trigger row DMA");
    for (std::uint32_t i = 0; i < 8; ++i) {
        std::uint8_t first = 0, second = 0;
        require(bus.read8(Bus::kSpDmemBase + 0x40U + i, first), "read first row");
        require(bus.read8(Bus::kSpDmemBase + 0x48U + i, second), "read second row");
        require(first == i + 1U, "first row contents");
        require(second == i + 17U, "second row skips RDRAM gap");
    }
}

void testImemBankAndWrapping() {
    Bus bus;
    for (std::uint32_t i = 0; i < 8; ++i)
        require(bus.rdram().write8(0x500U + i, static_cast<std::uint8_t>(0xD0U + i)),
                "seed IMEM data");
    require(bus.write32(Bus::kSpMemAddr, 0x1FFCU), "select IMEM end");
    require(bus.write32(Bus::kSpDramAddr, 0x500U), "set IMEM DMA source");
    require(bus.write32(Bus::kSpReadLength, 7U), "DMA across DMEM/IMEM bank boundary");
    for (std::uint32_t i = 0; i < 4; ++i) {
        std::uint8_t actual = 0;
        require(bus.read8(Bus::kSpImemBase + 0xFFCU + i, actual), "read IMEM tail");
        require(actual == 0xD0U + i, "IMEM tail contents");
    }
    for (std::uint32_t i = 0; i < 4; ++i) {
        std::uint8_t actual = 0;
        require(bus.read8(Bus::kSpDmemBase + i, actual), "read wrapped DMEM");
        require(actual == 0xD4U + i, "DMA wraps to DMEM");
    }
}

void testSpStatusCommandBits() {
    Bus bus;
    std::uint32_t status = 0;

    require(bus.write32(Bus::kSpStatus, Bus::kSpSetSingleStep),
            "set SP single-step");
    require(bus.read32(Bus::kSpStatus, status), "read SP status after SSTEP set");
    require((status & Bus::kSpSingleStep) != 0U, "SSTEP status bit is set");

    require(bus.write32(Bus::kSpStatus, Bus::kSpClearSingleStep),
            "clear SP single-step");
    require(bus.read32(Bus::kSpStatus, status), "read SP status after SSTEP clear");
    require((status & Bus::kSpSingleStep) == 0U, "SSTEP status bit is cleared");

    require(bus.write32(Bus::kSpStatus, Bus::kSpSetInterruptOnBreak),
            "set SP interrupt-on-break");
    require(bus.read32(Bus::kSpStatus, status), "read SP status after INTR_BREAK set");
    require((status & Bus::kSpInterruptOnBreak) != 0U,
            "interrupt-on-break status bit is set");

    require(bus.write32(Bus::kSpStatus, 1U << 10U), "set SP SIG0");
    require(bus.read32(Bus::kSpStatus, status), "read SP status after SIG0 set");
    require((status & Bus::kSpSignal0) != 0U, "SIG0 status bit is set");

    require(bus.write32(Bus::kSpStatus, 1U << 9U), "clear SP SIG0");
    require(bus.read32(Bus::kSpStatus, status), "read SP status after SIG0 clear");
    require((status & Bus::kSpSignal0) == 0U, "SIG0 status bit is cleared");

    require(bus.write32(Bus::kMiInterruptMask, 1U << 1U),
            "enable MI SP interrupt for BREAK test");
    require(bus.write32(Bus::kSpStatus, 1U), "clear SP HALT");
    bus.signalSpBreak();
    require(bus.miInterruptPending(), "BREAK raises SP interrupt when INTR_BREAK is enabled");
}

void testOutOfRangeIsRejectedBeforeCopy() {
    Bus bus;
    require(bus.write32(Bus::kSpMemAddr, 0x80U), "set failure-test SP address");
    require(bus.write32(Bus::kSpDramAddr,
                        static_cast<std::uint32_t>(m64plus::n64::Rdram::kSize - 4U)),
            "set near-end DRAM address");
    require(!bus.write32(Bus::kSpReadLength, 7U), "reject DMA beyond RDRAM");
    std::uint32_t spAddress = 0;
    require(bus.read32(Bus::kSpMemAddr, spAddress), "read SP address after rejection");
    require(spAddress == 0x80U, "failed DMA does not advance SP address");
}

void testMultirowDmaRejectsBeforeAnyRowIsCopied() {
    Bus bus;
    constexpr std::uint32_t spStart = 0x80U;
    const std::uint32_t dramStart =
        static_cast<std::uint32_t>(m64plus::n64::Rdram::kSize - 8U);

    for (std::uint32_t i = 0U; i < 16U; ++i) {
        require(bus.write8(Bus::kSpDmemBase + spStart + i, 0xCCU),
                "seed SP destination before rejected multirow DMA");
    }
    for (std::uint32_t i = 0U; i < 8U; ++i) {
        require(bus.rdram().write8(dramStart + i, static_cast<std::uint8_t>(0x40U + i)),
                "seed final valid RDRAM row");
    }

    require(bus.write32(Bus::kSpMemAddr, spStart),
            "set SP address for rejected multirow DMA");
    require(bus.write32(Bus::kSpDramAddr, dramStart),
            "set DRAM address for rejected multirow DMA");
    // The first 8-byte row is valid, but the second begins exactly past RDRAM.
    require(!bus.write32(Bus::kSpReadLength, 0x00001007U),
            "reject multirow DMA when a later row exceeds RDRAM");

    for (std::uint32_t i = 0U; i < 16U; ++i) {
        std::uint8_t actual = 0U;
        require(bus.read8(Bus::kSpDmemBase + spStart + i, actual),
                "read SP destination after rejected multirow DMA");
        require(actual == 0xCCU,
                "rejected multirow DMA copies none of its earlier valid rows");
    }

    std::uint32_t address = 0U;
    require(bus.read32(Bus::kSpMemAddr, address) && address == spStart,
            "rejected multirow DMA preserves SP address");
    require(bus.read32(Bus::kSpDramAddr, address) && address == dramStart,
            "rejected multirow DMA preserves DRAM address");
}

void testMultirowSpToDramDmaRejectsWithoutPartialWrites() {
    Bus bus;
    constexpr std::uint32_t spStart = 0xA0U;
    const std::uint32_t dramStart =
        static_cast<std::uint32_t>(m64plus::n64::Rdram::kSize - 8U);

    for (std::uint32_t i = 0U; i < 16U; ++i) {
        require(bus.write8(Bus::kSpDmemBase + spStart + i,
                           static_cast<std::uint8_t>(0x80U + i)),
                "seed SP source for rejected write DMA");
    }
    for (std::uint32_t i = 0U; i < 8U; ++i) {
        require(bus.rdram().write8(dramStart + i, 0x5AU),
                "seed final valid RDRAM row before rejected write DMA");
    }
    const std::uint64_t epochBeforeDma = bus.rdram().writeEpoch();

    require(bus.write32(Bus::kSpMemAddr, spStart),
            "set SP source for rejected write DMA");
    require(bus.write32(Bus::kSpDramAddr, dramStart),
            "set DRAM destination for rejected write DMA");
    // The first row fits, but the second row would begin beyond RDRAM.
    require(!bus.write32(Bus::kSpWriteLength, 0x00001007U),
            "reject SP-to-RDRAM DMA when a later row exceeds RDRAM");

    for (std::uint32_t i = 0U; i < 8U; ++i) {
        std::uint8_t actual = 0U;
        require(bus.rdram().read8(dramStart + i, actual),
                "read RDRAM after rejected write DMA");
        require(actual == 0x5AU,
                "rejected write DMA leaves its earlier valid row untouched");
    }
    require(bus.rdram().writeEpoch() == epochBeforeDma,
            "rejected write DMA does not advance RDRAM write epoch");

    std::uint32_t address = 0U;
    require(bus.read32(Bus::kSpMemAddr, address) && address == spStart,
            "rejected write DMA preserves SP address");
    require(bus.read32(Bus::kSpDramAddr, address) && address == dramStart,
            "rejected write DMA preserves DRAM address");
}

void testPiCartridgeToRdramDmaAndInterrupt() {
    Bus bus;
    std::uint8_t rom[72]{};
    rom[0] = 0x80U; rom[1] = 0x37U; rom[2] = 0x12U; rom[3] = 0x40U;
    const std::uint8_t payload[8] = {0x11U, 0x22U, 0x33U, 0x44U,
                                     0x55U, 0x66U, 0x77U, 0x88U};
    for (unsigned i = 0; i < 8U; ++i) rom[0x40U + i] = payload[i];
    require(bus.loadCartridge(rom, sizeof(rom)), "load ROM for PI DMA test");
    require(bus.region(Bus::kPiBase) == m64plus::n64::BusRegion::PiRegisters,
            "PI register window has a dedicated bus region");
    require(bus.write32(Bus::kPiDramAddr, 0x200U), "set PI DRAM destination");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "set PI cartridge source");
    const std::uint64_t epochBeforePiDma = bus.rdram().writeEpoch();
    require(bus.write32(Bus::kPiWriteLength, 7U),
            "PI_WR_LEN starts eight-byte cartridge-to-RDRAM DMA");
    std::uint32_t copied = 0;
    require(bus.read32(0x200U, copied) && copied == 0x11223344U,
            "PI DMA copies first big-endian word into RDRAM");
    require(bus.read32(0x204U, copied) && copied == 0x55667788U,
            "PI DMA copies second big-endian word into RDRAM");
    require(bus.rdram().writeEpoch() > epochBeforePiDma,
            "PI cartridge DMA advances RDRAM reservation generation");
    require(bus.piDmaHistorySize() == 1U,
            "PI DMA history records the first transfer");
    m64plus::n64::PiDmaSnapshot firstPiDma{};
    require(bus.readPiDmaHistory(0U, firstPiDma) &&
            firstPiDma.dramAddress == 0x200U &&
            firstPiDma.cartridgeAddress == Bus::kCartridgeBase + 0x40U &&
            firstPiDma.requestedBytes == 8U &&
            firstPiDma.copiedBytes == 8U && firstPiDma.failureCode == 0U,
            "PI DMA history preserves source, destination, length, and result");
    require(bus.read32(Bus::kPiDramAddr, copied) && copied == 0x208U,
            "PI DRAM address advances by transferred byte count");
    require(bus.read32(Bus::kPiCartAddr, copied) &&
            copied == Bus::kCartridgeBase + 0x48U,
            "PI cartridge address advances by transferred byte count");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusInterrupt) != 0U,
            "PI DMA completion sets PI interrupt status");
    require(bus.write32(Bus::kMiInterruptMask, 1U << (4U * 2U + 1U)),
            "enable MI PI interrupt");
    require(bus.miInterruptPending(), "PI DMA completion asserts MI PI interrupt");
    require(bus.write32(Bus::kPiStatus, 2U), "acknowledge PI interrupt");
    require(!bus.miInterruptPending(), "PI status acknowledgement clears MI PI interrupt");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusInterrupt) == 0U,
            "PI interrupt status bit clears on acknowledgement");

    require(bus.rdram().write32(0x300U, 0xAABBCCDDU), "seed destination before invalid DMA");
    require(bus.write32(Bus::kPiDramAddr, 0x300U), "set invalid DMA destination");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 68U),
            "set cartridge address near ROM end");
    require(!bus.write32(Bus::kPiWriteLength, 7U),
            "reject PI DMA that exceeds cartridge image");
    require(bus.rdram().read32(0x300U, copied) && copied == 0xAABBCCDDU,
            "failed PI DMA leaves destination unchanged");
    require(bus.read32(Bus::kPiDramAddr, copied) && copied == 0x300U,
            "failed PI DMA preserves the DRAM address");
    require(bus.read32(Bus::kPiCartAddr, copied) &&
            copied == Bus::kCartridgeBase + 68U,
            "failed PI DMA preserves the cartridge address");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusInterrupt) == 0U,
            "failed PI DMA does not assert the PI interrupt");
    require(!bus.miInterruptPending(),
            "failed PI DMA does not assert the MI PI interrupt");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusError) != 0U,
            "failed PI DMA sets PI error status");
    require(bus.write32(Bus::kPiStatus, 1U), "clear PI DMA error");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "restore valid cartridge source after failed PI DMA");
    require(bus.write32(Bus::kPiWriteLength, 7U),
            "PI DMA can be retried after clearing its error");
    require(bus.rdram().read32(0x300U, copied) && copied == 0x11223344U,
            "retried PI DMA copies ROM data into the unchanged destination");
    require(bus.read32(Bus::kPiStatus, copied) &&
            (copied & Bus::kPiStatusError) == 0U &&
            (copied & Bus::kPiStatusInterrupt) != 0U,
            "successful PI DMA retry clears error and raises completion interrupt");
    require(bus.write32(Bus::kPiStatus, 2U),
            "acknowledge interrupt from successful PI DMA retry");
    require(!bus.write32(Bus::kPiReadLength, 3U),
            "reject RDRAM-to-read-only-ROM DMA direction");

    require(bus.rdram().write32(0x400U, 0xCAFEBABEU),
            "seed destination for PI alignment rejection tests");
    require(bus.write32(Bus::kPiDramAddr, 0x404U) &&
            bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "set unaligned RDRAM destination");
    require(!bus.write32(Bus::kPiWriteLength, 7U),
            "reject PI DMA with RDRAM destination not eight-byte aligned");
    require(bus.rdram().read32(0x400U, copied) && copied == 0xCAFEBABEU,
            "unaligned RDRAM DMA leaves destination unchanged");

    require(bus.write32(Bus::kPiStatus, 1U), "clear PI alignment error");
    require(bus.write32(Bus::kPiDramAddr, 0x400U) &&
            bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x41U),
            "set unaligned cartridge source");
    require(!bus.write32(Bus::kPiWriteLength, 7U),
            "reject PI DMA with odd cartridge address");
    require(bus.rdram().read32(0x400U, copied) && copied == 0xCAFEBABEU,
            "unaligned cartridge DMA leaves destination unchanged");

    require(bus.write32(Bus::kPiStatus, 1U), "clear odd-address PI error");
    require(bus.write32(Bus::kPiCartAddr, Bus::kCartridgeBase + 0x40U),
            "restore aligned cartridge source");
    require(!bus.write32(Bus::kPiWriteLength, 0U),
            "reject PI DMA with odd byte count");
    require(bus.rdram().read32(0x400U, copied) && copied == 0xCAFEBABEU,
            "odd-length PI DMA leaves destination unchanged");
}

void testDpResetClearsCommandStreamAndModes() {
    Bus bus;
    std::uint32_t value = 0U;
    std::uint64_t command = 0U;

    require(bus.write64(0x500U, 0x123456789ABCDEF0ULL),
            "seed RDRAM command before DPC reset");
    require(bus.write64(Bus::kSpDmemBase + 0x40U, 0x0FEDCBA987654321ULL),
            "seed XBUS command before DPC reset");
    require(bus.write32(Bus::kDpStart, 0x500U),
            "set DPC start before reset");
    require(bus.write32(Bus::kDpEnd, 0x508U),
            "set DPC end before reset");
    require(bus.write32(Bus::kDpStatus, (1U << 1U) | (1U << 3U) | (1U << 5U)),
            "enable XBUS, freeze, and flush before reset");
    require(bus.read32(Bus::kDpStatus, value) &&
            (value & (Bus::kDpXbusDmemDma | Bus::kDpFreeze | Bus::kDpFlush)) ==
                (Bus::kDpXbusDmemDma | Bus::kDpFreeze | Bus::kDpFlush),
            "DPC modes are active before reset");

    bus.reset();

    require(bus.read32(Bus::kDpStart, value) && value == 0U,
            "DPC reset clears start address");
    require(bus.read32(Bus::kDpEnd, value) && value == 0U,
            "DPC reset clears end address");
    require(bus.read32(Bus::kDpCurrent, value) && value == 0U,
            "DPC reset clears command cursor");
    require(bus.read32(Bus::kDpStatus, value) && value == 0U,
            "DPC reset clears XBUS, freeze, and flush modes");
    require(bus.dpCommandsRemaining() == 0U,
            "DPC reset removes pending command stream");

    require(bus.write64(0x500U, 0xA1A2A3A4A5A6A7A8ULL),
            "seed fresh RDRAM command after reset");
    require(bus.write32(Bus::kDpStart, 0x500U) &&
            bus.write32(Bus::kDpEnd, 0x508U),
            "publish fresh RDRAM command after reset");
    require(bus.readDpCommand(command) && command == 0xA1A2A3A4A5A6A7A8ULL,
            "DPC reset restores RDRAM command mode");
}

void testCartridgeByteOrderNormalization() {
    const std::uint8_t bigEndianRom[64] = {
        0x80U, 0x37U, 0x12U, 0x40U, 0x11U, 0x22U, 0x33U, 0x44U
    };
    const std::uint8_t byteSwappedRom[64] = {
        0x37U, 0x80U, 0x40U, 0x12U, 0x22U, 0x11U, 0x44U, 0x33U
    };
    const std::uint8_t wordSwappedRom[64] = {
        0x40U, 0x12U, 0x37U, 0x80U, 0x44U, 0x33U, 0x22U, 0x11U
    };

    Bus bus;
    std::uint32_t value = 0U;
    require(bus.loadCartridge(bigEndianRom, sizeof(bigEndianRom)),
            "load big-endian z64 ROM");
    require(bus.read32(Bus::kCartridgeBase + 4U, value) && value == 0x11223344U,
            "z64 ROM data remains in canonical byte order");

    require(bus.loadCartridge(byteSwappedRom, sizeof(byteSwappedRom)),
            "load byte-swapped v64 ROM");
    require(bus.read32(Bus::kCartridgeBase, value) && value == Bus::kN64RomMagic,
            "v64 header is normalized to canonical byte order");
    require(bus.read32(Bus::kCartridgeBase + 4U, value) && value == 0x11223344U,
            "v64 payload is normalized to canonical byte order");

    require(bus.loadCartridge(wordSwappedRom, sizeof(wordSwappedRom)),
            "load word-swapped n64 ROM");
    require(bus.read32(Bus::kCartridgeBase, value) && value == Bus::kN64RomMagic,
            "n64 header is normalized to canonical byte order");
    require(bus.read32(Bus::kCartridgeBase + 4U, value) && value == 0x11223344U,
            "n64 payload is normalized to canonical byte order");
}

void testCartridgeRomMappingAndValidation() {
    Bus bus;
    const std::uint8_t rom[] = {
        0x80U, 0x37U, 0x12U, 0x40U, 0x11U, 0x22U, 0x33U, 0x44U,
        0x55U, 0x66U, 0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU,
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U
    };
    require(bus.loadCartridge(rom, sizeof(rom)), "load valid big-endian N64 ROM");
    require(bus.cartridgeSize() == sizeof(rom), "cartridge size is exposed");
    std::uint32_t word = 0;
    require(bus.region(Bus::kCartridgeBase) == m64plus::n64::BusRegion::Cartridge,
            "PI cartridge window maps loaded ROM");
    require(bus.read32(Bus::kCartridgeBase, word) && word == 0x80371240U,
            "ROM header is readable in big-endian order");
    require(bus.read32(Bus::kCartridgeBase + 4U, word) && word == 0x11223344U,
            "ROM data is readable through the physical bus");
    require(!bus.write32(Bus::kCartridgeBase + 4U, 0U), "cartridge ROM rejects writes");
    require(!bus.read32(Bus::kCartridgeBase + 64U, word),
            "read beyond end of loaded ROM is rejected");
    const std::uint8_t invalid[64] = {};
    require(!bus.loadCartridge(invalid, sizeof(invalid)), "reject invalid ROM magic");
    require(bus.read32(Bus::kCartridgeBase, word) && word == 0x80371240U,
            "failed ROM replacement preserves previously loaded cartridge");
    bus.reset();
    require(bus.read32(Bus::kCartridgeBase + 4U, word) && word == 0x11223344U,
            "hardware reset preserves inserted cartridge");
    bus.unloadCartridge();
    require(bus.cartridgeSize() == 0U &&
            bus.region(Bus::kCartridgeBase) == m64plus::n64::BusRegion::Unmapped,
            "unloading removes cartridge mapping");
}

void testSiDmaTransfersBothDirectionsAndRaisesInterrupt() {
    Bus bus;
    constexpr std::uint32_t dram = 0x600U;
    for (std::uint32_t i = 0; i < Bus::kPifRamSize; ++i) {
        require(bus.write8(Bus::kPifRamBase + i,
                           static_cast<std::uint8_t>(0x80U + i)),
                "seed PIF RAM");
    }
    require(bus.write32(Bus::kSiDramAddr, dram), "set SI DRAM address");
    require(bus.write32(Bus::kSiPifAddrRd64b, 0U),
            "start PIF-to-RDRAM 64-byte SI DMA");
    for (std::uint32_t i = 0; i < Bus::kSiDmaSize; ++i) {
        std::uint8_t value = 0U;
        require(bus.rdram().read8(dram + i, value), "read SI DMA destination");
        require(value == static_cast<std::uint8_t>(0x80U + i),
                "PIF-to-RDRAM DMA copies all 64 bytes");
    }
    std::uint32_t status = 0U;
    require(bus.read32(Bus::kSiStatus, status) &&
            (status & Bus::kSiStatusInterrupt) != 0U &&
            (status & Bus::kSiStatusDmaBusy) == 0U,
            "SI DMA completes and exposes interrupt without busy state");
    require(bus.write32(Bus::kMiInterruptMask, 1U << 3U),
            "enable SI MI interrupt");
    require(bus.miInterruptPending(), "completed SI DMA asserts MI SI interrupt");

    for (std::uint32_t i = 0; i < Bus::kSiDmaSize; ++i) {
        require(bus.rdram().write8(dram + i,
                                   static_cast<std::uint8_t>(0x20U + i)),
                "seed RDRAM for reverse SI DMA");
    }
    require(bus.write32(Bus::kSiPifAddrWr64b, 0U),
            "start RDRAM-to-PIF 64-byte SI DMA");
    for (std::uint32_t i = 0; i < Bus::kSiDmaSize; ++i) {
        std::uint8_t value = 0U;
        require(bus.read8(Bus::kPifRamBase + i, value), "read PIF DMA destination");
        require(value == static_cast<std::uint8_t>(0x20U + i),
                "RDRAM-to-PIF DMA copies all 64 bytes");
    }
    require(bus.write32(Bus::kSiStatus, 0U), "acknowledge SI interrupt");
    require(!bus.miInterruptPending(), "SI acknowledgement clears MI SI interrupt");
    require(bus.read32(Bus::kSiStatus, status) &&
            (status & (Bus::kSiStatusInterrupt | Bus::kSiStatusDmaError)) == 0U,
            "SI acknowledgement clears interrupt and DMA error flags");
}

void testSiDmaRejectsUnalignedAndOutOfRangeDramAddresses() {
    Bus bus;
    std::uint32_t status = 0U;
    require(bus.write32(Bus::kSiDramAddr, 0x601U), "set unaligned SI DRAM address");
    require(!bus.write32(Bus::kSiPifAddrWr64b, 0U),
            "reject SI DMA with non-eight-byte-aligned RDRAM address");
    require(bus.read32(Bus::kSiStatus, status) &&
            (status & Bus::kSiStatusDmaError) != 0U,
            "invalid SI DMA sets DMA error");
    require(bus.write32(Bus::kSiStatus, 0U), "clear SI DMA error");

    require(bus.write32(Bus::kSiDramAddr,
                        static_cast<std::uint32_t>(m64plus::n64::Rdram::kSize - 32U)),
            "set SI DRAM address that would cross RDRAM boundary");
    require(!bus.write32(Bus::kSiPifAddrWr64b, 0U),
            "reject SI DMA that exceeds RDRAM");
    require(bus.read32(Bus::kSiStatus, status) &&
            (status & Bus::kSiStatusDmaError) != 0U,
            "out-of-range SI DMA sets DMA error");
}


void testSecondRdramChipMappingAndCurrentControl() {
    Bus bus;
    constexpr std::uint32_t base = Bus::kRdramRegisterBase;
    constexpr std::uint32_t firstResponder = base + 0x8000U;
    constexpr std::uint32_t secondChip = base + 0x800U;
    constexpr std::uint32_t secondBank = 2U * 1024U * 1024U;

    require(bus.write32(Bus::kRiCurrentLoad, 0U),
            "latch RI current control for second-chip test");
    require(bus.write32(Bus::kRiSelect, 0x14U),
            "activate RI for second-chip test");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "arm repeated delay write for second-chip test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDelay,
                        0x00080000U),
            "initialize RDRAM delay for both chips");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDeviceId,
                        0x80000000U),
            "broadcast initial device ID to both chips");
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0U),
            "assign device ID zero to first chip");

    const auto modeForCci = [](std::uint32_t cci) {
        const std::uint32_t encoded = cci ^ 0x3FU;
        std::uint32_t mode = 1U << 25U;
        mode |= ((encoded >> 0U) & 1U) << 6U;
        mode |= ((encoded >> 1U) & 1U) << 14U;
        mode |= ((encoded >> 2U) & 1U) << 22U;
        mode |= ((encoded >> 3U) & 1U) << 7U;
        mode |= ((encoded >> 4U) & 1U) << 15U;
        mode |= ((encoded >> 5U) & 1U) << 23U;
        return mode;
    };

    require(bus.write32(base + Bus::kRdramMode, modeForCci(14U)),
            "enable first chip with stable current control");
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0x08000000U),
            "assign device ID two to second chip");
    require(bus.write32(secondChip + Bus::kRdramMode, modeForCci(0U)),
            "enable second chip with zero current control");

    require(bus.write32(secondBank, 0xA5C35A3CU),
            "write test pattern into second physical chip bank");
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.read32(secondBank, value) && value == 0U,
            "second chip independently applies zero-current read degradation");

    require(bus.write32(secondChip + Bus::kRdramMode, modeForCci(14U)),
            "raise second chip current control to stable threshold");
    require(bus.read32(secondBank, value) && value == 0xA5C35A3CU,
            "second chip maps its physical backing store and preserves data at stable CC");
}

void testRdramMemoryIsGatedByActiveRi() {
    Bus bus;
    constexpr std::uint32_t base = Bus::kRdramRegisterBase;
    constexpr std::uint32_t firstResponder = base + 0x8000U;
    require(bus.write32(Bus::kRiCurrentLoad, 0U),
            "latch RI current control for active-interface memory test");
    require(bus.write32(Bus::kRiSelect, 0x14U),
            "activate RI before initializing RDRAM");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "arm repeated delay write for active-interface test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDelay,
                        0x00080000U),
            "initialize physical RDRAM write delay");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDeviceId,
                        0x80000000U),
            "broadcast initial physical RDRAM device ID");
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0U),
            "assign first physical RDRAM device ID");

    // CC is active-low in RDRAM_MODE: zeroes encode the maximum stable value.
    constexpr std::uint32_t stableMode = (1U << 25U);
    require(bus.write32(base + Bus::kRdramMode, stableMode),
            "enable first physical chip with stable current control");
    require(bus.write32(0U, 0x13579BDFU),
            "write known pattern while RI is active");

    require(bus.write32(Bus::kRiSelect, 0U),
            "deactivate RI after writing physical RDRAM");
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.read32(0U, value) && value == 0U,
            "inactive RI blocks CPU reads from enabled physical RDRAM");
    require(bus.write32(0U, 0x2468ACE0U),
            "inactive RI accepts the bus transaction without exposing memory");
    require(bus.write32(Bus::kRiSelect, 0x14U),
            "reactivate RI for physical RDRAM access");
    require(bus.read32(0U, value) && value == 0x13579BDFU,
            "reactivating RI restores the original physical RDRAM contents");
}

void testSiDmaUsesRdramMappingAndCurrentControl() {
    Bus bus;
    constexpr std::uint32_t base = Bus::kRdramRegisterBase;
    constexpr std::uint32_t firstResponder = base + 0x8000U;
    require(bus.write32(Bus::kRiCurrentLoad, 0U),
            "latch RI current control for SI CC test");
    require(bus.write32(Bus::kRiSelect, 0x14U),
            "activate RI for SI CC test");
    require(bus.write32(Bus::kMiMode, Bus::kMiSetInit | 15U),
            "arm repeated delay write for SI CC test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDelay,
                        0x00080000U),
            "initialize RDRAM delay for SI CC test");
    require(bus.write32(base + Bus::kRdramGlobalConfig + Bus::kRdramDeviceId,
                        0x80000000U),
            "broadcast initial device ID for SI CC test");
    require(bus.write32(firstResponder + Bus::kRdramDeviceId, 0U),
            "assign device ID zero for SI CC test");

    const std::uint32_t ccZeroMode = (1U << 25U) | (1U << 6U) |
        (1U << 14U) | (1U << 22U) | (1U << 7U) |
        (1U << 15U) | (1U << 23U);
    require(bus.write32(base + Bus::kRdramMode, ccZeroMode),
            "enable first chip with CC zero for SI DMA test");

    for (std::uint32_t i = 0; i < Bus::kSiDmaSize; ++i) {
        require(bus.write8(Bus::kPifRamBase + i,
                           static_cast<std::uint8_t>(0xA0U + i)),
                "seed PIF data for SI CC test");
    }
    require(bus.write32(Bus::kSiDramAddr, 0U),
            "set SI DRAM address for PIF-to-RDRAM test");
    require(bus.write32(Bus::kSiPifAddrRd64b, 0U),
            "transfer PIF data through SI DMA at CC zero");
    std::uint32_t value = 0xFFFFFFFFU;
    require(bus.read32(0U, value) && value == 0U,
            "SI DMA writes are visible through CC-degraded RDRAM reads");

    for (std::uint32_t i = 0; i < Bus::kSiDmaSize; ++i) {
        require(bus.rdram().write8(i, static_cast<std::uint8_t>(0x30U + i)),
                "seed raw RDRAM for RDRAM-to-PIF SI test");
    }
    require(bus.write32(Bus::kSiPifAddrWr64b, 0U),
            "transfer RDRAM through SI DMA at CC zero");
    std::uint8_t pifValue = 0xFFU;
    require(bus.read8(Bus::kPifRamBase, pifValue) && pifValue == 0U,
            "SI DMA reads apply RDRAM current-control degradation");
}

} // namespace

int main() {
    testAiRegisterWindowAndStatusAcknowledge();
    testMiInitAndRdramModeCommands();
    testRiRegisterWindowAndCurrentControlLatch();
    testRdramRegisterWindowsAndMiReadGate();
    testRdramCurrentControlAffectsMemoryReadback();
    testSiDmaTransfersBothDirectionsAndRaisesInterrupt();
    testSecondRdramChipMappingAndCurrentControl();
    testRdramMemoryIsGatedByActiveRi();
    testSiDmaUsesRdramMappingAndCurrentControl();
    testSiDmaRejectsUnalignedAndOutOfRangeDramAddresses();
    testMiModeAcknowledgesOnlyDpInterrupt();
    testMiInterruptRegisterReflectsSourcesAndIsReadOnly();
    testMiInterruptSourcesRemainIndependent();
    testMiInterruptMaskSetAndClearCommands();
    testMiResetClearsInterruptSourcesAndMasks();
    testMiVersionRegisterReportsRcpRevision();
    testViRegisterWindowAndCurrentRead();
    testDpRegisterWindow();
    testDpResetClearsCommandStreamAndModes();
    testCartridgeByteOrderNormalization();
    testCartridgeRomMappingAndValidation();
    testPiCartridgeToRdramDmaAndInterrupt();
    testDpCommandStreamFromRdramAndDmem();
    testDpMultiwordCommandIsAtomic();
    testDramToSpAndSpToDram();
    testRdramWriteEpochTracksDirectAndSpDmaWrites();
    testRowsAndSkip();
    testImemBankAndWrapping();
    testOutOfRangeIsRejectedBeforeCopy();
    testMultirowDmaRejectsBeforeAnyRowIsCopied();
    testMultirowSpToDramDmaRejectsWithoutPartialWrites();
    testSpStatusCommandBits();
    std::cout << "All SP DMA host tests passed.\n";
    return 0;
}
