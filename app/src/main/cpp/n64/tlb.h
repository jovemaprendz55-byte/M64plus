#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace m64plus::n64 {

enum class TlbResult : std::uint8_t { Success, Miss, Invalid, Modified };

struct TlbEntryData {
    bool occupied = false;
    std::uint64_t virtualPairBase = 0;
    std::uint32_t pageMask = 0;
    std::uint8_t asid = 0;
    std::uint32_t evenPfn = 0;
    std::uint32_t oddPfn = 0;
    std::uint8_t evenCache = 0;
    std::uint8_t oddCache = 0;
    bool evenValid = false;
    bool oddValid = false;
    bool evenDirty = false;
    bool oddDirty = false;
    bool evenGlobal = false;
    bool oddGlobal = false;
    bool global = false;
};

class Tlb final {
public:
    static constexpr std::size_t kEntryCount = 32;
    static constexpr std::uint32_t kPageSize = 4096;
    static constexpr std::uint32_t kPageMask = kPageSize - 1U;
    static constexpr std::uint32_t kPairMask = (kPageSize * 2U) - 1U;

    Tlb() noexcept;
    void reset() noexcept;
    bool writeEntry(std::size_t index, std::uint64_t entryHi,
                    std::uint8_t asid, std::uint32_t evenPfn,
                    std::uint32_t oddPfn, bool evenValid, bool oddValid,
                    bool evenDirty, bool oddDirty, bool global,
                    std::uint32_t pageMask = 0, bool address64Bit = false) noexcept;
    bool writeEntryWithGlobalBits(std::size_t index, std::uint64_t entryHi,
                    std::uint8_t asid, std::uint32_t evenPfn,
                    std::uint32_t oddPfn, bool evenValid, bool oddValid,
                    bool evenDirty, bool oddDirty, bool evenGlobal,
                    bool oddGlobal, std::uint32_t pageMask = 0,
                    bool address64Bit = false, std::uint8_t evenCache = 0,
                    std::uint8_t oddCache = 0) noexcept;
    bool readEntry(std::size_t index, TlbEntryData& entry) const noexcept;
    int probe(std::uint64_t virtualAddress, std::uint8_t asid,
              bool address64Bit = false,
              bool* multipleMatches = nullptr) const noexcept;
    TlbResult translate(std::uint64_t virtualAddress, std::uint8_t asid,
                        bool store, std::uint32_t& physicalAddress,
                        bool address64Bit = false,
                        bool* multipleMatches = nullptr) const noexcept;
    std::size_t size() const noexcept;

private:
    struct Entry {
        std::uint64_t vpn2 = 0;
        std::uint32_t pageMask = 0;
        std::uint8_t asid = 0;
        std::uint32_t pfn[2]{};
        std::uint8_t cache[2]{};
        bool valid[2]{};
        bool dirty[2]{};
        bool global[2]{};
        bool occupied = false;
    };
    std::array<Entry, kEntryCount> entries_{};
};

} // namespace m64plus::n64
