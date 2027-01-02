#pragma once

#include "rdp_state.h"

#include <cstddef>
#include <cstdint>

namespace n64vk { namespace rdp {

class RdpDepthMemory;
struct TriangleSubscanlineSpan;
struct TriangleEdgeSetup;
struct TriangleDepthCoefficients;

// The core exposes N64 RDRAM through a host-endian word-swizzled byte view.
// This view deliberately supports only RGBA16 and RGBA32 color images;
// unsupported image formats are rejected instead of being written incorrectly.
struct FramebufferView {
    uint8_t* rdram;
    size_t rdram_size;
    uint32_t address;
    uint16_t width;
    uint8_t format;
    uint8_t size;
};

struct Rgba8 {
    uint8_t r, g, b, a;
};

bool create_framebuffer_view(uint8_t* rdram, size_t rdram_size,
                            const ImageState& image, FramebufferView* output);
bool write_framebuffer_pixel(const FramebufferView& view, uint32_t x,
                             uint32_t y, const Rgba8& color);
// Writes the RDP fill-color register exactly as the fill cycle does. In
// RGBA16 mode, adjacent pixels select alternating 16-bit halves, with parity
// including the framebuffer base address.
bool write_fill_color_pixel(const FramebufferView& view, uint32_t x,
                            uint32_t y, uint32_t fill_color);
// Rasterizes the RDP fill-cycle rectangle into the currently selected color
// image. Copy/one-cycle/two-cycle modes are intentionally not handled here.
bool rasterize_fill_rectangle(const FramebufferView& view,
                              const RectangleState& rectangle,
                              const ScissorState& scissor,
                              uint32_t fill_color);
bool read_framebuffer_pixel(const FramebufferView& view, uint32_t x,
                            uint32_t y, Rgba8* output);
// Copies framebuffer RGB(A) into the Blender memory-color source. The
// separate memory_alpha coverage input is deliberately preserved: RGBA16's
// one-bit alpha is not a substitute for RDP memory coverage.
bool read_framebuffer_pixel_into_blender_memory(
    const FramebufferView& view, uint32_t x, uint32_t y,
    RdpBlenderInputs* blender_inputs);
// Reads RGBA16's visible alpha bit plus the two shared RDRAM hidden bits.
// RGBA32 is rejected until its coverage semantics are independently verified.
bool read_framebuffer_coverage_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpDepthMemory* memory, bool image_read_enable,
    uint8_t* coverage);
// Atomically loads framebuffer color and reconstructed RGBA16 coverage into
// the Blender memory inputs. No input is changed if either read fails.
bool read_framebuffer_pixel_and_coverage_into_blender_memory(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpDepthMemory* memory, bool image_read_enable,
    RdpBlenderInputs* blender_inputs);
// Loads a horizontal RGBA16 framebuffer run into per-pixel Blender memory
// sources. Existing pixel results, Z addresses and other Blender registers
// are preserved; the entire destination array is unchanged on any read error.
bool read_framebuffer_blender_memory_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpDepthMemory* memory, bool image_read_enable,
    RdpBlenderModePixelInput* pixels, uint16_t pixel_count);
// Atomically writes RGBA16 color and the full 3-bit RDP coverage value.
// The visible alpha bit comes from coverage[2]; hidden bits come from coverage[1:0].
// color.a is intentionally not used as a substitute for RDP coverage.
bool write_framebuffer_pixel_and_coverage_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const Rgba8& color, RdpDepthMemory* memory, uint8_t coverage);
// Writes one final Blender result together with the depth-tested RDP coverage.
// Uncovered pixels and invalid RGB/coverage values are rejected without writes.
bool write_rdp_pixel_result_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel, const RdpBlenderCycleResult& blender,
    RdpDepthMemory* memory);
// Resolves the final Blender cycle and atomically writes the resulting RGBA16
// pixel plus the depth-tested three-bit coverage. The result is committed only
// after both Blender evaluation and framebuffer validation succeed.
bool blend_and_write_rdp_pixel_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel,
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const RdpBlenderInputs& other_inputs,
    bool force_blend, bool color_on_coverage,
    RdpDepthMemory* memory, RdpBlenderCycleResult* output,
    uint8_t shift_a = 0, uint8_t shift_b = 0);
// Mode-driven overload: runs the decoded one-/two-cycle pipeline and commits
// only the final cycle's RGB together with the RDP coverage value.
bool blend_and_write_rdp_pixel_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel,
    const RdpBlenderModeState& mode,
    const RdpBlenderInputs& other_inputs,
    const RdpBlenderShiftResult& shifts,
    RdpDepthMemory* memory, RdpBlenderPipelineResult* output);
// Evaluates a whole row, preflights every framebuffer write, then commits the
// final Blender cycle for every pixel and advances the Delta-Z history together.
bool blend_and_write_rdp_pixel_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output);
// Complete row operation: load prior framebuffer color/coverage, execute the
// decoded Blender mode with Delta-Z history, then commit final RGBA16 pixels.
// Per-pixel inputs, result array and history are committed only on success.
bool process_rdp_blender_framebuffer_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, bool image_read_enable,
    RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output);
// Triangle-result overload: transfers the Z-stage metadata into Blender row
// inputs automatically, then loads memory, blends, and writes the framebuffer.
bool process_rdp_blender_triangle_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpPixelResult* triangle_pixels,
    const RdpBlenderInputs* blender_sources, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, bool image_read_enable,
    RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output);
// Complete one RGBA16 triangle scanline. Coverage/depth and combiner are
// evaluated first, Blender/framebuffer writes follow, and staged Z writes
// commit only after the color row succeeds.
bool rasterize_rdp_triangle_blender_row_rgba16(
    const FramebufferView& view,
    const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
    const TriangleEdgeSetup& edges,
    const TriangleDepthCoefficients& depth_coefficients,
    int16_t sample_y_10_2, const int32_t* sample_x_16_16,
    const RdpState& state, const CombineInputs* pixel_inputs,
    RdpDepthMemory* memory, uint16_t pixel_y,
    const RdpBlenderInputs* blender_sources,
    RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output);

// Exposed for deterministic endian tests and diagnostics.
size_t rdram_host_byte_offset(uint32_t n64_byte_address);

} } // namespace n64vk::rdp
