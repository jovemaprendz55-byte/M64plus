#include "n64/tlb.h"

namespace m64plus::n64 {
namespace {
// MIPS III paired-page masks: 4 KiB through 16 MiB per half.
constexpr std::uint32_t kSupportedPageMasks[] = {
    0x00000000U, 0x00006000U, 0x0001E000U, 0x0007E000U,
    0x001FE000U, 0x007FE000U, 0x01FFE000U
};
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
}

Tlb::Tlb() noexcept { reset(); }

void Tlb::reset() noexcept { entries_ = {}; }

bool Tlb::writeEntry(std::size_t index, std::uint64_t entryHi,
                     std::uint8_t asid, std::uint32_t evenPfn,
                     std::uint32_t oddPfn, bool evenValid, bool oddValid,
                     bool evenDirty, bool oddDirty, bool global,
                     std::uint32_t pageMask, bool address64Bit) noexcept {
    if (index >= entries_.size() || !supportedPageMask(pageMask))
        return false;

    // VPN bits masked by PageMask are not significant in a hardware TLB
    // entry. Normalize them instead of rejecting otherwise valid writes.
    const std::uint32_t pairMask = pairAddressMask(pageMask);
    Entry entry{};
    entry.vpn2 = virtualPairBase & ~pairMask;
    entry.pageMask = pageMask;
    entry.asid = asid;
    entry.pfn[0] = evenPfn & 0xFFFFFU;
    entry.pfn[1] = oddPfn & 0xFFFFFU;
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

int Tlb::probe(std::uint64_t virtualAddress, std::uint8_t asid) const noexcept {
    const std::uint32_t address = static_cast<std::uint32_t>(virtualAddress);
    const std::uint64_t canonical = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
    if (virtualAddress != address && virtualAddress != canonical) return -1;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const Entry& entry = entries_[i];
        const std::uint32_t pairMask = pairAddressMask(entry.pageMask);
        if (entry.occupied &&
            (address & ~pairMask) == (entry.vpn2 & ~pairMask) &&
            (entry.global || entry.asid == asid))
            return static_cast<int>(i);
    }
    return -1;
}

TlbResult Tlb::translate(std::uint64_t virtualAddress, std::uint8_t asid,
                         bool store, std::uint32_t& physicalAddress) const noexcept {
    const std::uint32_t address = static_cast<std::uint32_t>(virtualAddress);
    const std::uint64_t canonical = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(static_cast<std::int32_t>(address)));
    if (virtualAddress != address && virtualAddress != canonical) return TlbResult::Miss;
    if (address >= 0x80000000U && address < 0xC0000000U) {
        physicalAddress = address & 0x1FFFFFFFU;
        return TlbResult::Success;
    }
    const int index = probe(virtualAddress, asid, address64Bit);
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
