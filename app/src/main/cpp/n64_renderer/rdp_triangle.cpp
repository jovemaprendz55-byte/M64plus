#include "rdp_triangle.h"
#include "rdp_depth.h"

#include <new>

namespace n64vk { namespace rdp {
namespace {
inline int32_t sign_extend_14(uint32_t value) {
    value &= 0x3fffu;
    return (value & 0x2000u) ? static_cast<int32_t>(value | 0xffffc000u)
                             : static_cast<int32_t>(value);
}
inline int32_t signed_word(uint32_t value) {
    // Convert a two's-complement word without relying on implementation-defined
    // unsigned-to-signed conversion for values above INT32_MAX.
    return value <= static_cast<uint32_t>(INT32_MAX)
               ? static_cast<int32_t>(value)
               : -1 - static_cast<int32_t>(~value);
}

// RDP attributes are transmitted as adjacent signed 16-bit integer and
// unsigned 16-bit fractional halves. Preserve the exact two's-complement
// 16.16 bit pattern without performing floating-point conversion.
inline int32_t fixed_16_16(uint32_t integer_fraction_word) {
    return signed_word(integer_fraction_word);
}

inline void unpack_rgba_fixed(const uint32_t* integer_words,
                              const uint32_t* fraction_words,
                              int32_t output[4]) {
    output[0] = fixed_16_16((integer_words[0] & 0xffff0000u) |
                            ((fraction_words[0] >> 16) & 0xffffu));
    output[1] = fixed_16_16(((integer_words[0] & 0x0000ffffu) << 16) |
                            (fraction_words[0] & 0xffffu));
    output[2] = fixed_16_16((integer_words[1] & 0xffff0000u) |
                            ((fraction_words[1] >> 16) & 0xffffu));
    output[3] = fixed_16_16(((integer_words[1] & 0x0000ffffu) << 16) |
                            (fraction_words[1] & 0xffffu));
}

inline void unpack_stw_fixed(const uint32_t* integer_words,
                             const uint32_t* fraction_words,
                             int32_t output[4]) {
    output[0] = fixed_16_16((integer_words[0] & 0xffff0000u) |
                            ((fraction_words[0] >> 16) & 0xffffu));
    output[1] = fixed_16_16(((integer_words[0] & 0x0000ffffu) << 16) |
                            (fraction_words[0] & 0xffffu));
    output[2] = fixed_16_16((integer_words[1] & 0xffff0000u) |
                            ((fraction_words[1] >> 16) & 0xffffu));
    output[3] = 0;
}

inline int64_t divide_by_four_floor(int64_t value) {
    return value >= 0 ? value / 4 : -((-value + 3) / 4);
}

inline bool evaluate_edge(int32_t x, int32_t slope, int16_t y,
                          int16_t origin_y, int32_t* result) {
    const int64_t delta_y = static_cast<int64_t>(y) - origin_y;
    const int64_t offset = divide_by_four_floor(
        static_cast<int64_t>(slope) * delta_y);
    const int64_t value = static_cast<int64_t>(x) + offset;
    if (value < INT32_MIN || value > INT32_MAX) return false;
    *result = static_cast<int32_t>(value);
    return true;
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


bool decode_triangle_shade_coefficients(const TriangleCommandView& triangle,
                                         TriangleShadeCoefficients* coefficients) {
    if (!coefficients || !triangle.shade || !triangle.shade_words ||
        triangle.shade_word_count != 16) return false;

    TriangleShadeCoefficients decoded{};
    unpack_rgba_fixed(triangle.shade_words, triangle.shade_words + 4, decoded.rgba);
    unpack_rgba_fixed(triangle.shade_words + 2, triangle.shade_words + 6, decoded.drdx);
    unpack_rgba_fixed(triangle.shade_words + 8, triangle.shade_words + 12, decoded.drde);
    unpack_rgba_fixed(triangle.shade_words + 10, triangle.shade_words + 14, decoded.drdy);
    *coefficients = decoded;
    return true;
}

bool decode_triangle_texture_coefficients(const TriangleCommandView& triangle,
                                           TriangleTextureCoefficients* coefficients) {
    if (!coefficients || !triangle.texture || !triangle.texture_words ||
        triangle.texture_word_count != 16) return false;
    TriangleTextureCoefficients decoded{};
    unpack_stw_fixed(triangle.texture_words, triangle.texture_words + 4, decoded.stw);
    unpack_stw_fixed(triangle.texture_words + 2, triangle.texture_words + 6, decoded.dstdx);
    unpack_stw_fixed(triangle.texture_words + 8, triangle.texture_words + 12, decoded.dstde);
    unpack_stw_fixed(triangle.texture_words + 10, triangle.texture_words + 14, decoded.dstdy);
    *coefficients = decoded;
    return true;
}

bool interpolate_triangle_texture_sample_16_16(
        const TriangleTextureCoefficients& coefficients,
        int32_t x_offset_16_16, int32_t y_edge_offset_16_16,
        TriangleTextureSample* output) {
    if (!output) return false;

    const int32_t base[3] = {
        coefficients.stw[0], coefficients.stw[1], coefficients.stw[2]
    };
    const int32_t dx[3] = {
        coefficients.dstdx[0], coefficients.dstdx[1], coefficients.dstdx[2]
    };
    const int32_t de[3] = {
        coefficients.dstde[0], coefficients.dstde[1], coefficients.dstde[2]
    };
    int32_t evaluated[3]{};
    for (size_t channel = 0; channel < 3; ++channel) {
        const int64_t x_product = static_cast<int64_t>(dx[channel]) * x_offset_16_16;
        const int64_t edge_product = static_cast<int64_t>(de[channel]) * y_edge_offset_16_16;
        if ((edge_product > 0 && x_product > INT64_MAX - edge_product) ||
            (edge_product < 0 && x_product < INT64_MIN - edge_product))
            return false;

        // Accumulate before scaling so negative values have one deterministic
        // truncation point, matching the shade interpolation stage.
        const int64_t delta = (x_product + edge_product) / 65536;
        const int64_t value = static_cast<int64_t>(base[channel]) + delta;
        if (value < INT32_MIN || value > INT32_MAX) return false;
        evaluated[channel] = static_cast<int32_t>(value);
    }

    TriangleTextureSample result{};
    result.s = evaluated[0];
    result.t = evaluated[1];
    result.w = evaluated[2];
    *output = result;
    return true;
}

bool perspective_divide_triangle_texture_sample_16_16(
        const TriangleTextureSample& sample, int32_t* s_out, int32_t* t_out) {
    if (!s_out || !t_out || sample.w == 0) return false;

    // (S / W) and (T / W) remain 16.16: scale the numerator by 2^16.
    const int64_t scaled_s = static_cast<int64_t>(sample.s) * 65536;
    const int64_t scaled_t = static_cast<int64_t>(sample.t) * 65536;
    const int64_t result_s = scaled_s / sample.w;
    const int64_t result_t = scaled_t / sample.w;
    if (result_s < INT32_MIN || result_s > INT32_MAX ||
        result_t < INT32_MIN || result_t > INT32_MAX)
        return false;

    *s_out = static_cast<int32_t>(result_s);
    *t_out = static_cast<int32_t>(result_t);
    return true;
}

bool evaluate_triangle_texture_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleTextureCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        TriangleTextureSample* output) {
    if (!output || edges.yh > edges.ym || edges.ym > edges.yl ||
        sample_y_10_2 < edges.yh || sample_y_10_2 >= edges.yl)
        return false;

    int32_t major_x_16_16 = 0;
    if (!evaluate_edge(edges.xh, edges.dxhdy, sample_y_10_2,
                       edges.yh, &major_x_16_16))
        return false;

    const int64_t x_offset =
        static_cast<int64_t>(sample_x_16_16) - major_x_16_16;
    const int64_t y_delta = static_cast<int64_t>(sample_y_10_2) - edges.yh;
    // Y coordinates arrive in quarter-pixel units; convert them to signed
    // 16.16 pixel distance before applying the texture edge derivatives.
    const int64_t y_offset_16_16 = y_delta * 16384;
    if (x_offset < INT32_MIN || x_offset > INT32_MAX ||
        y_offset_16_16 < INT32_MIN || y_offset_16_16 > INT32_MAX)
        return false;

    return interpolate_triangle_texture_sample_16_16(
        coefficients, static_cast<int32_t>(x_offset),
        static_cast<int32_t>(y_offset_16_16), output);
}

bool prepare_triangle_texture_samples_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleTextureCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        TriangleTextureSample* samples) {
    if (!spans || framebuffer_width == 0 || !sample_x_16_16 || !samples)
        return false;

    TriangleTextureSample* evaluated =
        new (std::nothrow) TriangleTextureSample[framebuffer_width]();
    if (!evaluated) return false;

    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        if (triangle_pixel_coverage_value(spans, x) == 0) continue;
        if (!evaluate_triangle_texture_at_sample_16_16(
                edges, coefficients, sample_x_16_16[x], sample_y_10_2,
                &evaluated[x])) {
            success = false;
            break;
        }
    }

    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x)
            samples[x] = evaluated[x];
    }
    delete[] evaluated;
    return success;
}


