#pragma once

#include "rdp_command_stream.h"

namespace n64vk { namespace rdp {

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

struct TriangleEdgeSetup {
    bool left_major = false;
    uint8_t tile = 0;
    int16_t yl = 0;
    int16_t ym = 0;
    int16_t yh = 0;
    int32_t xl = 0;
    int32_t dxldy = 0;
    int32_t xh = 0;
    int32_t dxhdy = 0;
    int32_t xm = 0;
    int32_t dxmdy = 0;
};

bool decode_triangle_command(const CommandView& command, TriangleCommandView* triangle);
bool decode_triangle_edge_setup(const TriangleCommandView& triangle, TriangleEdgeSetup* setup);

} } // namespace n64vk::rdp
