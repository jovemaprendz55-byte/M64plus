#include "rdp_framebuffer.h"
#include "rdp_depth.h"
#include "rdp_triangle.h"

#include <limits>
#include <new>

namespace n64vk { namespace rdp {
namespace {

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
constexpr uint32_t kByteAddressXor = 0u;
#else
// Mupen64Plus stores N64 big-endian bytes in 32-bit-swizzled host RDRAM.
constexpr uint32_t kByteAddressXor = 3u;
#endif

bool valid_view(const FramebufferView& view) {
    return view.rdram != nullptr && view.width != 0 &&
           view.format == 0 && (view.size == 2 || view.size == 3);
}

bool pixel_byte_address(const FramebufferView& view, uint32_t x, uint32_t y,
                        uint32_t byte_in_pixel, uint32_t* output) {
    if (!output || !valid_view(view) || x >= view.width) return false;
    const uint64_t pixel = static_cast<uint64_t>(y) * view.width + x;
    const uint64_t bytes_per_pixel = view.size == 2 ? 2u : 4u;
    const uint64_t address = static_cast<uint64_t>(view.address) +
                             pixel * bytes_per_pixel + byte_in_pixel;
    if (byte_in_pixel >= bytes_per_pixel ||
        address >= static_cast<uint64_t>(view.rdram_size) ||
        address > std::numeric_limits<uint32_t>::max())
        return false;
    const size_t host_offset = rdram_host_byte_offset(static_cast<uint32_t>(address));
    if (host_offset >= view.rdram_size) return false;
    *output = static_cast<uint32_t>(address);
    return true;
}

bool write_rdram_byte(const FramebufferView& view, uint32_t n64_address,
                      uint8_t value) {
    const size_t offset = rdram_host_byte_offset(n64_address);
    if (offset >= view.rdram_size) return false;
    view.rdram[offset] = value;
    return true;
}

bool read_rdram_byte(const FramebufferView& view, uint32_t n64_address,
                     uint8_t* output) {
    if (!output) return false;
    const size_t offset = rdram_host_byte_offset(n64_address);
    if (offset >= view.rdram_size) return false;
    *output = view.rdram[offset];
    return true;
}

uint8_t expand5(uint16_t value) {
    const uint8_t v = static_cast<uint8_t>(value & 0x1fu);
    return static_cast<uint8_t>((v << 3u) | (v >> 2u));
}

} // namespace

size_t rdram_host_byte_offset(uint32_t n64_byte_address) {
    return static_cast<size_t>(n64_byte_address ^ kByteAddressXor);
}

bool create_framebuffer_view(uint8_t* rdram, size_t rdram_size,
                            const ImageState& image, FramebufferView* output) {
    if (!output || !rdram || image.format != 0 ||
        (image.size != 2 && image.size != 3) || image.width == 0 ||
        static_cast<uint64_t>(image.address) >= rdram_size)
        return false;

    const FramebufferView view{
        rdram, rdram_size, image.address, image.width, image.format, image.size
    };
    *output = view;
    return true;
}

bool write_framebuffer_pixel(const FramebufferView& view, uint32_t x,
                             uint32_t y, const Rgba8& color) {
    if (!valid_view(view)) return false;
    const uint32_t bytes_per_pixel = view.size == 2 ? 2u : 4u;
    uint32_t addresses[4] = {};
    for (uint32_t i = 0; i < bytes_per_pixel; ++i) {
        if (!pixel_byte_address(view, x, y, i, &addresses[i])) return false;
    }

    if (view.size == 2) {
        const uint16_t packed = static_cast<uint16_t>(
            ((static_cast<uint16_t>(color.r) >> 3u) << 11u) |
            ((static_cast<uint16_t>(color.g) >> 3u) << 6u) |
            ((static_cast<uint16_t>(color.b) >> 3u) << 1u) |
            (color.a >= 128u ? 1u : 0u));
        return write_rdram_byte(view, addresses[0],
                                static_cast<uint8_t>(packed >> 8u)) &&
               write_rdram_byte(view, addresses[1],
                                static_cast<uint8_t>(packed & 0xffu));
    }

    return write_rdram_byte(view, addresses[0], color.r) &&
           write_rdram_byte(view, addresses[1], color.g) &&
           write_rdram_byte(view, addresses[2], color.b) &&
           write_rdram_byte(view, addresses[3], color.a);
}

bool write_fill_color_pixel(const FramebufferView& view, uint32_t x,
                            uint32_t y, uint32_t fill_color) {
    if (!valid_view(view)) return false;
    const uint32_t bytes_per_pixel = view.size == 2 ? 2u : 4u;
    uint32_t addresses[4] = {};
    for (uint32_t i = 0; i < bytes_per_pixel; ++i) {
        if (!pixel_byte_address(view, x, y, i, &addresses[i])) return false;
    }

    if (view.size == 2) {
        const uint64_t pixel_index =
            (static_cast<uint64_t>(view.address) >> 1u) +
            static_cast<uint64_t>(y) * view.width + x;
        const uint16_t value = (pixel_index & 1u)
            ? static_cast<uint16_t>(fill_color & 0xffffu)
            : static_cast<uint16_t>(fill_color >> 16u);
        return write_rdram_byte(view, addresses[0],
                                static_cast<uint8_t>(value >> 8u)) &&
               write_rdram_byte(view, addresses[1],
                                static_cast<uint8_t>(value & 0xffu));
    }

    return write_rdram_byte(view, addresses[0],
                            static_cast<uint8_t>(fill_color >> 24u)) &&
           write_rdram_byte(view, addresses[1],
                            static_cast<uint8_t>(fill_color >> 16u)) &&
           write_rdram_byte(view, addresses[2],
                            static_cast<uint8_t>(fill_color >> 8u)) &&
           write_rdram_byte(view, addresses[3],
                            static_cast<uint8_t>(fill_color & 0xffu));
}

bool rasterize_fill_rectangle(const FramebufferView& view,
                              const RectangleState& rectangle,
                              const ScissorState& scissor,
                              uint32_t fill_color) {
    if (!valid_view(view) || rectangle.xl >= rectangle.xh ||
        rectangle.yh > rectangle.yl || scissor.xh >= scissor.xl ||
        scissor.yh >= scissor.yl)
        return false;

    // RDP coordinates are 10.2. The fill-cycle lower Y edge is extended
    // through the final sub-scanline, matching the hardware fill rule.
    const uint16_t bottom = static_cast<uint16_t>(rectangle.yl | 3u);
    TriangleEdgeSetup edges{};
    edges.left_major = false;
    edges.yh = static_cast<int16_t>(rectangle.yh);
    edges.ym = static_cast<int16_t>(bottom);
    edges.yl = static_cast<int16_t>(bottom);
    edges.xh = static_cast<int32_t>(rectangle.xh) << 14u;
    edges.xm = static_cast<int32_t>(rectangle.xl) << 14u;
    edges.xl = edges.xm;

    const int32_t first_row = static_cast<int32_t>(rectangle.yh) / 4;
    const int32_t last_row = (static_cast<int32_t>(bottom) - 1) / 4;
    if (last_row < first_row) return true;

    // Preflight all covered pixels first. A framebuffer that reaches beyond
    // RDRAM must fail without leaving a partially drawn rectangle behind.
    for (int32_t y = first_row; y <= last_row; ++y) {
        TriangleSubscanlineSpan spans[4]{};
        if (!prepare_triangle_coverage_row(edges, static_cast<int16_t>(y),
                                           scissor, view.width, spans))
            return false;
        for (uint32_t x = 0; x < view.width; ++x) {
            if (triangle_pixel_coverage_value(spans, static_cast<int32_t>(x)) == 0)
                continue;
            uint32_t addresses[4] = {};
            const uint32_t bytes_per_pixel = view.size == 2 ? 2u : 4u;
            for (uint32_t byte = 0; byte < bytes_per_pixel; ++byte) {
                if (!pixel_byte_address(view, x, static_cast<uint32_t>(y),
                                        byte, &addresses[byte]))
                    return false;
            }
        }
    }

    for (int32_t y = first_row; y <= last_row; ++y) {
        TriangleSubscanlineSpan spans[4]{};
        if (!prepare_triangle_coverage_row(edges, static_cast<int16_t>(y),
                                           scissor, view.width, spans))
            return false;
        for (uint32_t x = 0; x < view.width; ++x) {
            if (triangle_pixel_coverage_value(spans, static_cast<int32_t>(x)) != 0 &&
                !write_fill_color_pixel(view, x, static_cast<uint32_t>(y),
                                        fill_color))
                return false;
        }
    }
    return true;
}

bool read_framebuffer_pixel(const FramebufferView& view, uint32_t x,
                            uint32_t y, Rgba8* output) {
    if (!output || !valid_view(view)) return false;
    const uint32_t bytes_per_pixel = view.size == 2 ? 2u : 4u;
    uint32_t addresses[4] = {};
    uint8_t bytes[4] = {};
    for (uint32_t i = 0; i < bytes_per_pixel; ++i) {
        if (!pixel_byte_address(view, x, y, i, &addresses[i]) ||
            !read_rdram_byte(view, addresses[i], &bytes[i]))
            return false;
    }

    Rgba8 color{};
    if (view.size == 2) {
        const uint16_t packed = static_cast<uint16_t>(
            (static_cast<uint16_t>(bytes[0]) << 8u) | bytes[1]);
        color.r = expand5(static_cast<uint16_t>(packed >> 11u));
        color.g = expand5(static_cast<uint16_t>(packed >> 6u));
        color.b = expand5(static_cast<uint16_t>(packed >> 1u));
        color.a = (packed & 1u) ? 255u : 0u;
    } else {
        color = Rgba8{bytes[0], bytes[1], bytes[2], bytes[3]};
    }
    *output = color;
    return true;
}


bool read_framebuffer_pixel_into_blender_memory(
    const FramebufferView& view, uint32_t x, uint32_t y,
    RdpBlenderInputs* blender_inputs) {
    if (!blender_inputs) return false;
    Rgba8 pixel{};
    if (!read_framebuffer_pixel(view, x, y, &pixel)) return false;

    // Commit only the memory color. Memory coverage is a distinct RDP signal
    // and must be supplied by the coverage pipeline, not inferred from alpha.
    RdpBlenderInputs candidate = *blender_inputs;
    candidate.memory = CombineRgba(
        static_cast<int32_t>(pixel.r),
        static_cast<int32_t>(pixel.g),
        static_cast<int32_t>(pixel.b),
        static_cast<int32_t>(pixel.a));
    *blender_inputs = candidate;
    return true;
}


bool read_framebuffer_coverage_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpDepthMemory* memory, bool image_read_enable,
    uint8_t* coverage) {
    if (!coverage || !memory || !valid_view(view) || view.size != 2u)
        return false;

    uint32_t address0 = 0;
    uint32_t address1 = 0;
    uint8_t high = 0;
    uint8_t low = 0;
    if (!pixel_byte_address(view, x, y, 0u, &address0) ||
        !pixel_byte_address(view, x, y, 1u, &address1) ||
        (address0 & 1u) != 0u ||
        !read_rdram_byte(view, address0, &high) ||
        !read_rdram_byte(view, address1, &low))
        return false;

    uint8_t result = 7u;
    if (image_read_enable) {
        uint8_t hidden = 0;
        if (!memory->read_hidden_bits(address0, &hidden)) return false;
        const uint16_t packed = static_cast<uint16_t>(
            (static_cast<uint16_t>(high) << 8u) | low);
        result = static_cast<uint8_t>(((packed & 1u) << 2u) | hidden);
    }
    *coverage = result;
    return true;
}

bool write_framebuffer_pixel_and_coverage_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const Rgba8& color, RdpDepthMemory* memory, uint8_t coverage) {
    if (!memory || coverage > 7u || !valid_view(view) || view.size != 2u ||
        !memory->is_bound_to_rdram(view.rdram, view.rdram_size))
        return false;

    uint32_t address0 = 0u;
    uint32_t address1 = 0u;
    if (!pixel_byte_address(view, x, y, 0u, &address0) ||
        !pixel_byte_address(view, x, y, 1u, &address1) ||
        (address0 & 1u) != 0u)
        return false;

    // Validate the sideband word before changing either storage domain.
    uint8_t previous_hidden = 0u;
    if (!memory->read_hidden_bits(address0, &previous_hidden))
        return false;

    const uint16_t packed = static_cast<uint16_t>(
        ((static_cast<uint16_t>(color.r) >> 3u) << 11u) |
        ((static_cast<uint16_t>(color.g) >> 3u) << 6u) |
        ((static_cast<uint16_t>(color.b) >> 3u) << 1u) |
        ((coverage >> 2u) & 1u));
    const size_t high_offset = rdram_host_byte_offset(address0);
    const size_t low_offset = rdram_host_byte_offset(address1);
    if (high_offset >= view.rdram_size || low_offset >= view.rdram_size)
        return false;

    // write_hidden_bits is now guaranteed to address a valid word and a
    // two-bit value. Once it succeeds, the preflighted byte stores cannot fail.
    if (!memory->write_hidden_bits(address0,
                                   static_cast<uint8_t>(coverage & 3u)))
        return false;
    view.rdram[high_offset] = static_cast<uint8_t>(packed >> 8u);
    view.rdram[low_offset] = static_cast<uint8_t>(packed & 0xffu);
    return true;
}


