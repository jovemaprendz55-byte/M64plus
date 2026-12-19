#include "rdp_command_stream.h"
\n#include <cstring>

namespace n64vk::rdp {
namespace {

// RDP packets are encoded as 64-bit words. Triangle opcodes 0x08..0x0f
// have command-specific packet sizes; texture rectangles use two 64-bit
// words. All other currently defined RDP commands are one 64-bit word.
constexpr uint8_t kWords64ByOpcode[64] = {
    1, 1, 1, 1, 1, 1, 1, 1,
    4, 6, 12, 14, 12, 14, 20, 22,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 2, 2, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
};

} // namespace

size_t command_word_count(uint8_t opcode) {
    if (opcode >= 64) return 0;
    return static_cast<size_t>(kWords64ByOpcode[opcode]) * 2u;
}

DecodeStatus decode_command_stream(
    const uint32_t* words,
    size_t word_count,
    CommandCallback callback,
    void* user,
    size_t* consumed_words) {
    if (consumed_words) *consumed_words = 0;
    if ((!words && word_count != 0) || !callback)
        return DecodeStatus::InvalidInput;

    size_t offset = 0;
    while (offset < word_count) {
        // The RDP opcode occupies bits 24..29 of the first 32-bit word.
        const uint8_t opcode =
            static_cast<uint8_t>((words[offset] >> 24u) & 0x3fu);
        const size_t packet_words = command_word_count(opcode);
        if (packet_words == 0)
            return DecodeStatus::InvalidInput;
        if (packet_words > word_count - offset) {
            if (consumed_words) *consumed_words = offset;
            return DecodeStatus::IncompleteCommand;
        }

        const CommandView view{opcode, words + offset, packet_words};
        if (!callback(view, user)) {
            if (consumed_words) *consumed_words = offset;
            return DecodeStatus::InvalidInput;
        }
        offset += packet_words;
    }

    if (consumed_words) *consumed_words = offset;
    return DecodeStatus::Complete;
}

} // namespace n64vk::rdp
