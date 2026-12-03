#include "n64/tlb.h"

namespace m64plus::n64 {
namespace {
// MIPS III paired-page masks: 4 KiB through 16 MiB per half.
constexpr std::uint32_t kSupportedPageMasks[] = {
    0x00000000U, 0x00006000U, 0x0001E000U, 0x0007E000U,
    0x001FE000U, 0x007FE000U, 0x01FFE000U
};
constexpr std::uint64_t kRegionMask64 = 0xC000000000000000ULL;
// MIPS III VPN2 carries VA[39:13] for the smallest (4 KiB) pages.
// PageMask clears the additional low VPN bits for larger paired pages.
constexpr std::uint64_t kVpn2Mask64 = 0x000000FFFFFFE000ULL;

bool supportedPageMask(std::uint32_t mask) noexcept {
    for (const auto supported : kSupportedPageMasks) {
        if (mask == supported) return true;
    }
    return false;
}
std::uint32_t pageOffsetMask(std::uint32_t mask) noexcept {
    return (mask >> 1U) | 0xFFFU;
}
std::uint32_t pairAddressMask(std::uint32_t mask) noexcept {
    return (pageOffsetMask(mask) << 1U) | 1U;
}

// The VR4300 64-bit mapped segments constrain VA[61:40]. Region 00
// (xuseg/xkuseg), region 01 (xsseg/xksseg), and the 64-bit xkseg
// window require zeroes. Region 11 also supports the sign-extended
// 32-bit compatibility windows (csseg/CKSEG), whose VA[61:40]
// are all ones. Region 10 is xkphys and is never TLB-mapped.
bool valid64BitMappedAddress(std::uint64_t address) noexcept {
    constexpr std::uint64_t kRegionMask = 0xC000000000000000ULL;
    constexpr std::uint64_t kUpperSegmentMask = 0x3FFFFF0000000000ULL;
    const std::uint64_t region = address & kRegionMask;
    const std::uint64_t upper = address & kUpperSegmentMask;
    if (region == 0x8000000000000000ULL) return false;
    if (region == 0xC000000000000000ULL)
        return upper == 0ULL || upper == kUpperSegmentMask;
    return upper == 0ULL;
}
}

Tlb::Tlb() noexcept { reset(); }

void Tlb::reset() noexcept { entries_ = {}; }

bool Tlb::writeEntry(std::size_t index, std::uint64_t entryHi,
                     std::uint8_t asid, std::uint32_t evenPfn,
                     std::uint32_t oddPfn, bool evenValid, bool oddValid,
                     bool evenDirty, bool oddDirty, bool global,
                     std::uint32_t pageMask, bool address64Bit) noexcept {
    return writeEntryWithGlobalBits(index, entryHi, asid, evenPfn, oddPfn,
        evenValid, oddValid, evenDirty, oddDirty, global, global,
        pageMask, address64Bit);
}

bool Tlb::writeEntryWithGlobalBits(std::size_t index, std::uint64_t entryHi,
                     std::uint8_t asid, std::uint32_t evenPfn,
                     std::uint32_t oddPfn, bool evenValid, bool oddValid,
                     bool evenDirty, bool oddDirty, bool evenGlobal,
                     bool oddGlobal, std::uint32_t pageMask,
                     bool address64Bit, std::uint8_t evenCache,
                     std::uint8_t oddCache) noexcept {
    if (index >= entries_.size() || !supportedPageMask(pageMask))
        return false;

    const std::uint32_t pairMask = pairAddressMask(pageMask);
    Entry entry{};
    // TLB entries are architectural address tags, not mode-tagged cache
    // entries. A 32-bit EntryHi represents the sign-extended compatibility
    // address; 64-bit EntryHi retains the full Region and VPN2 fields.
    const std::uint64_t tagMask = kRegionMask64 | kVpn2Mask64;
    const std::uint64_t entryAddress = address64Bit
        ? entryHi
        : static_cast<std::uint64_t>(static_cast<std::int64_t>(
              static_cast<std::int32_t>(entryHi)));
    entry.vpn2 = (entryAddress & tagMask) &
                 ~static_cast<std::uint64_t>(pairMask);
    entry.pageMask = pageMask;
    entry.asid = asid;
    entry.pfn[0] = evenPfn & 0xFFFFFU;
    entry.pfn[1] = oddPfn & 0xFFFFFU;
    entry.cache[0] = evenCache & 0x07U;
    entry.cache[1] = oddCache & 0x07U;
    entry.valid[0] = evenValid;
    entry.valid[1] = oddValid;
    entry.dirty[0] = evenDirty;
    entry.dirty[1] = oddDirty;
    entry.global[0] = evenGlobal;
    entry.global[1] = oddGlobal;
    entry.occupied = true;
    entries_[index] = entry;
    return true;
}

bool Tlb::readEntry(std::size_t index, TlbEntryData& output) const noexcept {
    if (index >= entries_.size()) return false;
    const Entry& entry = entries_[index];
    output.occupied = entry.occupied;
    output.virtualPairBase = entry.vpn2;
    output.pageMask = entry.pageMask;
    output.asid = entry.asid;
    output.evenPfn = entry.pfn[0];
    output.oddPfn = entry.pfn[1];
    output.evenCache = entry.cache[0];
    output.oddCache = entry.cache[1];
    output.evenValid = entry.valid[0];
    output.oddValid = entry.valid[1];
    output.evenDirty = entry.dirty[0];
    output.oddDirty = entry.dirty[1];
    output.evenGlobal = entry.global[0];
    output.oddGlobal = entry.global[1];
    output.global = entry.global[0] && entry.global[1];
    return true;
}

int Tlb::probe(std::uint64_t virtualAddress, std::uint8_t asid,
               bool address64Bit, bool* multipleMatches) const noexcept {
    if (multipleMatches) *multipleMatches = false;
    const std::uint32_t address = static_cast<std::uint32_t>(virtualAddress);
    if (address64Bit && !valid64BitMappedAddress(virtualAddress)) return -1;
    if (!address64Bit) {
        const std::uint64_t canonical = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
        if (virtualAddress != address && virtualAddress != canonical) return -1;
    }

    int firstMatch = -1;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const Entry& entry = entries_[i];
        const std::uint32_t pairMask = pairAddressMask(entry.pageMask);
        if (!entry.occupied ||
            (!(entry.global[0] && entry.global[1]) && entry.asid != asid))
            continue;

        bool matches = false;
        if (address64Bit) {
            const std::uint64_t addressTag =
                (virtualAddress & (kRegionMask64 | kVpn2Mask64)) &
                ~static_cast<std::uint64_t>(pairMask);
            matches = addressTag == entry.vpn2;
        } else {
            const std::uint64_t canonical = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
            const std::uint64_t addressTag =
                (canonical & (kRegionMask64 | kVpn2Mask64)) &
                ~static_cast<std::uint64_t>(pairMask);
            matches = addressTag == entry.vpn2;
        }
        if (!matches) continue;
        if (firstMatch < 0) firstMatch = static_cast<int>(i);
        else if (multipleMatches) *multipleMatches = true;
    }
    return firstMatch;
}