bool blend_and_write_rdp_pixel_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel,
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const RdpBlenderInputs& other_inputs,
    bool force_blend, bool color_on_coverage,
    RdpDepthMemory* memory, RdpBlenderCycleResult* output,
    uint8_t shift_a, uint8_t shift_b) {
    if (!output || !memory) return false;

    RdpBlenderCycleResult candidate{};
    if (!evaluate_rdp_blender_pixel(
            selectors, cycle_index, pixel, other_inputs,
            force_blend, false, color_on_coverage, &candidate,
            shift_a, shift_b))
        return false;

    if (!write_rdp_pixel_result_rgba16(
            view, x, y, pixel, candidate, memory))
        return false;

    *output = candidate;
    return true;
}

bool write_rdp_pixel_result_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel, const RdpBlenderCycleResult& blender,
    RdpDepthMemory* memory) {
    if (!pixel.covered || pixel.framebuffer_coverage > 7u ||
        blender.color.r < 0 || blender.color.r > 255 ||
        blender.color.g < 0 || blender.color.g > 255 ||
        blender.color.b < 0 || blender.color.b > 255)
        return false;

    const Rgba8 color{
        static_cast<uint8_t>(blender.color.r),
        static_cast<uint8_t>(blender.color.g),
        static_cast<uint8_t>(blender.color.b),
        0u
    };
    return write_framebuffer_pixel_and_coverage_rgba16(
        view, x, y, color, memory, pixel.framebuffer_coverage);
}