namespace {
bool floor_divide_power_of_two(int64_t value, unsigned shift, int64_t* output) {
    if (!output || shift > 30) return false;
    const int64_t divisor = static_cast<int64_t>(1) << shift;
    const int64_t quotient = value / divisor;
    const int64_t remainder = value % divisor;
    *output = quotient - ((remainder != 0 && value < 0) ? 1 : 0);
    return true;
}

bool shift_texture_coordinate_16_16(int32_t value, uint8_t shift,
                                    int32_t* output) {
    if (!output || shift > 15) return false;
    int64_t shifted = 0;
    if (shift <= 10) {
        if (!floor_divide_power_of_two(value, shift, &shifted)) return false;
    } else {
        const unsigned left = 16u - shift;
        shifted = static_cast<int64_t>(value) * (static_cast<int64_t>(1) << left);
    }
    if (shifted < INT32_MIN || shifted > INT32_MAX) return false;
    *output = static_cast<int32_t>(shifted);
    return true;
}

int64_t positive_modulo(int64_t value, int64_t modulus) {
    const int64_t remainder = value % modulus;
    return remainder < 0 ? remainder + modulus : remainder;
}

bool process_one_tile_coordinate_16_16(
        int32_t input, const TileState& tile, const TileBounds& bounds,
        bool is_s, int32_t* output) {
    if (!output) return false;
    const uint8_t shift = is_s ? tile.shift_s : tile.shift_t;
    const uint8_t mask = is_s ? tile.mask_s : tile.mask_t;
    const bool clamp = is_s ? tile.clamp_s : tile.clamp_t;
    const bool mirror = is_s ? tile.mirror_s : tile.mirror_t;
    const uint16_t lower = is_s ? bounds.sl : bounds.tl;
    const uint16_t upper = is_s ? bounds.sh : bounds.th;
    if (upper < lower) return false;

    int32_t shifted = 0;
    if (!shift_texture_coordinate_16_16(input, shift, &shifted)) return false;

    // SetTileSize coordinates are 10.2; convert the tile origin and extent
    // into 16.16 texel coordinates without floating-point rounding.
    const int64_t origin = static_cast<int64_t>(lower) * 16384;
    int64_t local = static_cast<int64_t>(shifted) - origin;
    const int64_t maximum = static_cast<int64_t>(upper - lower) * 16384;

    if (clamp) {
        if (local < 0) local = 0;
        if (local > maximum) local = maximum;
    } else if (mask != 0) {
        const int64_t period = (static_cast<int64_t>(1) << mask) * 65536;
        if (mirror) {
            const int64_t mirrored = positive_modulo(local, period * 2);
            local = mirrored < period ? mirrored : (period - 65536) - (mirrored - period);
        } else {
            local = positive_modulo(local, period);
        }
    }

    if (local < INT32_MIN || local > INT32_MAX) return false;
    *output = static_cast<int32_t>(local);
    return true;
}
} // namespace

bool process_triangle_texture_coordinates_for_tile_16_16(
        int32_t s_16_16, int32_t t_16_16, uint8_t tile_index,
        const RdpState& state, int32_t* s_out, int32_t* t_out) {
    if (!s_out || !t_out || tile_index >= 8) return false;
    int32_t s = 0, t = 0;
    if (!process_one_tile_coordinate_16_16(
            s_16_16, state.tiles[tile_index], state.tile_bounds[tile_index],
            true, &s) ||
        !process_one_tile_coordinate_16_16(
            t_16_16, state.tiles[tile_index], state.tile_bounds[tile_index],
            false, &t))
        return false;
    *s_out = s;
    *t_out = t;
    return true;
}

bool decode_triangle_depth_coefficients(const TriangleCommandView& triangle,
                                         TriangleDepthCoefficients* coefficients) {
    if (!coefficients || !triangle.depth || !triangle.depth_words ||
        triangle.depth_word_count != 4) return false;
    TriangleDepthCoefficients decoded{};
    decoded.z = signed_word(triangle.depth_words[0]);
    decoded.dzdx = signed_word(triangle.depth_words[1]);
    decoded.dzde = signed_word(triangle.depth_words[2]);
    decoded.dzdy = signed_word(triangle.depth_words[3]);
    *coefficients = decoded;
    return true;
}

