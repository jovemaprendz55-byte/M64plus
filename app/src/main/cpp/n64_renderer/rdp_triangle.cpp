#include "rdp_triangle.h"

namespace n64vk { namespace rdp {

bool decode_triangle_command(const CommandView& command,
                             TriangleCommandView* triangle) {
    if (!triangle || !command.words || command.opcode < 0x08 ||
        command.opcode > 0x0f || command.word_count != command_word_count(command.opcode)) {
        return false;
    }

    TriangleCommandView decoded;
    decoded.opcode = command.opcode;
    decoded.shade = (command.opcode & 0x04u) != 0;
    decoded.texture = (command.opcode & 0x02u) != 0;
    decoded.depth = (command.opcode & 0x01u) != 0;

    size_t offset = 0;
    decoded.edge_words = command.words;
    decoded.edge_word_count = 8;
    offset += decoded.edge_word_count;

    if (decoded.shade) {
        decoded.shade_words = command.words + offset;
        decoded.shade_word_count = 16;
        offset += decoded.shade_word_count;
    }
    if (decoded.texture) {
        decoded.texture_words = command.words + offset;
        decoded.texture_word_count = 16;
        offset += decoded.texture_word_count;
    }
    if (decoded.depth) {
        decoded.depth_words = command.words + offset;
        decoded.depth_word_count = 4;
        offset += decoded.depth_word_count;
    }

    if (offset != command.word_count) return false;
    *triangle = decoded;
    return true;
}

} } // namespace n64vk::rdp