TlbResult Tlb::translate(std::uint64_t virtualAddress, std::uint8_t asid,
                         bool store, std::uint32_t& physicalAddress,
                         bool address64Bit, bool* multipleMatches) const noexcept {
    if (multipleMatches) *multipleMatches = false;
    const std::uint32_t address = static_cast<std::uint32_t>(virtualAddress);

    // xkphys is the VR4300's 64-bit Kernel unmapped physical window. Its
    // cache attribute occupies VA[61:59], VA[58:32] must be zero, and
    // VA[31:0] are used directly as the 32-bit physical address.
    constexpr std::uint64_t kXkphysRegion = 0x8000000000000000ULL;
    constexpr std::uint64_t kRegionMask = 0xC000000000000000ULL;
    constexpr std::uint64_t kXkphysReservedMask = 0x07FFFFFF00000000ULL;
    if (address64Bit &&
        (virtualAddress & kRegionMask) == kXkphysRegion) {
        if ((virtualAddress & kXkphysReservedMask) != 0ULL)
            return TlbResult::Miss;
        physicalAddress = address;
        return TlbResult::Success;
    }

    if (!address64Bit) {
        const std::uint64_t canonical = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
        if (virtualAddress != address && virtualAddress != canonical)
            return TlbResult::Miss;
    }

    const std::uint64_t canonical32 = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
    if ((!address64Bit || virtualAddress == canonical32) &&
        address >= 0x80000000U && address < 0xC0000000U) {
        physicalAddress = address & 0x1FFFFFFFU;
        return TlbResult::Success;
    }

    const int index = probe(virtualAddress, asid, address64Bit, multipleMatches);
    if (index < 0) return TlbResult::Miss;
    const Entry& entry = entries_[static_cast<std::size_t>(index)];
    const std::uint32_t offsetMask = pageOffsetMask(entry.pageMask);
    const unsigned page = (address & (offsetMask + 1U)) != 0U ? 1U : 0U;
    if (!entry.valid[page]) return TlbResult::Invalid;
    if (store && !entry.dirty[page]) return TlbResult::Modified;
    physicalAddress = ((entry.pfn[page] << 12U) & ~offsetMask) |
                      (address & offsetMask);
    return TlbResult::Success;
}

std::size_t Tlb::size() const noexcept { return entries_.size(); }

} // namespace m64plus::n64