bool evaluate_triangle_depth_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleDepthCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        int32_t* z_out) {
    if (!z_out || edges.yh > edges.ym || edges.ym > edges.yl ||
        sample_y_10_2 < edges.yh || sample_y_10_2 >= edges.yl)
        return false;

    int32_t major_x_16_16 = 0;
    if (!evaluate_edge(edges.xh, edges.dxhdy, sample_y_10_2,
                       edges.yh, &major_x_16_16))
        return false;

    const int64_t x_offset =
        static_cast<int64_t>(sample_x_16_16) - major_x_16_16;
    const int64_t y_offset =
        (static_cast<int64_t>(sample_y_10_2) - edges.yh) * 16384;
    if (x_offset < INT32_MIN || x_offset > INT32_MAX ||
        y_offset < INT32_MIN || y_offset > INT32_MAX)
        return false;

    // Derivatives are 16.16 per pixel. Divide each 64-bit product by
    // 65536 using C++ signed division (truncate toward zero), then range-check.
    const int64_t dx = (static_cast<int64_t>(coefficients.dzdx) * x_offset) / 65536;
    const int64_t de = (static_cast<int64_t>(coefficients.dzde) * y_offset) / 65536;
    const int64_t value = static_cast<int64_t>(coefficients.z) + dx + de;
    if (value < INT32_MIN || value > INT32_MAX) return false;
    *z_out = static_cast<int32_t>(value);
    return true;
}


bool prepare_triangle_depth_samples_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        int32_t* depth_samples_16_16) {
    if (!spans || framebuffer_width == 0 || !sample_x_16_16 ||
        !depth_samples_16_16)
        return false;

    int32_t* evaluated = new (std::nothrow) int32_t[framebuffer_width]();
    if (!evaluated) return false;

    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        if (triangle_pixel_coverage_value(spans, x) == 0) continue;
        if (!evaluate_triangle_depth_at_sample_16_16(
                edges, coefficients, sample_x_16_16[x], sample_y_10_2,
                &evaluated[x])) {
            success = false;
            break;
        }
    }

    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x)
            depth_samples_16_16[x] = evaluated[x];
    }
    delete[] evaluated;
    return success;
}



bool evaluate_triangle_depth_test_row(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        const RdpState& state, RdpDepthMemory* depth_memory, uint16_t pixel_y,
        const uint8_t* memory_coverage, bool antialias_enable, bool force_blend,
        RdpZCompareResult* results, const RdpPixelResult* coverage_source,
        bool defer_z_writeback) {
    if (!spans || framebuffer_width == 0 || !depth_memory ||
        !memory_coverage || !results || state.color_image.width == 0u ||
        framebuffer_width > state.color_image.width || state.depth_mode.z_mode > 3u ||
        (!state.depth_mode.z_source_primitive && !sample_x_16_16))
        return false;

    RdpZCompareResult* evaluated =
        new (std::nothrow) RdpZCompareResult[framebuffer_width]();
    uint32_t* pixel_z = new (std::nothrow) uint32_t[framebuffer_width]();
    uint16_t* pixel_delta_z = new (std::nothrow) uint16_t[framebuffer_width]();
    uint32_t* addresses = new (std::nothrow) uint32_t[framebuffer_width]();
    if (!evaluated || !pixel_z || !pixel_delta_z || !addresses) {
        delete[] evaluated; delete[] pixel_z; delete[] pixel_delta_z; delete[] addresses;
        return false;
    }

    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width && success; ++x) {
        const uint8_t coverage = coverage_source
            ? coverage_source[x].coverage
            : triangle_pixel_coverage_value(spans, x);
        if (coverage > 8u) { success = false; break; }
        if (coverage == 0u) continue;
        if (memory_coverage[x] > 7u) { success = false; break; }

        const uint64_t pixel_index = static_cast<uint64_t>(pixel_y) *
                                     state.color_image.width + x;
        const uint64_t address = static_cast<uint64_t>(state.depth_address) +
                                 pixel_index * 2u;
        if (address > UINT32_MAX || (address & 1u) != 0u) {
            success = false; break;
        }
        addresses[x] = static_cast<uint32_t>(address);

        uint32_t interpolated_z = 0;
        bool interpolated_z_valid = false;
        if (!state.depth_mode.z_source_primitive) {
            int32_t raw_z_16_16 = 0;
            uint8_t offset_x = 0, offset_y = 0;
            if (!evaluate_triangle_depth_at_sample_16_16(
                    edges, coefficients, sample_x_16_16[x], sample_y_10_2,
                    &raw_z_16_16) ||
                !triangle_pixel_coverage_derivatives(
                    spans, x, &offset_x, &offset_y) ||
                !rdp_correct_interpolated_z_coverage_16_16(
                    raw_z_16_16, coverage, offset_x, offset_y,
                    coefficients.dzdx, coefficients.dzdy, &interpolated_z)) {
                success = false; break;
            }
            interpolated_z_valid = true;
        }

        if (!rdp_select_pixel_z_source(state.depth_mode.z_source_primitive,
                                       state.primitive_z_15, interpolated_z,
                                       interpolated_z_valid, &pixel_z[x]) ||
            !rdp_select_pixel_delta_z_source(state.depth_mode.z_source_primitive,
                                             state.primitive_delta_z,
                                             coefficients.dzdx, coefficients.dzdy,
                                             &pixel_delta_z[x])) {
            success = false; break;
        }

        uint32_t memory_z = 0;
        uint16_t memory_delta_z = 0;
        if (!depth_memory->read_z(addresses[x], &memory_z, &memory_delta_z)) {
            success = false; break;
        }

        RdpZCompareInput input{};
        input.pixel_z = pixel_z[x];
        input.pixel_delta_z = pixel_delta_z[x];
        input.memory_z = memory_z;
        input.memory_delta_z = memory_delta_z;
        input.mode = static_cast<RdpZMode>(state.depth_mode.z_mode);
        input.pixel_coverage = coverage;
        input.memory_coverage = memory_coverage[x];
        input.compare_enable = state.depth_mode.z_compare_enable;
        input.antialias_enable = antialias_enable;
        input.force_blend = force_blend;
        if (!rdp_evaluate_z_compare(input, &evaluated[x])) {
            success = false; break;
        }
        evaluated[x].z_address = addresses[x];
        evaluated[x].pixel_delta_z = pixel_delta_z[x];
        evaluated[x].pixel_z = pixel_z[x];
        evaluated[x].raw_memory_delta_z = rdp_dz_encode_4(memory_delta_z);

        if (evaluated[x].passed && state.depth_mode.z_update_enable) {
            uint16_t visible = 0;
            uint8_t hidden = 0;
            if (!rdp_z_pack_word(pixel_z[x], pixel_delta_z[x], &visible, &hidden)) {
                success = false; break;
            }
        }
    }

    // All covered addresses, source values, comparisons and write encodings
    // have passed preflight. Commit depth updates only after the full row succeeds.
    if (success && state.depth_mode.z_update_enable &&
        !defer_z_writeback) {
        for (uint16_t x = 0; x < framebuffer_width; ++x) {
            const uint8_t coverage = coverage_source
                ? coverage_source[x].coverage
                : triangle_pixel_coverage_value(spans, x);
            if (coverage != 0u && evaluated[x].passed &&
                !depth_memory->write_z(addresses[x], pixel_z[x], pixel_delta_z[x])) {
                success = false; break;
            }
        }
    }
    if (success)
        for (uint16_t x = 0; x < framebuffer_width; ++x) results[x] = evaluated[x];

    delete[] evaluated; delete[] pixel_z; delete[] pixel_delta_z; delete[] addresses;
    return success;
}



