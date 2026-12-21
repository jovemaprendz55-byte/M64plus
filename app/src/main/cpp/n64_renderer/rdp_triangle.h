#pragma once

#include "rdp_command_stream.h"

namespace n64vk { namespace rdp {

// Non-owning view of the optional coefficient blocks in an RDP triangle packet.
// Each block remains in the original two-32-bit-word (64-bit) command order.
struct TriangleCommandView {
    uint8_t opcode = 0;
    bool shade = false;
    bool texture = false;
    bool depth = false;
    const uint32_t* edge_words = nullptr;
    size_t edge_word_count = 0;
    const uint32_t* shade_words = nullptr;
    size_t shade_word_count = 0;
    const uint32_t* texture_words = nullptr;
    size_t texture_word_count = 0;
    const uint32_t* depth_words = nullptr;
    size_t depth_word_count = 0;
};

// Splits a complete triangle packet into its edge, shade, texture and depth
// coefficient blocks. It does not interpret coefficients or rasterize pixels.
bool decode_triangle_command(const CommandView& command,
                             TriangleCommandView* triangle);

} } // namespace n64vk::rdp