bool blend_and_write_rdp_pixel_rgba16(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpPixelResult& pixel,
    const RdpBlenderModeState& mode,
    const RdpBlenderInputs& other_inputs,
    const RdpBlenderShiftResult& shifts,
    RdpDepthMemory* memory, RdpBlenderPipelineResult* output) {
    if (!output || !memory) return false;

    RdpBlenderPipelineResult candidate{};
    if (!evaluate_rdp_blender_mode_pixel(
            mode, pixel, other_inputs, shifts,
            &candidate) ||
        candidate.cycle_count == 0u || candidate.cycle_count > 2u)
        return false;

    const RdpBlenderCycleResult& final_cycle =
        candidate.cycle[candidate.cycle_count - 1u];
    if (!write_rdp_pixel_result_rgba16(
            view, x, y, pixel, final_cycle, memory))
        return false;

    *output = candidate;
    return true;
}

bool blend_and_write_rdp_pixel_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output) {
    if (!pixels || pixel_count == 0u || !memory || !history || !output ||
        !valid_view(view) || view.size != 2u ||
        !memory->is_bound_to_rdram(view.rdram, view.rdram_size) ||
        x_start > view.width ||
        pixel_count > static_cast<uint32_t>(view.width) - x_start)
        return false;

    RdpBlenderPipelineResult* evaluated =
        new (std::nothrow) RdpBlenderPipelineResult[pixel_count]();
    if (!evaluated) return false;

    RdpBlenderShiftHistory next_history = *history;
    bool success = evaluate_rdp_blender_mode_row_for_pixels(
        pixels, pixel_count, mode, memory, z_compare_enable,
        &next_history, evaluated);

    // Preflight all color/coverage values and sideband addresses before the
    // first write. This prevents normal validation failures from producing a
    // partially written row.
    for (uint16_t i = 0; i < pixel_count && success; ++i) {
        const uint8_t cycle_count = evaluated[i].cycle_count;
        if (!pixels[i].pixel.covered) {
            if (cycle_count != 0u) success = false;
            continue;
        }
        if (cycle_count == 0u || cycle_count > 2u ||
            pixels[i].pixel.framebuffer_coverage > 7u) {
            success = false;
            break;
        }

        const RdpBlenderCycleResult& final_cycle =
            evaluated[i].cycle[cycle_count - 1u];
        if (final_cycle.color.r < 0 || final_cycle.color.r > 255 ||
            final_cycle.color.g < 0 || final_cycle.color.g > 255 ||
            final_cycle.color.b < 0 || final_cycle.color.b > 255) {
            success = false;
            break;
        }

        uint32_t address0 = 0u;
        uint32_t address1 = 0u;
        uint8_t previous_hidden = 0u;
        const uint32_t x = x_start + i;
        if (!pixel_byte_address(view, x, y, 0u, &address0) ||
            !pixel_byte_address(view, x, y, 1u, &address1) ||
            (address0 & 1u) != 0u ||
            !memory->read_hidden_bits(address0, &previous_hidden)) {
            success = false;
            break;
        }
    }

    if (success) {
        for (uint16_t i = 0; i < pixel_count; ++i) {
            if (!pixels[i].pixel.covered) continue;
            const RdpBlenderCycleResult& final_cycle =
                evaluated[i].cycle[evaluated[i].cycle_count - 1u];
            if (!write_rdp_pixel_result_rgba16(
                    view, x_start + i, y, pixels[i].pixel,
                    final_cycle, memory)) {
                success = false;
                break;
            }
        }
    }

    if (success) {
        for (uint16_t i = 0; i < pixel_count; ++i)
            output[i] = evaluated[i];
        *history = next_history;
    }
    delete[] evaluated;
    return success;
}