bool evaluate_triangle_pixel_row_with_depth(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        const RdpState& state, bool two_cycle, const CombineInputs* pixel_inputs,
        RdpDepthMemory* depth_memory, uint16_t pixel_y,
        const uint8_t* memory_coverage, bool antialias_enable, bool force_blend,
        RdpPixelResult* pixels, bool defer_z_writeback) {
    if (!spans || framebuffer_width == 0u || !pixel_inputs ||
        !depth_memory || !memory_coverage || !pixels ||
        state.blender_mode.cvg_dest > 3u)
        return false;

    RdpPixelResult* color_row =
        new (std::nothrow) RdpPixelResult[framebuffer_width]();
    RdpZCompareResult* depth_row =
        new (std::nothrow) RdpZCompareResult[framebuffer_width]();
    if (!color_row || !depth_row) {
        delete[] color_row;
        delete[] depth_row;
        return false;
    }

    // Run the combiner first so invalid color selectors cannot occur after
    // the Z image has already been updated.
    bool success = evaluate_triangle_pixel_row_with_inputs(
        spans, framebuffer_width, state, two_cycle, pixel_inputs, color_row);
    if (success) {
        success = evaluate_triangle_depth_test_row(
            spans, framebuffer_width, edges, coefficients, sample_y_10_2,
            sample_x_16_16, state, depth_memory, pixel_y, memory_coverage,
            antialias_enable, force_blend, depth_row, color_row,
            defer_z_writeback);
    }

    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x) {
            if (!color_row[x].covered) continue;
            if (!depth_row[x].passed) {
                color_row[x].covered = false;
                color_row[x].coverage = 0u;
                color_row[x].blender_alpha = 0u;
                color_row[x].framebuffer_coverage = 0u;
                color_row[x].blend_enable = false;
                color_row[x].coverage_wrap = false;
            } else {
                // Alpha-to-coverage already ran in the combiner. The Z test
                // may subsequently adjust coverage (interpenetrating mode).
                color_row[x].coverage = depth_row[x].pixel_coverage;
                color_row[x].z_address = depth_row[x].z_address;
                color_row[x].pixel_delta_z = depth_row[x].pixel_delta_z;
                color_row[x].pixel_z = depth_row[x].pixel_z;
                color_row[x].raw_memory_delta_z =
                    depth_row[x].raw_memory_delta_z;
                color_row[x].raw_memory_delta_z_valid = true;
                color_row[x].blend_enable = depth_row[x].blend_enable;
                color_row[x].coverage_wrap = depth_row[x].prewrap;
                if (!resolve_rdp_coverage_destination(
                        state.blender_mode.cvg_dest, memory_coverage[x],
                        depth_row[x].pixel_coverage, depth_row[x].blend_enable,
                        &color_row[x].framebuffer_coverage)) {
                    success = false;
                    break;
                }
            }
        }
        if (success) {
            for (uint16_t x = 0; x < framebuffer_width; ++x)
                pixels[x] = color_row[x];
        }
    }

    delete[] color_row;
    delete[] depth_row;
    return success;
}

bool preflight_rdp_triangle_z_row(const RdpState& state,
                                 RdpDepthMemory* depth_memory,
                                 const RdpPixelResult* pixels,
                                 uint16_t pixel_count) {
    if (!pixels || pixel_count == 0u || !depth_memory)
        return false;
    if (!state.depth_mode.z_update_enable) return true;

    // Check every pending address and visible/hidden encoding before any
    // color or depth writeback is attempted.
    for (uint16_t x = 0; x < pixel_count; ++x) {
        if (!pixels[x].covered) continue;
        uint32_t old_z = 0u;
        uint16_t old_delta_z = 0u;
        uint16_t visible = 0u;
        uint8_t hidden = 0u;
        if ((pixels[x].z_address & 1u) != 0u ||
            !depth_memory->read_z(
                pixels[x].z_address, &old_z, &old_delta_z) ||
            !rdp_z_pack_word(
                pixels[x].pixel_z, pixels[x].pixel_delta_z,
                &visible, &hidden))
            return false;
    }
    return true;
}

bool commit_rdp_triangle_z_row(const RdpState& state,
                               RdpDepthMemory* depth_memory,
                               const RdpPixelResult* pixels,
                               uint16_t pixel_count) {
    if (!preflight_rdp_triangle_z_row(
            state, depth_memory, pixels, pixel_count))
        return false;
    if (!state.depth_mode.z_update_enable) return true;

    for (uint16_t x = 0; x < pixel_count; ++x) {
        if (!pixels[x].covered) continue;
        if (!depth_memory->write_z(
                pixels[x].z_address, pixels[x].pixel_z,
                pixels[x].pixel_delta_z))
            return false;
    }
    return true;
}

