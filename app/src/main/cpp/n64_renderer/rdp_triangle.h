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

// Decoded signed 16.16 shade values. Integer and fractional 16-bit halves
// are joined per channel; interpolation is a separate stage.
struct TriangleShadeCoefficients {
    int32_t rgba[4]{};
    int32_t drdx[4]{};
    int32_t drde[4]{};
    int32_t drdy[4]{};
};

// Decoded signed 16.16 texture and depth values. Interpolation remains separate.
struct TriangleTextureCoefficients {
    int32_t stw[4]{};
    int32_t dstdx[4]{};
    int32_t dstde[4]{};
    int32_t dstdy[4]{};
};

struct TriangleDepthCoefficients {
    int32_t z = 0;
    int32_t dzdx = 0;
    int32_t dzde = 0;
    int32_t dzdy = 0;
};

// Raw perspective texture coordinates at a caller-selected RDP sample.
// S, T and W remain signed 16.16 values; perspective division, tile
// addressing, filtering and texel fetch are later stages.
struct TriangleTextureSample {
    int32_t s = 0;
    int32_t t = 0;
    int32_t w = 0;
};
// Converts interpolated homogeneous S/T/W into perspective-correct S/T.
// Inputs and outputs are signed 16.16. A zero W or out-of-range quotient
// is rejected without modifying either output.
bool perspective_divide_triangle_texture_sample_16_16(
        const TriangleTextureSample& sample, int32_t* s_out, int32_t* t_out);

// Evaluates a signed 16.16 attribute from an edge-anchored base value.
// x_offset_pixels is the integer-pixel offset from the current major-edge X;
// edge_steps is the integer number of major-edge scanline steps from the base.
// This is a mathematical fixed-point stage, not the RDP's subpixel rounding/fixup.
bool interpolate_triangle_attribute_16_16(int32_t base, int32_t d_dx,
                                           int32_t d_de, int32_t x_offset_pixels,
                                           int32_t edge_steps, int32_t* output);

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

// One RDP vertical sub-scanline. X bounds are quantized to 1/8-pixel units.
// valid=false means this sub-scanline receives no coverage.
struct TriangleSubscanlineSpan {
    int16_t y_subscanline = 0;
    int32_t left_subpixel = 0;
    int32_t right_subpixel = 0;
    bool lower_half = false;
    bool valid = false;
};

// Evaluates the four 1/4-pixel vertical samples belonging to one framebuffer row.
// This prepares 8-way horizontal subpixel bounds; it does not yet calculate the
// RDP coverage mask or the final 3-bit coverage value.
bool evaluate_triangle_subscanlines(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                    TriangleSubscanlineSpan output[4]);

// Converts a 4x4 subpixel mask into the RDP's 0..8 coverage count.
// The hardware coverage dither mask selects eight of the sixteen samples.
uint8_t triangle_subpixel_coverage_value(uint16_t subpixel_mask);

// Evaluates and clips the four sub-scanline spans to the RDP scissor and framebuffer.
// Scissor X/Y use 10.2 units; span X uses 1/8-pixel units.
bool prepare_triangle_coverage_row(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                   const ScissorState& scissor, uint16_t framebuffer_width,
                                   TriangleSubscanlineSpan output[4]);

// Builds the 16-bit coverage mask for one pixel from four quantized sub-scanline spans.
// Pixel X is in framebuffer coordinates; mask bits use row-major 4x4 positions.
uint16_t triangle_subpixel_mask_for_pixel(const TriangleSubscanlineSpan spans[4],
                                          int32_t pixel_x);

// Returns the 0..8 selected-sample coverage count for one pixel.
uint8_t triangle_pixel_coverage_value(const TriangleSubscanlineSpan spans[4],
                                      int32_t pixel_x);
// Reproduces the RDP coverage-mask derivative lookup. Offsets are the
// hardware 0..3 subpixel correction coordinates used by Z/shade correction.
bool triangle_pixel_coverage_derivatives(const TriangleSubscanlineSpan spans[4],
                                         int32_t pixel_x,
                                         uint8_t* offset_x, uint8_t* offset_y);

