#include "rdp_triangle.h"

namespace n64vk { namespace rdp {
namespace {
inline int32_t sign_extend_14(uint32_t value) {
    value &= 0x3fffu;
    return (value & 0x2000u) ? static_cast<int32_t>(value | 0xffffc000u)
                             : static_cast<int32_t>(value);
}
inline int32_t signed_word(uint32_t value) {
    return static_cast<int32_t>(value);
}
}

bool decode_triangle_command(const CommandView& command, TriangleCommandView* triangle) {
    if (!triangle || !command.words || command.opcode < 0x08 ||
        command.opcode > 0x0f || command.word_count != command_word_count(command.opcode))
        return false;

    TriangleCommandView decoded;
    decoded.opcode = command.opcode;
    decoded.shade = (command.opcode & 0x04u) != 0;
    decoded.texture = (command.opcode & 0x02u) != 0;
    decoded.depth = (command.opcode & 0x01u) != 0;

    size_t offset = 0;
    decoded.edge_words = command.words;
    decoded.edge_word_count = 8;
    offset += 8;
    if (decoded.shade) {
        decoded.shade_words = command.words + offset;
        decoded.shade_word_count = 16;
        offset += 16;
    }
    if (decoded.texture) {
        decoded.texture_words = command.words + offset;
        decoded.texture_word_count = 16;
        offset += 16;
    }
    if (decoded.depth) {
        decoded.depth_words = command.words + offset;
        decoded.depth_word_count = 4;
        offset += 4;
    }
    if (offset != command.word_count) return false;
    *triangle = decoded;
    return true;
}

bool decode_triangle_edge_setup(const TriangleCommandView& triangle, TriangleEdgeSetup* setup) {
    if (!setup || !triangle.edge_words || triangle.edge_word_count != 8 ||
        triangle.opcode < 0x08 || triangle.opcode > 0x0f)
        return false;

    const uint32_t* w = triangle.edge_words;
    TriangleEdgeSetup decoded{};
    decoded.left_major = (w[0] & (1u << 23)) == 0;
    decoded.tile = static_cast<uint8_t>((w[0] >> 16) & 7u);
    decoded.yl = static_cast<int16_t>(sign_extend_14(w[0]));
    decoded.ym = static_cast<int16_t>(sign_extend_14(w[1] >> 16));
    decoded.yh = static_cast<int16_t>(sign_extend_14(w[1]));
    decoded.xl = signed_word(w[2]);
    decoded.dxldy = signed_word(w[3]);
    decoded.xh = signed_word(w[4]);
    decoded.dxhdy = signed_word(w[5]);
    decoded.xm = signed_word(w[6]);
    decoded.dxmdy = signed_word(w[7]);
    *setup = decoded;
    return true;
}

} } // namespace n64vk::rdp