bool prepare_triangle_corrected_z_row(
        const TriangleSubscanlineSpan spans[4], uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges, const TriangleDepthCoefficients& coefficients,
        int16_t sample_y_10_2, const int32_t* sample_x_16_16,
        uint32_t* z_samples_0_15_3) {
    if (!spans || framebuffer_width == 0 || !sample_x_16_16 ||
        !z_samples_0_15_3)
        return false;
    uint32_t* evaluated = new (std::nothrow) uint32_t[framebuffer_width]();
    if (!evaluated) return false;
    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        const uint8_t coverage = triangle_pixel_coverage_value(spans, x);
        if (coverage == 0) continue;
        int32_t raw_z_16_16 = 0;
        uint8_t offset_x = 0, offset_y = 0;
        if (!evaluate_triangle_depth_at_sample_16_16(
                edges, coefficients, sample_x_16_16[x], sample_y_10_2, &raw_z_16_16) ||
            !triangle_pixel_coverage_derivatives(spans, x, &offset_x, &offset_y) ||
            !rdp_correct_interpolated_z_coverage_16_16(
                raw_z_16_16, coverage, offset_x, offset_y,
                coefficients.dzdx, coefficients.dzdy, &evaluated[x])) {
            success = false; break;
        }
    }
    if (success) for (uint16_t x = 0; x < framebuffer_width; ++x)
        z_samples_0_15_3[x] = evaluated[x];
    delete[] evaluated;
    return success;
}


bool interpolate_triangle_attribute_16_16(int32_t base, int32_t d_dx,
                                           int32_t d_de, int32_t x_offset_pixels,
                                           int32_t edge_steps, int32_t* output) {
    if (!output) return false;

    // Each product fits in int64_t: signed 32-bit by signed 32-bit.
    const int64_t x_delta = static_cast<int64_t>(d_dx) * x_offset_pixels;
    const int64_t edge_delta = static_cast<int64_t>(d_de) * edge_steps;
    int64_t value = base;

    // Check additions explicitly; avoid signed overflow before range checking.
    if ((x_delta > 0 && value > INT64_MAX - x_delta) ||
        (x_delta < 0 && value < INT64_MIN - x_delta))
        return false;
    value += x_delta;
    if ((edge_delta > 0 && value > INT64_MAX - edge_delta) ||
        (edge_delta < 0 && value < INT64_MIN - edge_delta))
        return false;
    value += edge_delta;

    if (value < INT32_MIN || value > INT32_MAX) return false;
    *output = static_cast<int32_t>(value);
    return true;
}

bool convert_triangle_shade_to_rgba8(const int32_t rgba_16_16[4],
                                     uint8_t rgba8[4]) {
    if (!rgba_16_16 || !rgba8) return false;
    uint8_t converted[4]{};
    for (size_t channel = 0; channel < 4; ++channel) {
        const int64_t integer = static_cast<int64_t>(rgba_16_16[channel]) / 65536;
        converted[channel] = integer <= 0 ? 0u :
            (integer >= 255 ? 255u : static_cast<uint8_t>(integer));
    }
    for (size_t channel = 0; channel < 4; ++channel)
        rgba8[channel] = converted[channel];
    return true;
}

bool interpolate_triangle_shade_16_16(const TriangleShadeCoefficients& coefficients,
                                      int32_t x_offset_pixels, int32_t edge_steps,
                                      int32_t rgba[4]) {
    if (!rgba) return false;
    int32_t evaluated[4]{};
    for (size_t channel = 0; channel < 4; ++channel) {
        if (!interpolate_triangle_attribute_16_16(
                coefficients.rgba[channel], coefficients.drdx[channel],
                coefficients.drde[channel], x_offset_pixels, edge_steps,
                &evaluated[channel]))
            return false;
    }
    for (size_t channel = 0; channel < 4; ++channel)
        rgba[channel] = evaluated[channel];
    return true;
}

bool interpolate_triangle_shade_sample_16_16(
        const TriangleShadeCoefficients& coefficients,
        int32_t x_offset_16_16, int32_t y_edge_offset_16_16,
        int32_t rgba[4]) {
    if (!rgba) return false;
    int32_t evaluated[4]{};
    for (size_t channel = 0; channel < 4; ++channel) {
        const int64_t x_product =
            static_cast<int64_t>(coefficients.drdx[channel]) * x_offset_16_16;
        const int64_t edge_product =
            static_cast<int64_t>(coefficients.drde[channel]) * y_edge_offset_16_16;
        if ((edge_product > 0 && x_product > INT64_MAX - edge_product) ||
            (edge_product < 0 && x_product < INT64_MIN - edge_product))
            return false;

        // Accumulate horizontal and major-edge terms before scaling. This
        // keeps one deterministic truncation point for the signed 16.16 sum.
        const int64_t delta = (x_product + edge_product) / 65536;
        int64_t value = coefficients.rgba[channel];
        if ((delta > 0 && value > INT64_MAX - delta) ||
            (delta < 0 && value < INT64_MIN - delta))
            return false;
        value += delta;
        if (value < INT32_MIN || value > INT32_MAX) return false;
        evaluated[channel] = static_cast<int32_t>(value);
    }
    for (size_t channel = 0; channel < 4; ++channel)
        rgba[channel] = evaluated[channel];
    return true;
}

bool interpolate_triangle_shade_xy_16_16(const TriangleShadeCoefficients& coefficients,
                                         int32_t x_offset_pixels, int32_t y_offset_pixels,
                                         int32_t rgba[4]) {
    if (!rgba) return false;
    int32_t evaluated[4]{};
    for (size_t channel = 0; channel < 4; ++channel) {
        if (!interpolate_triangle_attribute_16_16(
                coefficients.rgba[channel], coefficients.drdx[channel],
                coefficients.drdy[channel], x_offset_pixels, y_offset_pixels,
                &evaluated[channel]))
            return false;
    }
    for (size_t channel = 0; channel < 4; ++channel)
        rgba[channel] = evaluated[channel];
    return true;
}

bool interpolate_triangle_shade_subpixel_16_16(
        const TriangleShadeCoefficients& coefficients,
        int32_t x_offset_16_16, int32_t y_offset_16_16,
        int32_t rgba[4]) {
    if (!rgba) return false;
    int32_t evaluated[4]{};
    for (size_t channel = 0; channel < 4; ++channel) {
        const int64_t x_product =
            static_cast<int64_t>(coefficients.drdx[channel]) * x_offset_16_16;
        const int64_t y_product =
            static_cast<int64_t>(coefficients.drdy[channel]) * y_offset_16_16;
        const int64_t x_delta = x_product / 65536;
        const int64_t y_delta = y_product / 65536;
        int64_t value = coefficients.rgba[channel];
        if ((x_delta > 0 && value > INT64_MAX - x_delta) ||
            (x_delta < 0 && value < INT64_MIN - x_delta))
            return false;
        value += x_delta;
        if ((y_delta > 0 && value > INT64_MAX - y_delta) ||
            (y_delta < 0 && value < INT64_MIN - y_delta))
            return false;
        value += y_delta;
        if (value < INT32_MIN || value > INT32_MAX) return false;
        evaluated[channel] = static_cast<int32_t>(value);
    }
    for (size_t channel = 0; channel < 4; ++channel)
        rgba[channel] = evaluated[channel];
    return true;
}

