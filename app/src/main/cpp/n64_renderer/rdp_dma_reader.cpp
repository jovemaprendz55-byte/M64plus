#include "rdp_dma_reader.h"

namespace n64vk { namespace rdp {
namespace {
constexpr uint32_t kDpcAddressMask = 0x00fffff8u;
constexpr size_t kDmemBytes = 4096u;
constexpr size_t kDmemWordMask = (kDmemBytes / sizeof(uint32_t)) - 1u;
}

DmaReadResult read_dma_commands(
    uint32_t dpc_current,
    uint32_t dpc_end,
    bool xbus_dma,
    const DmaMemoryView& memory,
    uint32_t* output_words,
    size_t output_capacity_words) {
    DmaReadResult result{DmaReadStatus::InvalidInput, 0, 0};

    if (!output_words && output_capacity_words != 0)
        return result;

    const uint32_t start = dpc_current & kDpcAddressMask;
    const uint32_t end = dpc_end & kDpcAddressMask;
    if (end <= start) {
        result.status = DmaReadStatus::Empty;
        return result;
    }

    const size_t byte_count = static_cast<size_t>(end - start);
    if ((byte_count & 7u) != 0u)
        return result;

    const size_t command_count = byte_count / 8u;
    const size_t required_words = command_count * 2u;
    if (required_words > output_capacity_words) {
        result.status = DmaReadStatus::OutputTooSmall;
        return result;
    }

    if (xbus_dma) {
        if (!memory.dmem_words ||
            memory.dmem_word_count < kDmemBytes / sizeof(uint32_t)) {
            return result;
        }

        size_t byte_offset = start & 0x0ff8u;
        for (size_t command = 0; command < command_count; ++command) {
            const size_t word_index =
                (byte_offset / sizeof(uint32_t)) & kDmemWordMask;
            output_words[command * 2u] = memory.dmem_words[word_index];
            output_words[command * 2u + 1u] =
                memory.dmem_words[(word_index + 1u) & kDmemWordMask];
            byte_offset = (byte_offset + 8u) & 0x0fffu;
        }
    } else {
        if (!memory.dram_words)
            return result;

        size_t byte_offset = start;
        for (size_t command = 0; command < command_count; ++command) {
            const size_t word_index = byte_offset / sizeof(uint32_t);
            if (word_index >= memory.dram_word_count ||
                memory.dram_word_count - word_index < 2u) {
                result.status = DmaReadStatus::AddressOutOfRange;
                result.words_written = 0;
                result.commands_read = 0;
                return result;
            }
            output_words[command * 2u] = memory.dram_words[word_index];
            output_words[command * 2u + 1u] =
                memory.dram_words[word_index + 1u];
            byte_offset += 8u;
        }
    }

    result.status = DmaReadStatus::Complete;
    result.words_written = required_words;
    result.commands_read = command_count;
    return result;
}

} } // namespace n64vk::rdp
