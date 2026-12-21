#pragma once

#include "rdp_command_stream.h"
#include "rdp_state.h"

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

// X coordinates and slopes are signed 16.16. Y and sample_y use 10.2 units.
// The returned X values remain 16.16; this evaluates edges only, not pixel coverage.
struct TriangleSpan {
    int32_t left_x = 0;
    int32_t right_x = 0;
    bool lower_half = false;
};

bool evaluate_triangle_edges_at_y(const TriangleEdgeSetup& edges, int16_t sample_y,
                                  TriangleSpan* span);

// Clips continuous 16.16 X edges against the RDP 10.2 scissor rectangle.
// This does not quantize to pixels or implement sample coverage.
bool clip_triangle_span_to_scissor(const TriangleSpan& input, int16_t sample_y,
                                   const ScissorState& scissor, TriangleSpan* output);

// Converts a clipped continuous 16.16 interval into conservative integer pixel
// bounds [first_pixel, end_pixel). Coverage/sample rules are intentionally separate.
struct TrianglePixelSpan {
    int32_t first_pixel = 0;
    int32_t end_pixel = 0;
    bool lower_half = false;
};

bool quantize_triangle_span_to_pixels(const TriangleSpan& input,
                                      TrianglePixelSpan* output);

// Restricts an integer pixel interval to the color-image width [0, width).
// This is target-bound clipping only; it does not decide pixel coverage.
bool clip_triangle_pixel_span_to_width(const TrianglePixelSpan& input, uint16_t width,
                                       TrianglePixelSpan* output);

// Runs the current conservative span preparation stages in order.
bool prepare_triangle_pixel_span(const TriangleSpan& input, int16_t sample_y,
                                 const ScissorState& scissor, uint16_t framebuffer_width,
                                 TrianglePixelSpan* output);

// Evaluates one caller-selected Y sample, then applies scissor, pixel-bound,
// and framebuffer-width preparation. This is not a scanline coverage rule.
bool prepare_triangle_scanline_span(const TriangleEdgeSetup& edges, int16_t sample_y,
                                    const ScissorState& scissor, uint16_t framebuffer_width,
                                    TrianglePixelSpan* output);

bool decode_triangle_command(const CommandView& command, TriangleCommandView* triangle);
bool decode_triangle_edge_setup(const TriangleCommandView& triangle, TriangleEdgeSetup* setup);

} } // namespace n64vk::rdp