bool evaluate_triangle_shade_at_sample_16_16(
        const TriangleEdgeSetup& edges,
        const TriangleShadeCoefficients& coefficients,
        int32_t sample_x_16_16, int16_t sample_y_10_2,
        int32_t rgba[4]) {
    if (!rgba || edges.yh > edges.ym || edges.ym > edges.yl ||
        sample_y_10_2 < edges.yh || sample_y_10_2 >= edges.yl)
        return false;

    int32_t major_x_16_16 = 0;
    if (!evaluate_edge(edges.xh, edges.dxhdy, sample_y_10_2,
                       edges.yh, &major_x_16_16))
        return false;

    const int64_t x_offset =
        static_cast<int64_t>(sample_x_16_16) - major_x_16_16;
    const int64_t y_delta = static_cast<int64_t>(sample_y_10_2) - edges.yh;
    // Y command coordinates are 10.2, while shade derivatives use pixels.
    // Convert quarter-pixel coordinate distance to signed 16.16 pixels.
    const int64_t y_offset_16_16 = y_delta * 16384;
    if (x_offset < INT32_MIN || x_offset > INT32_MAX ||
        y_offset_16_16 < INT32_MIN || y_offset_16_16 > INT32_MAX)
        return false;

    return interpolate_triangle_shade_sample_16_16(
        coefficients, static_cast<int32_t>(x_offset),
        static_cast<int32_t>(y_offset_16_16), rgba);
}


bool prepare_triangle_shade_inputs_for_row(
        const TriangleSubscanlineSpan spans[4],
        uint16_t framebuffer_width,
        const TriangleEdgeSetup& edges,
        const TriangleShadeCoefficients& coefficients,
        int16_t sample_y_10_2,
        const int32_t* sample_x_16_16,
        const CombineInputs& base_inputs,
        CombineInputs* pixel_inputs) {
    if (!spans || framebuffer_width == 0 || !sample_x_16_16 || !pixel_inputs)
        return false;

    // Validate the row's coverage and sample positions before touching outputs.
    CombineInputs* evaluated = new (std::nothrow) CombineInputs[framebuffer_width];
    if (!evaluated) return false;
    bool success = true;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        evaluated[x] = base_inputs;
        if (triangle_pixel_coverage_value(spans, x) == 0) continue;

        int32_t shade_16_16[4]{};
        uint8_t shade_rgba8[4]{};
        if (!evaluate_triangle_shade_at_sample_16_16(
                edges, coefficients, sample_x_16_16[x], sample_y_10_2,
                shade_16_16) ||
            !convert_triangle_shade_to_rgba8(shade_16_16, shade_rgba8)) {
            success = false;
            break;
        }
        evaluated[x].shade = CombineRgba(
            shade_rgba8[0], shade_rgba8[1], shade_rgba8[2], shade_rgba8[3]);
    }
    if (success) {
        for (uint16_t x = 0; x < framebuffer_width; ++x)
            pixel_inputs[x] = evaluated[x];
    }
    delete[] evaluated;
    return success;
}

bool clip_triangle_span_to_scissor(const TriangleSpan& input, int16_t sample_y,
                                   const ScissorState& scissor, TriangleSpan* output) {
    if (!output || scissor.xh >= scissor.xl || scissor.yh >= scissor.yl ||
        input.left_x >= input.right_x ||
        sample_y < static_cast<int32_t>(scissor.yh) ||
        sample_y >= static_cast<int32_t>(scissor.yl))
        return false;

    const int64_t clip_left = static_cast<int64_t>(scissor.xh) << 14;
    const int64_t clip_right = static_cast<int64_t>(scissor.xl) << 14;
    const int64_t left = input.left_x > clip_left ? input.left_x : clip_left;
    const int64_t right = input.right_x < clip_right ? input.right_x : clip_right;
    if (left >= right || left < INT32_MIN || right > INT32_MAX)
        return false;

    TriangleSpan clipped{};
    clipped.left_x = static_cast<int32_t>(left);
    clipped.right_x = static_cast<int32_t>(right);
    clipped.lower_half = input.lower_half;
    *output = clipped;
    return true;
}


bool quantize_triangle_span_to_pixels(const TriangleSpan& input,
                                      TrianglePixelSpan* output) {
    if (!output || input.left_x >= input.right_x)
        return false;

    // Mathematical floor/ceil for signed 16.16 coordinates. This is a
    // conservative interval conversion, not an RDP coverage decision.
    const int64_t left = input.left_x;
    const int64_t right = input.right_x;
    const int64_t first = left >= 0 ? left / 65536
                                    : -((-left + 65535) / 65536);
    const int64_t end = right >= 0 ? (right + 65535) / 65536
                                  : -((-right) / 65536);
    if (first < INT32_MIN || first > INT32_MAX ||
        end < INT32_MIN || end > INT32_MAX || first >= end)
        return false;

    TrianglePixelSpan decoded{};
    decoded.first_pixel = static_cast<int32_t>(first);
    decoded.end_pixel = static_cast<int32_t>(end);
    decoded.lower_half = input.lower_half;
    *output = decoded;
    return true;
}

bool clip_triangle_pixel_span_to_width(const TrianglePixelSpan& input, uint16_t width,
                                       TrianglePixelSpan* output) {
    if (!output || width == 0 || input.first_pixel >= input.end_pixel)
        return false;

    const int32_t first = input.first_pixel < 0 ? 0 : input.first_pixel;
    const int32_t end = input.end_pixel > static_cast<int32_t>(width)
                            ? static_cast<int32_t>(width)
                            : input.end_pixel;
    if (first >= end) return false;

    TrianglePixelSpan clipped{};
    clipped.first_pixel = first;
    clipped.end_pixel = end;
    clipped.lower_half = input.lower_half;
    *output = clipped;
    return true;
}

bool prepare_triangle_pixel_span(const TriangleSpan& input, int16_t sample_y,
                                 const ScissorState& scissor, uint16_t framebuffer_width,
                                 TrianglePixelSpan* output) {
    if (!output || framebuffer_width == 0) return false;

    TriangleSpan scissor_clipped{};
    if (!clip_triangle_span_to_scissor(input, sample_y, scissor, &scissor_clipped))
        return false;

    TrianglePixelSpan quantized{};
    if (!quantize_triangle_span_to_pixels(scissor_clipped, &quantized))
        return false;

    TrianglePixelSpan bounded{};
    if (!clip_triangle_pixel_span_to_width(quantized, framebuffer_width, &bounded))
        return false;

    *output = bounded;
    return true;
}