bool read_framebuffer_blender_memory_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpDepthMemory* memory, bool image_read_enable,
    RdpBlenderModePixelInput* pixels, uint16_t pixel_count) {
    if (!pixels || pixel_count == 0u || !memory ||
        !valid_view(view) || view.size != 2u ||
        !memory->is_bound_to_rdram(view.rdram, view.rdram_size) ||
        x_start > view.width ||
        pixel_count > static_cast<uint32_t>(view.width) - x_start)
        return false;

    RdpBlenderModePixelInput* candidate =
        new (std::nothrow) RdpBlenderModePixelInput[pixel_count]();
    if (!candidate) return false;
    for (uint16_t i = 0; i < pixel_count; ++i)
        candidate[i] = pixels[i];

    bool success = true;
    for (uint16_t i = 0; i < pixel_count && success; ++i) {
        // Uncovered triangle samples do not access the color image or coverage.
        if (!candidate[i].pixel.covered) continue;
        Rgba8 color{};
        uint8_t coverage = 0u;
        const uint32_t x = x_start + i;
        if (!read_framebuffer_pixel(view, x, y, &color) ||
            !read_framebuffer_coverage_rgba16(
                view, x, y, memory, image_read_enable, &coverage)) {
            success = false;
            break;
        }

        candidate[i].blender_inputs.memory = CombineRgba(
            static_cast<int32_t>(color.r),
            static_cast<int32_t>(color.g),
            static_cast<int32_t>(color.b),
            static_cast<int32_t>(color.a));
        if (!set_rdp_blender_memory_coverage(
                coverage, image_read_enable,
                &candidate[i].blender_inputs)) {
            success = false;
            break;
        }
    }

    if (success) {
        for (uint16_t i = 0; i < pixel_count; ++i)
            pixels[i] = candidate[i];
    }
    delete[] candidate;
    return success;
}

