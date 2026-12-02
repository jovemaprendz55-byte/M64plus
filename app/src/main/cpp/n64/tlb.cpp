#include "n64/tlb.h"

namespace m64plus::n64 {
namespace {

// VR4300 supports 4 KiB, 16 KiB, 64 KiB, 256 KiB, 1 MiB,
// 4 MiB and 16 MiB pages. PageMask describes the page pair.
constexpr std::uint32_t kSupportedPageMasks[] = {
    0x00000000U,
    0x00006000U,
    0x0001E000U,
    0x0007E000U,
    0x001FE000U,
    0x007FE000U,
    0x01FFE000U
};

bool isSupportedPageMask(std::uint32_t mask) noexcept {
    for (const std::uint32_t supported : kSupportedPageMasks) {
        if (mask == supported) return true;
    }
    return false;
}

// Number of low address bits belonging to one virtual page.
std::uint32_t pageOffsetMask(std::uint32_t pageMask) noexcept {
    return (pageMask >> 1U) | 0x00000FFFU;
}

// Number of low address bits ignored when matching the VPN2 pair.
std::uint32_t pairAddressMask(std::uint32_t pageMask) noexcept {
    return (pageOffsetMask(pageMask) << 1U) | 1U;
}

// EntryHi.VPN2 is stored with all PageMask-selected VPN bits cleared.
std::uint32_t normalizeVpn2(std::uint32_t entryHi,
                            std::uint32_t pageMask) noexcept {
    return entryHi & 0xFFFFE000U & ~pageMask;
}

// The VR4300 runs a 32-bit virtual address space sign-extended to 64 bits.
// Reject non-canonical addresses instead of silently aliasing them.
bool toVirtualAddress32(std::uint64_t virtualAddress,
                        std::uint32_t& address) noexcept {
    address = static_cast<std::uint32_t>(virtualAddress);
    const std::uint64_t signExtended = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
    return virtualAddress == static_cast<std::uint64_t>(address) ||
           virtualAddress == signExtended;
}

} // namespace

Tlb::Tlb() noexcept {
    reset();
}

void Tlb::reset() noexcept {
    // On reset no software TLB mapping is installed. Each entry remains
    // unoccupied until TLBR/TLBWI/TLBWR state is supplied by the guest.
    entries_ = {};
}

bool Tlb::writeEntry(std::size_t index, std::uint32_t virtualPairBase,
                     std::uint8_t asid, std::uint32_t evenPfn,
                     std::uint32_t oddPfn, bool evenValid, bool oddValid,
                     bool evenDirty, bool oddDirty, bool global,
                     std::uint32_t pageMask) noexcept {
    if (index >= entries_.size() || !isSupportedPageMask(pageMask)) {
        return false;
    }

    Entry entry{};
    entry.pageMask = pageMask;
    // Do not reject VPN bits covered by PageMask. The VR4300 discards
    // those bits when writing the TLB entry.
    entry.vpn2 = normalizeVpn2(virtualPairBase, pageMask);
    entry.asid = asid;
    entry.pfn[0] = evenPfn & 0x000FFFFFU;
    entry.pfn[1] = oddPfn & 0x000FFFFFU;
    entry.valid[0] = evenValid;
    entry.valid[1] = oddValid;
    entry.dirty[0] = evenDirty;
    entry.dirty[1] = oddDirty;
    entry.global = global;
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
    output.evenValid = entry.valid[0];
    output.oddValid = entry.valid[1];
    output.evenDirty = entry.dirty[0];
    output.oddDirty = entry.dirty[1];
    output.global = entry.global;
    return true;
}

int Tlb::probe(std::uint64_t virtualAddress,
               std::uint8_t asid) const noexcept {
    std::uint32_t address = 0;
    if (!toVirtualAddress32(virtualAddress, address)) return -1;

    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const Entry& entry = entries_[i];
        if (!entry.occupied) continue;

        const std::uint32_t pairMask = pairAddressMask(entry.pageMask);
        const bool vpnMatches =
            (address & ~pairMask) == (entry.vpn2 & ~pairMask);
        const bool asidMatches = entry.global || entry.asid == asid;

        if (vpnMatches && asidMatches) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

TlbResult Tlb::translate(std::uint64_t virtualAddress, std::uint8_t asid,
                         bool store,
                         std::uint32_t& physicalAddress) const noexcept {
    std::uint32_t address = 0;
    if (!toVirtualAddress32(virtualAddress, address)) {
        return TlbResult::Miss;
    }

    // KSEG0 and KSEG1 are unmapped direct-mapped segments.
    if (address >= 0x80000000U && address < 0xC0000000U) {
        physicalAddress = address & 0x1FFFFFFFU;
        return TlbResult::Success;
    }

    const int index = probe(virtualAddress, asid);
    if (index < 0) return TlbResult::Miss;

    const Entry& entry = entries_[static_cast<std::size_t>(index)];
    const std::uint32_t offsetMask = pageOffsetMask(entry.pageMask);

    // EntryLo0 maps the even page; EntryLo1 maps the odd page.
    const unsigned page =
        (address & (offsetMask + 1U)) != 0U ? 1U : 0U;

    if (!entry.valid[page]) return TlbResult::Invalid;
    if (store && !entry.dirty[page]) return TlbResult::Modified;

    // PFN bits below the selected page size are ignored by the VR4300.
    const std::uint32_t physicalPageBase =
        (entry.pfn[page] << 12U) & ~offsetMask;
    physicalAddress = physicalPageBase | (address & offsetMask);
    return TlbResult::Success;
}

std::size_t Tlb::size() const noexcept {
    return entries_.size();
}

} // namespace m64plus::n64