bool prepare_triangle_scanline_span(const TriangleEdgeSetup& edges, int16_t sample_y,
                                    const ScissorState& scissor, uint16_t framebuffer_width,
                                    TrianglePixelSpan* output) {
    if (!output) return false;

    TriangleSpan evaluated{};
    if (!evaluate_triangle_edges_at_y(edges, sample_y, &evaluated))
        return false;

    return prepare_triangle_pixel_span(evaluated, sample_y, scissor,
                                       framebuffer_width, output);
}


bool evaluate_triangle_subscanlines(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                    TriangleSubscanlineSpan output[4]) {
    if (!output || edges.yh > edges.ym || edges.ym > edges.yl)
        return false;

    const int32_t first_y = static_cast<int32_t>(pixel_y) * 4;
    const int32_t major_base_y = static_cast<int32_t>(edges.yh) & ~3;

    TriangleSubscanlineSpan evaluated[4]{};
    for (int i = 0; i < 4; ++i) {
        const int32_t y = first_y + i;
        if (y < edges.yh || y >= edges.yl)
            continue;
        if (y < INT16_MIN || y > INT16_MAX)
            return false;

        const bool lower_half = y >= edges.ym;
        int32_t major_x = 0;
        int32_t minor_x = 0;
        if (!evaluate_edge(edges.xh, edges.dxhdy, static_cast<int16_t>(y),
                           static_cast<int16_t>(major_base_y), &major_x))
            return false;

        if (lower_half) {
            if (!evaluate_edge(edges.xl, edges.dxldy, static_cast<int16_t>(y),
                               edges.ym, &minor_x))
                return false;
        } else {
            if (!evaluate_edge(edges.xm, edges.dxmdy, static_cast<int16_t>(y),
                               static_cast<int16_t>(major_base_y), &minor_x))
                return false;
        }

        const int32_t left_x = edges.left_major ? major_x : minor_x;
        const int32_t right_x = edges.left_major ? minor_x : major_x;
        if (right_x <= left_x)
            continue;

        // Eight horizontal coverage positions per pixel. Use mathematical
        // floor so negative screen coordinates quantize consistently.
        const int64_t left = left_x;
        const int64_t right = right_x;
        const int64_t left_q = left >= 0 ? left / 8192
                                         : -((-left + 8191) / 8192);
        const int64_t right_q = right >= 0 ? right / 8192
                                           : -((-right + 8191) / 8192);
        if (left_q < INT32_MIN || left_q > INT32_MAX ||
            right_q < INT32_MIN || right_q > INT32_MAX)
            return false;
        if (right_q <= left_q)
            continue;

        evaluated[i].y_subscanline = static_cast<int16_t>(y);
        evaluated[i].left_subpixel = static_cast<int32_t>(left_q);
        evaluated[i].right_subpixel = static_cast<int32_t>(right_q);
        evaluated[i].lower_half = lower_half;
        evaluated[i].valid = true;
    }

    for (int i = 0; i < 4; ++i)
        output[i] = evaluated[i];
    return true;
}



bool prepare_triangle_coverage_row(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                   const ScissorState& scissor, uint16_t framebuffer_width,
                                   TriangleSubscanlineSpan output[4]) {
    if (!output || framebuffer_width == 0 ||
        scissor.xh >= scissor.xl || scissor.yh >= scissor.yl)
        return false;

    TriangleSubscanlineSpan evaluated[4]{};
    if (!evaluate_triangle_subscanlines(edges, pixel_y, evaluated))
        return false;

    // Scissor coordinates are 10.2; multiply by two to express them in
    // the 1/8-pixel coordinate system used by the coverage spans.
    const int64_t clip_left = static_cast<int64_t>(scissor.xh) * 2;
    const int64_t clip_right = static_cast<int64_t>(scissor.xl) * 2;
    const int64_t framebuffer_right = static_cast<int64_t>(framebuffer_width) * 8;
    const int64_t left_limit = clip_left > 0 ? clip_left : 0;
    const int64_t right_limit = clip_right < framebuffer_right
                                    ? clip_right : framebuffer_right;

    for (int i = 0; i < 4; ++i) {
        if (!evaluated[i].valid)
            continue;
        if (evaluated[i].y_subscanline < scissor.yh ||
            evaluated[i].y_subscanline >= scissor.yl) {
            evaluated[i].valid = false;
            continue;
        }

        const int64_t left = evaluated[i].left_subpixel > left_limit
                                 ? evaluated[i].left_subpixel : left_limit;
        const int64_t right = evaluated[i].right_subpixel < right_limit
                                  ? evaluated[i].right_subpixel : right_limit;
        if (left >= right) {
            evaluated[i].valid = false;
            continue;
        }
        evaluated[i].left_subpixel = static_cast<int32_t>(left);
        evaluated[i].right_subpixel = static_cast<int32_t>(right);
    }

    for (int i = 0; i < 4; ++i)
        output[i] = evaluated[i];
    return true;
}


uint16_t triangle_subpixel_mask_for_pixel(const TriangleSubscanlineSpan spans[4],
                                          int32_t pixel_x) {
    if (!spans) return 0;

    // The eight RDP coverage samples occupy the checkerboard positions selected
    // by 0xa5a5. X is measured in eighth-pixels; each sample is at the center
    // of its 1/4-pixel cell. The two active columns alternate by sub-scanline.
    static const int8_t sample_x_eighths[4][2] = {
        {1, 5}, {3, 7}, {1, 5}, {3, 7}
    };
    static const uint8_t sample_columns[4][2] = {
        {0, 2}, {1, 3}, {0, 2}, {1, 3}
    };

    uint16_t mask = 0;
    const int64_t pixel_origin = static_cast<int64_t>(pixel_x) * 8;
    for (int row = 0; row < 4; ++row) {
        if (!spans[row].valid) continue;
        for (int sample = 0; sample < 2; ++sample) {
            const int64_t x = pixel_origin + sample_x_eighths[row][sample];
            if (x >= spans[row].left_subpixel && x < spans[row].right_subpixel) {
                const uint8_t bit = static_cast<uint8_t>(row * 4 +
                    sample_columns[row][sample]);
                mask = static_cast<uint16_t>(mask | (1u << bit));
            }
        }
    }
    return mask;
}


uint8_t triangle_pixel_coverage_value(const TriangleSubscanlineSpan spans[4],
                                      int32_t pixel_x) {
    return triangle_subpixel_coverage_value(
        triangle_subpixel_mask_for_pixel(spans, pixel_x));
}