bool process_rdp_blender_framebuffer_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, bool image_read_enable,
    RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output) {
    if (!pixels || pixel_count == 0u || !memory || !history || !output)
        return false;

    RdpBlenderModePixelInput* candidate =
        new (std::nothrow) RdpBlenderModePixelInput[pixel_count]();
    if (!candidate) return false;
    for (uint16_t i = 0; i < pixel_count; ++i)
        candidate[i] = pixels[i];

    bool success = read_framebuffer_blender_memory_row_rgba16(
        view, y, x_start, memory, image_read_enable, candidate, pixel_count);
    if (success) {
        success = blend_and_write_rdp_pixel_row_rgba16(
            view, y, x_start, candidate, pixel_count, mode, memory,
            z_compare_enable, history, output);
    }
    if (success) {
        for (uint16_t i = 0; i < pixel_count; ++i)
            pixels[i] = candidate[i];
    }

    delete[] candidate;
    return success;
}

bool process_rdp_blender_triangle_row_rgba16(
    const FramebufferView& view, uint32_t y, uint32_t x_start,
    const RdpPixelResult* triangle_pixels,
    const RdpBlenderInputs* blender_sources, uint16_t pixel_count,
    const RdpBlenderModeState& mode, RdpDepthMemory* memory,
    bool z_compare_enable, bool image_read_enable,
    RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output) {
    if (!triangle_pixels || !blender_sources ||
        pixel_count == 0u || !output)
        return false;

    RdpBlenderModePixelInput* pixels =
        new (std::nothrow) RdpBlenderModePixelInput[pixel_count]();
    if (!pixels) return false;

    bool success = prepare_rdp_blender_mode_pixel_row(
        triangle_pixels, blender_sources, pixel_count, pixels);
    if (success) {
        success = process_rdp_blender_framebuffer_row_rgba16(
            view, y, x_start, pixels, pixel_count, mode, memory,
            z_compare_enable, image_read_enable, history, output);
    }
    delete[] pixels;
    return success;
}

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
    RdpBlenderPipelineResult* output) {
    if (!spans || framebuffer_width == 0u || !pixel_inputs ||
        !blender_sources || !memory || !history || !output ||
        !valid_view(view) || view.size != 2u ||
        state.color_image.width != framebuffer_width ||
        view.width != framebuffer_width ||
        state.color_image.address != view.address ||
        state.color_image.format != view.format ||
        state.color_image.size != view.size ||
        state.blender_mode.cycle_type > 1u ||
        state.blender_mode.cvg_dest > 3u ||
        !memory->is_bound_to_rdram(view.rdram, view.rdram_size))
        return false;

    // Validate every active mux before any framebuffer or depth work. This
    // keeps malformed state from slipping through a final-cycle bypass path.
    const uint8_t active_cycles =
        state.blender_mode.cycle_type == 1u ? 2u : 1u;
    for (uint8_t cycle = 0; cycle < active_cycles; ++cycle) {
        const BlenderCycleSelectors& selectors =
            state.blender_mode.cycle[cycle];
        if (selectors.p > 3u || selectors.a > 3u ||
            selectors.m > 3u || selectors.b > 3u)
            return false;
    }

    uint8_t* geometric_coverage =
        new (std::nothrow) uint8_t[framebuffer_width]();
    uint8_t* memory_coverage =
        new (std::nothrow) uint8_t[framebuffer_width]();
    RdpPixelResult* triangle_pixels =
        new (std::nothrow) RdpPixelResult[framebuffer_width]();
    RdpBlenderModePixelInput* blender_pixels =
        new (std::nothrow) RdpBlenderModePixelInput[framebuffer_width]();
    RdpBlenderPipelineResult* staged_output =
        new (std::nothrow) RdpBlenderPipelineResult[framebuffer_width]();
    if (!geometric_coverage || !memory_coverage || !triangle_pixels ||
        !blender_pixels || !staged_output) {
        delete[] geometric_coverage;
        delete[] memory_coverage;
        delete[] triangle_pixels;
        delete[] blender_pixels;
        delete[] staged_output;
        return false;
    }

    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        geometric_coverage[x] = triangle_pixel_coverage_value(spans, x);
        if (geometric_coverage[x] > 8u) {
            success = false;
            break;
        }
        blender_pixels[x].pixel.covered = geometric_coverage[x] != 0u;
        blender_pixels[x].blender_inputs = blender_sources[x];
    }

    // Load old color/coverage before the depth test. Depth compare and Blender
    // must see the same pre-writeback framebuffer memory for this pixel.
    if (success) {
        success = read_framebuffer_blender_memory_row_rgba16(
            view, pixel_y, 0u, memory, state.blender_mode.image_read_enable,
            blender_pixels, framebuffer_width);
    }
    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x) {
            memory_coverage[x] = geometric_coverage[x] == 0u
                ? 0u : static_cast<uint8_t>(
                    blender_pixels[x].blender_inputs.memory_alpha >> 5);
        }
        success = evaluate_triangle_pixel_row_with_depth(
            spans, framebuffer_width, edges, depth_coefficients,
            sample_y_10_2, sample_x_16_16, state,
            state.blender_mode.cycle_type == 1u,
            pixel_inputs, memory, pixel_y, memory_coverage,
            state.blender_mode.antialias_enable,
            state.blender_mode.force_blend,
            triangle_pixels, true);
    }

    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x) {
            blender_pixels[x].pixel = triangle_pixels[x];
            blender_pixels[x].z_address = triangle_pixels[x].z_address;
            blender_pixels[x].pixel_delta_z =
                triangle_pixels[x].pixel_delta_z;
        }
        success = preflight_rdp_triangle_z_row(
            state, memory, triangle_pixels, framebuffer_width);
    }

    RdpBlenderShiftHistory candidate_history = *history;
    if (success) {
        success = blend_and_write_rdp_pixel_row_rgba16(
            view, pixel_y, 0u, blender_pixels, framebuffer_width,
            state.blender_mode, memory, state.depth_mode.z_compare_enable,
            &candidate_history, staged_output);
    }
    if (success) {
        success = commit_rdp_triangle_z_row(
            state, memory, triangle_pixels, framebuffer_width);
    }
    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x)
            output[x] = staged_output[x];
        *history = candidate_history;
    }

    delete[] geometric_coverage;
    delete[] memory_coverage;
    delete[] triangle_pixels;
    delete[] blender_pixels;
    delete[] staged_output;
    return success;
}

bool read_framebuffer_pixel_and_coverage_into_blender_memory(
    const FramebufferView& view, uint32_t x, uint32_t y,
    const RdpDepthMemory* memory, bool image_read_enable,
    RdpBlenderInputs* blender_inputs) {
    if (!blender_inputs) return false;
    Rgba8 pixel{};
    uint8_t coverage = 0u;
    if (!read_framebuffer_pixel(view, x, y, &pixel) ||
        !read_framebuffer_coverage_rgba16(
            view, x, y, memory, image_read_enable, &coverage))
        return false;

    RdpBlenderInputs candidate = *blender_inputs;
    candidate.memory = CombineRgba(
        static_cast<int32_t>(pixel.r),
        static_cast<int32_t>(pixel.g),
        static_cast<int32_t>(pixel.b),
        static_cast<int32_t>(pixel.a));
    if (!set_rdp_blender_memory_coverage(
            coverage, image_read_enable, &candidate))
        return false;
    *blender_inputs = candidate;
    return true;
}

} } // namespace n64vk::rdp