// Evaluates every pixel in a prepared row: coverage comes from the triangle
// sampler and covered pixels pass through the current RDP combiner. This is an
// intermediate row result, not a framebuffer write or final blender operation.
bool evaluate_triangle_pixel_row(const TriangleSubscanlineSpan spans[4],
                                 uint16_t framebuffer_width, const RdpState& state,
                                 bool two_cycle, const CombineInputs& dynamic_inputs,
                                 RdpPixelResult* pixels);
bool evaluate_triangle_pixel_row_with_inputs(const TriangleSubscanlineSpan spans[4],
                                             uint16_t framebuffer_width, const RdpState& state,
                                             bool two_cycle, const CombineInputs* pixel_inputs,
                                             RdpPixelResult* pixels);

// Writes one row of 0..8 coverage values, one byte per framebuffer pixel.
// Pixels outside the supplied spans are explicitly cleared to zero.
bool rasterize_triangle_coverage_row(const TriangleSubscanlineSpan spans[4],
                                     uint16_t framebuffer_width, uint8_t* coverage);

// Prepares one triangle row against scissor/framebuffer bounds and writes its
// per-pixel 0..8 coverage values. A false return means invalid input/setup;
// a valid row with no covered samples succeeds and writes zeros.
bool rasterize_triangle_coverage_scanline(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                          const ScissorState& scissor,
                                          uint16_t framebuffer_width, uint8_t* coverage);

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
bool decode_triangle_shade_coefficients(const TriangleCommandView& triangle,
                                       TriangleShadeCoefficients* coefficients);
// Evaluates all four shade channels from the same edge-relative sample.
// Output is committed only if every channel remains representable in signed 16.16.
// Converts signed 16.16 shade channels to clamped 8-bit framebuffer color.
// Fractional bits are discarded after signed range handling.
bool convert_triangle_shade_to_rgba8(const int32_t rgba_16_16[4],
                                     uint8_t rgba8[4]);

bool interpolate_triangle_shade_16_16(const TriangleShadeCoefficients& coefficients,
                                      int32_t x_offset_pixels, int32_t edge_steps,
                                      int32_t rgba[4]);
// Evaluates shade from the caller-selected (XH,YH)-relative sample:
//   base + dRdx*x_offset + dRde*y_edge_offset.
// Both offsets are signed 16.16 pixel distances. dRde advances the varying
// along the major edge; dRdy is reserved for subpixel coverage correction and
// LOD, and is deliberately not added to the regular sample interpolation.
// The caller must calculate the major-edge X at the sample Y and choose the
// actual RDP sample phase; this helper does not apply coverage fixups.
bool interpolate_triangle_shade_sample_16_16(
        const TriangleShadeCoefficients& coefficients,
        int32_t x_offset_16_16, int32_t y_edge_offset_16_16,
        int32_t rgba[4]);
// Evaluates a pixel/sample relative to the triangle's documented (XH,YH)
// shade anchor. The major-edge X is first evaluated at sample_y_10_2; the
// caller supplies sample_x_16_16 and the desired Y sub-scanline. This computes
// base + dRdx*(sample_x - XH(sample_y)) + dRde*(sample_y - YH).
// It does not apply dRdy-based coverage correction or final shade clamping.
bool evaluate_triangle_shade_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleShadeCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        int32_t rgba[4]);
// Builds per-pixel combiner inputs from caller-selected shade sample X values.
// The caller chooses the RDP sample phase; this routine only evaluates shade
// for covered pixels, converts it to 8-bit channels, and preserves other inputs.
// Output is committed only after every covered sample succeeds.
bool prepare_triangle_shade_inputs_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleShadeCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        const CombineInputs& base_inputs,
        CombineInputs* pixel_inputs);

// Evaluates a generic mathematical XY plane from a caller-defined origin.
// This is not the main RDP shade path: dRdy is reserved for coverage/LOD correction.
bool interpolate_triangle_shade_xy_16_16(const TriangleShadeCoefficients& coefficients,
                                         int32_t x_offset_pixels, int32_t y_offset_pixels,
                                         int32_t rgba[4]);
// Evaluates shade at signed 16.16 pixel offsets from a caller-defined origin.
// Derivatives are 16.16 per pixel; fractional products are truncated toward zero.
bool interpolate_triangle_shade_subpixel_16_16(const TriangleShadeCoefficients& coefficients,
                                               int32_t x_offset_16_16,
                                               int32_t y_offset_16_16,
                                               int32_t rgba[4]);

bool decode_triangle_texture_coefficients(const TriangleCommandView& triangle,
                                         TriangleTextureCoefficients* coefficients);