bool triangle_pixel_coverage_derivatives(const TriangleSubscanlineSpan spans[4],
                                         int32_t pixel_x,
                                         uint8_t* offset_x, uint8_t* offset_y) {
    if (!offset_x || !offset_y) return false;

    const uint16_t mask = triangle_subpixel_mask_for_pixel(spans, pixel_x);
    // Convert the row-major 4x4 mask into Angrylion's packed 8-sample byte.
    // The active checkerboard positions are bits 0,2 / 5,7 / 8,10 / 13,15.
    static const uint8_t mask_bits[8] = {0, 5, 2, 7, 8, 13, 10, 15};
    uint8_t packed = 0;
    for (uint8_t bit = 0; bit < 8; ++bit)
        if (mask & static_cast<uint16_t>(1u << mask_bits[bit]))
            packed = static_cast<uint8_t>(packed | (1u << bit));

    static const uint8_t yarray[16] = {
        0, 0, 1, 0, 2, 0, 1, 0, 3, 0, 1, 0, 2, 0, 1, 0
    };
    static const uint8_t xarray[16] = {
        0, 3, 2, 2, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0
    };
    uint16_t expanded = static_cast<uint16_t>(
        (packed & 0x05u) | ((packed & 0x5au) << 4u) |
        ((packed & 0xa0u) << 8u));
    uint16_t row_presence = 0;
    for (uint8_t row = 0; row < 4; ++row)
        row_presence |= static_cast<uint16_t>(
            ((expanded & (0xf000u >> (row * 4u))) != 0u) << row);

    const uint8_t oy = yarray[row_presence];
    const uint16_t selected_row = static_cast<uint16_t>(
        (expanded & (0xf000u >> (oy * 4u))) >> ((oy ^ 3u) * 4u));
    const uint8_t ox = xarray[selected_row];

    *offset_x = ox;
    *offset_y = oy;
    return true;
}


bool evaluate_triangle_pixel_row(const TriangleSubscanlineSpan spans[4],
                                 uint16_t framebuffer_width, const RdpState& state,
                                 bool two_cycle, const CombineInputs& dynamic_inputs,
                                 RdpPixelResult* pixels) {
    if (!spans || !pixels || framebuffer_width == 0) return false;

    // Validate the combiner before writing any output, so invalid selectors do
    // not leave a partially updated row. Coverage itself does not alter color.
    bool has_coverage = false;
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        if (triangle_pixel_coverage_value(spans, x) != 0) {
            has_coverage = true;
            break;
        }
    }
    if (has_coverage) {
        RdpPixelResult probe{};
        if (!evaluate_rdp_pixel(state, two_cycle, 1, dynamic_inputs, &probe))
            return false;
    }

    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        const uint8_t coverage = triangle_pixel_coverage_value(spans, x);
        if (!evaluate_rdp_pixel(state, two_cycle, coverage, dynamic_inputs, &pixels[x]))
            return false;
    }
    return true;
}

bool evaluate_triangle_pixel_row_with_inputs(const TriangleSubscanlineSpan spans[4],
                                             uint16_t framebuffer_width, const RdpState& state,
                                             bool two_cycle, const CombineInputs* pixel_inputs,
                                             RdpPixelResult* pixels) {
    if (!spans || !pixel_inputs || !pixels || framebuffer_width == 0) return false;

    // Preflight every covered pixel before writing, preserving all-or-nothing
    // behavior when a per-pixel selector/input combination is invalid.
    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        if (triangle_pixel_coverage_value(spans, x) == 0) continue;
        RdpPixelResult probe{};
        if (!evaluate_rdp_pixel(state, two_cycle, 1, pixel_inputs[x], &probe))
            return false;
    }

    for (uint16_t x = 0; x < framebuffer_width; ++x) {
        const uint8_t coverage = triangle_pixel_coverage_value(spans, x);
        if (!evaluate_rdp_pixel(state, two_cycle, coverage, pixel_inputs[x], &pixels[x]))
            return false;
    }
    return true;
}

bool rasterize_triangle_coverage_row(const TriangleSubscanlineSpan spans[4],
                                     uint16_t framebuffer_width, uint8_t* coverage) {
    if (!spans || !coverage || framebuffer_width == 0)
        return false;

    for (uint16_t x = 0; x < framebuffer_width; ++x)
        coverage[x] = triangle_pixel_coverage_value(spans, x);
    return true;
}

bool rasterize_triangle_coverage_scanline(const TriangleEdgeSetup& edges, int16_t pixel_y,
                                          const ScissorState& scissor,
                                          uint16_t framebuffer_width, uint8_t* coverage) {
    if (!coverage || framebuffer_width == 0)
        return false;

    TriangleSubscanlineSpan spans[4]{};
    if (!prepare_triangle_coverage_row(edges, pixel_y, scissor,
                                       framebuffer_width, spans))
        return false;

    return rasterize_triangle_coverage_row(spans, framebuffer_width, coverage);
}


uint8_t triangle_subpixel_coverage_value(uint16_t subpixel_mask) {
    // The RDP's 4x4 coverage dither mask is 0xa5a5. Only its eight
    // selected sample positions contribute to the 3-bit coverage count.
    uint16_t selected = static_cast<uint16_t>(subpixel_mask & 0xa5a5u);
    uint8_t coverage = 0;
    while (selected != 0) {
        coverage = static_cast<uint8_t>(coverage + (selected & 1u));
        selected = static_cast<uint16_t>(selected >> 1);
    }
    return coverage;
}


bool evaluate_triangle_edges_at_y(const TriangleEdgeSetup& edges, int16_t sample_y,
                                  TriangleSpan* span) {
    if (!span || edges.yh > edges.ym || edges.ym > edges.yl ||
        sample_y < edges.yh || sample_y >= edges.yl)
        return false;

    const bool lower_half = sample_y >= edges.ym;
    int32_t major_x = 0;
    int32_t minor_x = 0;
    if (!evaluate_edge(edges.xh, edges.dxhdy, sample_y, edges.yh, &major_x))
        return false;

    if (lower_half) {
        if (!evaluate_edge(edges.xl, edges.dxldy, sample_y, edges.ym, &minor_x))
            return false;
    } else {
        if (!evaluate_edge(edges.xm, edges.dxmdy, sample_y, edges.yh, &minor_x))
            return false;
    }

    TriangleSpan decoded{};
    decoded.lower_half = lower_half;
    decoded.left_x = edges.left_major ? major_x : minor_x;
    decoded.right_x = edges.left_major ? minor_x : major_x;
    *span = decoded;
    return true;
}

} } // namespace n64vk::rdp
