#pragma once

#include <cstddef>
#include <cstdint>

namespace n64vk { namespace rdp {

enum class DmaReadStatus : uint8_t {
    Complete,
    Empty,
    InvalidInput,
    AddressOutOfRange,
    OutputTooSmall,
};

struct DmaMemoryView {
    const uint32_t* dram_words;
    size_t dram_word_count;
    const uint32_t* dmem_words;
    size_t dmem_word_count;
};

struct DmaReadResult {
    DmaReadStatus status;
    size_t words_written;
    size_t commands_read;
};

// Copies a DPC DMA range into caller-owned storage as 32-bit words.
// Addresses and range length are byte-based; only complete 64-bit RDP
// command units are accepted. XBUS reads wrap within the 4 KiB DMEM window.
DmaReadResult read_dma_commands(
    uint32_t dpc_current,
    uint32_t dpc_end,
    bool xbus_dma,
    const DmaMemoryView& memory,
    uint32_t* output_words,
    size_t output_capacity_words);

} } // namespace n64vk::rdp