// Interpolates the decoded S/T/W plane using horizontal and major-edge
// derivatives. Offsets are signed 16.16 pixel distances from the XH/YH anchor.
bool interpolate_triangle_texture_sample_16_16(
        const TriangleTextureCoefficients& coefficients,
        int32_t x_offset_16_16, int32_t y_edge_offset_16_16,
        TriangleTextureSample* output);
// Evaluates S/T/W relative to XH/YH at a caller-selected sample position.
// This does not perform perspective division or choose a hardware sample phase.
bool evaluate_triangle_texture_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleTextureCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        TriangleTextureSample* output);
// Prepares per-pixel S/T/W values only for covered pixels. Uncovered entries
// are zeroed; output is committed only if all covered samples are representable.
bool prepare_triangle_texture_samples_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleTextureCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        TriangleTextureSample* samples);
// Applies tile shift, origin, clamp, mask and mirror to perspective-divided
// signed 16.16 S/T coordinates. This is a bounded coordinate-stage model;
// exact hardware ordering and edge behavior still require conformance tests.
bool process_triangle_texture_coordinates_for_tile_16_16(
        int32_t s_16_16, int32_t t_16_16, uint8_t tile_index,
        const RdpState& state, int32_t* s_out, int32_t* t_out);

bool decode_triangle_depth_coefficients(const TriangleCommandView& triangle,
                                       TriangleDepthCoefficients* coefficients);
// Evaluates Z from the XH/YH anchor at a caller-selected sample. Values and
// derivatives are signed 16.16; offsets are pixel distances. This is only
// arithmetic interpolation: N64 Z encoding, precision, compression, compare,
// and hidden-bit behavior are deliberately not implied by this helper.

// Prepares raw signed 16.16 Z samples only for pixels with nonzero RDP
// coverage. Uncovered entries are zeroed; no conversion to internal RDP Z,
// Delta-Z calculation, comparison, or framebuffer update is performed.
bool prepare_triangle_depth_samples_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        int32_t* depth_samples_16_16);

// Applies exact coverage-mask offsets to interpolated pixel Z and converts
// covered pixels to internal 18-bit RDP Z. Delta-Z and Z compare remain later stages.
bool prepare_triangle_corrected_z_row(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        uint32_t* z_samples_0_15_3);

struct RdpDepthMemory;
struct RdpZCompareResult;

// Runs one triangle row through coverage, corrected pixel Z, Delta-Z selection,
// Z comparison and optional Z-image update. memory_coverage supplies existing
// per-pixel coverage; this stage does not infer it from color alpha. The Z image
// uses the active SetColorImage width as its halfword stride. Results commit after preflight.

// Evaluates a covered triangle row through the combiner and Z test. Color is
// calculated first; depth-rejected pixels are suppressed from the returned row.
// This remains an intermediate result: blender and framebuffer writes are separate.
bool evaluate_triangle_pixel_row_with_depth(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        const RdpState& state, bool two_cycle, const CombineInputs* pixel_inputs,
        RdpDepthMemory* depth_memory, uint16_t pixel_y,
        const uint8_t* memory_coverage, bool antialias_enable, bool force_blend,
        RdpPixelResult* pixels, bool defer_z_writeback = false);

bool evaluate_triangle_depth_test_row(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        const RdpState& state, RdpDepthMemory* depth_memory, uint16_t pixel_y,
        const uint8_t* memory_coverage, bool antialias_enable, bool force_blend,
        RdpZCompareResult* results,
        const RdpPixelResult* coverage_source = nullptr,
        bool defer_z_writeback = false);

// Validates all deferred Z writes without changing depth memory.
bool preflight_rdp_triangle_z_row(const RdpState& state,
                                 RdpDepthMemory* depth_memory,
                                 const RdpPixelResult* pixels,
                                 uint16_t pixel_count);
// Commits Z updates staged by evaluate_triangle_pixel_row_with_depth(..., true).
// The whole row is preflighted before the first Z write.
bool commit_rdp_triangle_z_row(const RdpState& state,
                               RdpDepthMemory* depth_memory,
                               const RdpPixelResult* pixels,
                               uint16_t pixel_count);

bool evaluate_triangle_depth_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleDepthCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        int32_t* z_out);

} } // namespace n64vk::rdp
