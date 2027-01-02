#include "rdp_state.h"
#include "rdp_depth.h"

#include <new>

namespace n64vk { namespace rdp {
namespace {
inline uint32_t field(uint32_t value, unsigned shift, uint32_t mask) {
    return (value >> shift) & mask;
}

uint8_t clamp_rdp_9bit_to_8(int32_t value) {
    // Equivalent to bitfieldExtract(value - 0x80, 0, 9) + 0x80,
    // followed by the RDP's unsigned 8-bit clamp.
    const uint32_t low_nine =
        (static_cast<uint32_t>(value) - 0x80u) & 0x1ffu;
    const int32_t signed_nine = (low_nine & 0x100u) != 0u
        ? static_cast<int32_t>(low_nine) - 0x200
        : static_cast<int32_t>(low_nine);
    const int32_t adjusted = signed_nine + 0x80;
    if (adjusted < 0) return 0u;
    if (adjusted > 255) return 255u;
    return static_cast<uint8_t>(adjusted);
}
}


bool derive_rdp_blender_shifts(const RdpBlenderShiftInputs& inputs,
                               RdpBlenderShiftResult* output) {
    if (!output || inputs.dzpixenc > 0x0fu ||
        inputs.rawdzmem > 0x0fu || inputs.previous_rawdzmem > 0x0fu)
        return false;
    const auto clip_shift = [](int32_t value) -> uint8_t {
        if (value < 0) return 0u;
        if (value > 4) return 4u;
        return static_cast<uint8_t>(value);
    };
    RdpBlenderShiftResult result{};
    result.next_previous_rawdzmem = inputs.z_compare_enable
        ? inputs.rawdzmem : 0x0fu;
    if (inputs.z_compare_enable) {
        if (inputs.real_blender_shifters_needed) {
            result.shift_a = clip_shift(static_cast<int32_t>(inputs.dzpixenc) -
                                        static_cast<int32_t>(inputs.rawdzmem));
            result.shift_b = clip_shift(static_cast<int32_t>(inputs.rawdzmem) -
                                        static_cast<int32_t>(inputs.dzpixenc));
        }
        if (inputs.interpixel_blender_shifters_needed) {
            result.previous_shift_a = clip_shift(
                static_cast<int32_t>(inputs.dzpixenc) -
                static_cast<int32_t>(inputs.previous_rawdzmem));
            result.previous_shift_b = clip_shift(
                static_cast<int32_t>(inputs.previous_rawdzmem) -
                static_cast<int32_t>(inputs.dzpixenc));
        }
    } else {
        result.shift_a = clip_shift(static_cast<int32_t>(inputs.dzpixenc) - 0x0f);
        result.shift_b = clip_shift(0x0f - static_cast<int32_t>(inputs.dzpixenc));
        if (inputs.real_blender_shifters_needed) {
            result.shift_a = 0u;
            result.shift_b = inputs.dzpixenc < 0x0bu
                ? 4u : static_cast<uint8_t>(0x0fu - inputs.dzpixenc);
        }
        if (inputs.interpixel_blender_shifters_needed) {
            result.previous_shift_a = 0u;
            result.previous_shift_b = inputs.dzpixenc < 0x0bu
                ? 4u : static_cast<uint8_t>(0x0fu - inputs.dzpixenc);
        }
    }
    *output = result;
    return true;
}


bool derive_rdp_blender_shifts_for_pixel(
    const RdpDepthMemory* memory, uint32_t z_address,
    uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    uint8_t previous_rawdzmem, RdpBlenderShiftResult* output) {
    if (!output || previous_rawdzmem > 0x0fu) return false;
    uint8_t rawdzmem = 0x0fu;
    if (z_compare_enable) {
        if (!memory) return false;
        uint32_t stored_z = 0;
        uint16_t stored_delta_z = 0;
        if (!memory->read_z(z_address, &stored_z, &stored_delta_z))
            return false;
        rawdzmem = rdp_dz_encode_4(stored_delta_z);
    }
    RdpBlenderShiftInputs inputs{};
    inputs.dzpixenc = rdp_dz_encode_4(pixel_delta_z);
    inputs.rawdzmem = rawdzmem;
    inputs.previous_rawdzmem = previous_rawdzmem;
    inputs.z_compare_enable = z_compare_enable;
    inputs.real_blender_shifters_needed = real_blender_shifters_needed;
    inputs.interpixel_blender_shifters_needed = interpixel_blender_shifters_needed;
    return derive_rdp_blender_shifts(inputs, output);
}

bool derive_rdp_blender_shifts_for_pixel_with_history(
    const RdpDepthMemory* memory, uint32_t z_address,
    uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, RdpBlenderShiftResult* output) {
    if (!history || !output || history->previous_rawdzmem > 0x0fu)
        return false;
    RdpBlenderShiftResult result{};
    if (!derive_rdp_blender_shifts_for_pixel(
            memory, z_address, pixel_delta_z, z_compare_enable,
            real_blender_shifters_needed, interpixel_blender_shifters_needed,
            history->previous_rawdzmem, &result))
        return false;
    history->previous_rawdzmem = result.next_previous_rawdzmem;
    *output = result;
    return true;
}

bool decode_blender_mode(uint32_t high, uint32_t low, RdpBlenderModeState* output) {
    if (!output) return false;
    RdpBlenderModeState d{};
    d.cycle_type = static_cast<uint8_t>((high >> 20u) & 3u);
    d.cycle[0].p = static_cast<uint8_t>((low >> 30u) & 3u);
    d.cycle[0].a = static_cast<uint8_t>((low >> 26u) & 3u);
    d.cycle[0].m = static_cast<uint8_t>((low >> 22u) & 3u);
    d.cycle[0].b = static_cast<uint8_t>((low >> 18u) & 3u);
    d.cycle[1].p = static_cast<uint8_t>((low >> 28u) & 3u);
    d.cycle[1].a = static_cast<uint8_t>((low >> 24u) & 3u);
    d.cycle[1].m = static_cast<uint8_t>((low >> 20u) & 3u);
    d.cycle[1].b = static_cast<uint8_t>((low >> 16u) & 3u);
    d.force_blend = (low & (1u << 14u)) != 0;
    d.alpha_cvg_select = (low & (1u << 13u)) != 0;
    d.cvg_times_alpha = (low & (1u << 12u)) != 0;
    d.cvg_dest = static_cast<uint8_t>((low >> 8u) & 3u);
    d.color_on_cvg = (low & (1u << 7u)) != 0;
    d.image_read_enable = (low & (1u << 6u)) != 0;
    d.antialias_enable = (low & (1u << 3u)) != 0;
    d.dither_alpha_enable = (low & (1u << 1u)) != 0;
    d.alpha_compare_enable = (low & 1u) != 0;
    *output = d;
    return true;
}

namespace {
bool blender_rgb_source(uint8_t selector, uint8_t cycle_index,
                        uint8_t channel, const RdpBlenderInputs& inputs,
                        int32_t* output) {
    if (!output || channel > 2 || selector > 3 || cycle_index > 1) return false;
    const CombineRgba* color = nullptr;
    switch (selector) {
    case 0: color = cycle_index == 0 ? &inputs.pixel : &inputs.cycle0_blended; break;
    case 1: color = &inputs.memory; break;
    case 2: color = &inputs.blend_register; break;
    case 3: color = &inputs.fog_register; break;
    }
    const int32_t value = channel == 0 ? color->r : (channel == 1 ? color->g : color->b);
    if (value < 0 || value > 255) return false;
    *output = value;
    return true;
}
}


namespace {
struct RdpBlenderDividerTable {
    uint8_t values[0x8000];
    RdpBlenderDividerTable() {
        for (uint32_t i = 0; i < 0x8000u; ++i) {
            uint32_t result = 0;
            const int32_t divisor = static_cast<int32_t>((i >> 11u) & 0x0fu);
            const int32_t numerator = static_cast<int32_t>(i & 0x07ffu);
            const int32_t inverse_divisor = (~divisor) & 0x0f;
            int32_t partial[9] = {};
            int32_t temp = inverse_divisor + (numerator >> 8u) + 1;
            partial[0] = temp & 7;
            for (int32_t bit = 0; bit < 8; ++bit) {
                const int32_t numerator_bit = (numerator >> (7 - bit)) & 1;
                if (result & (0x100u >> bit))
                    temp = inverse_divisor + (partial[bit] << 1) + numerator_bit + 1;
                else
                    temp = divisor + (partial[bit] << 1) + numerator_bit;
                partial[bit + 1] = temp & 7;
                if (temp & 0x10) result |= (1u << (7 - bit));
            }
            values[i] = static_cast<uint8_t>(result);
        }
    }
};
const RdpBlenderDividerTable& rdp_blender_divider_table() {
    static const RdpBlenderDividerTable table;
    return table;
}
bool valid_blender_color(const CombineRgba& color) {
    return color.r >= 0 && color.r <= 255 &&
           color.g >= 0 && color.g <= 255 &&
           color.b >= 0 && color.b <= 255;
}
} // namespace

bool evaluate_rdp_blender_cycle(const RdpBlenderCycleInputs& inputs,
                                bool force_blend, bool intermediate_cycle,
                                RdpBlenderCycleResult* output,
                                bool special_memory_coverage,
                                uint8_t shift_a, uint8_t shift_b) {
    if (!output || !valid_blender_color(inputs.p) ||
        !valid_blender_color(inputs.m) ||
        inputs.a < 0 || inputs.a > 255 ||
        inputs.b < 0 || inputs.b > 255 ||
        shift_a > 4u || shift_b > 4u)
        return false;

    uint32_t weight_a = static_cast<uint32_t>(inputs.a) >> 3u;
    uint32_t weight_b = static_cast<uint32_t>(inputs.b) >> 3u;
    // The RDP's memory-coverage path reduces A downward and rounds B
    // upward to preserve the edge blend. In two-cycle mode the caller
    // supplies the previous-pixel shifts for the first-cycle feedback path.
    if (special_memory_coverage) {
        weight_a = (weight_a >> shift_a) & 0x3cu;
        weight_b = (weight_b >> shift_b) | 3u;
    }
    const uint32_t multiplier_b = weight_b + 1u;
    const uint32_t p[3] = {
        static_cast<uint32_t>(inputs.p.r),
        static_cast<uint32_t>(inputs.p.g),
        static_cast<uint32_t>(inputs.p.b)
    };
    const uint32_t m[3] = {
        static_cast<uint32_t>(inputs.m.r),
        static_cast<uint32_t>(inputs.m.g),
        static_cast<uint32_t>(inputs.m.b)
    };

    RdpBlenderCycleResult result{};
    result.weight_a = static_cast<uint8_t>(weight_a);
    result.weight_b = static_cast<uint8_t>(weight_b);
    int32_t* channels[3] = {&result.color.r, &result.color.g, &result.color.b};
    const uint32_t sum = ((weight_a & ~3u) + (weight_b & ~3u) + 4u) << 9u;
    const RdpBlenderDividerTable* divider = nullptr;
    if (!force_blend && !intermediate_cycle)
        divider = &rdp_blender_divider_table();

    for (uint32_t channel = 0; channel < 3u; ++channel) {
        const uint32_t numerator = p[channel] * weight_a +
                                   m[channel] * multiplier_b;
        result.numerator[channel] = static_cast<uint16_t>(numerator);
        if (intermediate_cycle || force_blend) {
            channels[channel][0] = static_cast<int32_t>((numerator >> 5u) & 0xffu);
        } else {
            const uint32_t index = sum | ((numerator >> 2u) & 0x07ffu);
            channels[channel][0] = divider->values[index];
        }
    }
    result.color.a = inputs.p.a;
    *output = result;
    return true;
}

bool evaluate_rdp_blender_cycle_with_coverage_rules(
        const RdpBlenderCycleInputs& inputs, bool force_blend,
        bool intermediate_cycle, bool blend_enable,
        bool color_on_coverage, bool coverage_wrap,
        RdpBlenderCycleResult* output,
        bool special_memory_coverage,
        uint8_t shift_a, uint8_t shift_b) {
    if (!output || shift_a > 4u || shift_b > 4u)
        return false;

    RdpBlenderCycleResult result{};
    if (!intermediate_cycle && color_on_coverage && !coverage_wrap) {
        if (!valid_blender_color(inputs.m)) return false;
        result.color = inputs.m;
        // The Blender produces RGB here; preserve the current pixel alpha.
        result.color.a = inputs.p.a;
    } else if (!intermediate_cycle && !blend_enable) {
        if (!valid_blender_color(inputs.p)) return false;
        result.color = inputs.p;
    } else if (!evaluate_rdp_blender_cycle(
                   inputs, force_blend, intermediate_cycle, &result,
                   special_memory_coverage, shift_a, shift_b)) {
        return false;
    }

    *output = result;
    return true;
}

bool evaluate_rdp_blender_cycle_with_depth_shifts(
    const RdpBlenderCycleInputs& inputs, bool force_blend,
    bool intermediate_cycle, const RdpBlenderShiftResult& shifts,
    RdpBlenderCycleResult* output) {
    const uint8_t shift_a = intermediate_cycle
        ? shifts.previous_shift_a : shifts.shift_a;
    const uint8_t shift_b = intermediate_cycle
        ? shifts.previous_shift_b : shifts.shift_b;
    return evaluate_rdp_blender_cycle(inputs, force_blend,
        intermediate_cycle, output, true, shift_a, shift_b);
}

bool evaluate_rdp_blender_cycle_for_pixel(
    const RdpBlenderCycleInputs& inputs, const RdpDepthMemory* memory,
    uint32_t z_address, uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, bool force_blend,
    bool intermediate_cycle, RdpBlenderCycleResult* output) {
    if (!history || !output) return false;
    RdpBlenderShiftHistory next_history = *history;
    RdpBlenderShiftResult shifts{};
    if (!derive_rdp_blender_shifts_for_pixel_with_history(
            memory, z_address, pixel_delta_z, z_compare_enable,
            real_blender_shifters_needed, interpixel_blender_shifters_needed,
            &next_history, &shifts))
        return false;
    RdpBlenderCycleResult result{};
    if (!evaluate_rdp_blender_cycle_with_depth_shifts(
            inputs, force_blend, intermediate_cycle, shifts, &result))
        return false;
    *history = next_history;
    *output = result;
    return true;
}

bool evaluate_rdp_blender_cycle_row_for_pixels(
    const RdpBlenderPixelInput* pixels, uint16_t pixel_count,
    const RdpDepthMemory* memory, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, bool force_blend,
    bool intermediate_cycle, RdpBlenderCycleResult* output) {
    if (!pixels || pixel_count == 0u || !history || !output)
        return false;
    RdpBlenderCycleResult* evaluated =
        new (std::nothrow) RdpBlenderCycleResult[pixel_count]();
    if (!evaluated) return false;

    RdpBlenderShiftHistory next_history = *history;
    bool success = true;
    for (uint16_t x = 0; x < pixel_count; ++x) {
        if (!evaluate_rdp_blender_cycle_for_pixel(
                pixels[x].cycle, memory, pixels[x].z_address,
                pixels[x].pixel_delta_z, z_compare_enable,
                real_blender_shifters_needed,
                interpixel_blender_shifters_needed, &next_history,
                force_blend, intermediate_cycle, &evaluated[x])) {
            success = false;
            break;
        }
    }
    if (success) {
        for (uint16_t x = 0; x < pixel_count; ++x) output[x] = evaluated[x];
        *history = next_history;
    }
    delete[] evaluated;
    return success;
}

bool resolve_rdp_coverage_destination(uint8_t cvg_dest,
                                      uint8_t memory_coverage,
                                      uint8_t pixel_coverage,
                                      bool blend_enable,
                                      uint8_t* output) {
    if (!output || cvg_dest > 3u || memory_coverage > 7u ||
        pixel_coverage > 15u)
        return false;

    const uint32_t sum = static_cast<uint32_t>(memory_coverage) + pixel_coverage;
    uint8_t result = 0u;
    switch (cvg_dest) {
    case 0u: // CLAMP: no-blend coverage wraps the encoded count at zero.
        result = blend_enable
            ? static_cast<uint8_t>(sum > 7u ? 7u : sum)
            : static_cast<uint8_t>((pixel_coverage - 1u) & 7u);
        break;
    case 1u: // WRAP: accumulate and retain the low three bits.
        result = static_cast<uint8_t>(sum & 7u);
        break;
    case 2u: // ZAP: replace destination coverage with full coverage.
        result = 7u;
        break;
    case 3u: // SAVE: preserve the coverage already in memory.
        result = memory_coverage;
        break;
    }
    *output = result;
    return true;
}

bool resolve_rdp_coverage_and_alpha(uint8_t pixel_coverage,
                                    uint16_t combiner_alpha,
                                    bool cvg_times_alpha,
                                    bool alpha_cvg_select,
                                    uint8_t* output_coverage,
                                    uint8_t* output_alpha) {
    if (!output_coverage || !output_alpha ||
        output_coverage == output_alpha ||
        pixel_coverage > 8u || combiner_alpha > 256u)
        return false;

    // Angrylion's RDP combiner path rounds the 9-bit alpha x coverage
    // product before extracting the updated 4-bit coverage value.
    const uint32_t alpha_times_coverage =
        (static_cast<uint32_t>(combiner_alpha) * pixel_coverage + 4u) >> 3u;

    uint8_t resolved_coverage = pixel_coverage;
    if (cvg_times_alpha) {
        resolved_coverage = static_cast<uint8_t>(
            (alpha_times_coverage >> 5u) & 0x0fu);
    }

    uint32_t resolved_alpha = combiner_alpha;
    if (alpha_cvg_select) {
        resolved_alpha = cvg_times_alpha
            ? alpha_times_coverage
            : (static_cast<uint32_t>(resolved_coverage) << 5u);
    }
    if (resolved_alpha > 255u) resolved_alpha = 255u;

    *output_coverage = resolved_coverage;
    *output_alpha = static_cast<uint8_t>(resolved_alpha);
    return true;
}

bool resolve_rdp_coverage_and_alpha_from_combiner(
        uint8_t pixel_coverage, int32_t combiner_alpha_9bit,
        bool cvg_times_alpha, bool alpha_cvg_select,
        uint8_t* output_coverage, uint8_t* output_alpha) {
    if (!output_coverage || !output_alpha ||
        output_coverage == output_alpha || pixel_coverage > 8u)
        return false;

    // The RDP expands an opaque 0xff clamp result to the 0x100 marker.
    uint16_t alpha = clamp_rdp_9bit_to_8(combiner_alpha_9bit);
    if (alpha == 255u) alpha = 256u;

    return resolve_rdp_coverage_and_alpha(
        pixel_coverage, alpha, cvg_times_alpha, alpha_cvg_select,
        output_coverage, output_alpha);
}

bool set_rdp_blender_memory_coverage(uint8_t stored_coverage,
                                     bool image_read_enable,
                                     RdpBlenderInputs* inputs) {
    if (!inputs || stored_coverage > 7u) return false;
    const uint8_t effective_coverage = image_read_enable ? stored_coverage : 7u;
    inputs->memory_alpha = static_cast<int32_t>(effective_coverage) << 5u;
    return true;
}

bool resolve_rdp_blender_cycle_inputs(const BlenderCycleSelectors& selectors,
                                      uint8_t cycle_index,
                                      const RdpBlenderInputs& inputs,
                                      RdpBlenderCycleInputs* output) {
    if (!output || cycle_index > 1 || selectors.p > 3 || selectors.a > 3 ||
        selectors.m > 3 || selectors.b > 3 ||
        inputs.memory_alpha < 0 || inputs.memory_alpha > 255 ||
        inputs.pixel.a < 0 || inputs.pixel.a > 255)
        return false;

    const CombineRgba* alpha_source = nullptr;
    switch (selectors.a) {
    case 0: alpha_source = &inputs.pixel; break;
    case 1: alpha_source = &inputs.fog_register; break;
    case 2: alpha_source = &inputs.shade; break;
    case 3: break;
    }
    const int32_t alpha = alpha_source ? alpha_source->a : 0;
    if (alpha < 0 || alpha > 255) return false;

    RdpBlenderCycleInputs result{};
    if (!blender_rgb_source(selectors.p, cycle_index, 0, inputs, &result.p.r) ||
        !blender_rgb_source(selectors.p, cycle_index, 1, inputs, &result.p.g) ||
        !blender_rgb_source(selectors.p, cycle_index, 2, inputs, &result.p.b) ||
        !blender_rgb_source(selectors.m, cycle_index, 0, inputs, &result.m.r) ||
        !blender_rgb_source(selectors.m, cycle_index, 1, inputs, &result.m.g) ||
        !blender_rgb_source(selectors.m, cycle_index, 2, inputs, &result.m.b))
        return false;

    // The RDP's pixel-alpha signal is independent of the P RGB mux.
    // Preserve it even when P selects memory/blend/fog RGB or cycle-0 feedback.
    result.p.a = inputs.pixel.a;
    result.a = alpha;
    switch (selectors.b) {
    case 0: result.b = 255 - alpha; break;
    case 1: result.b = inputs.memory_alpha; break;
    case 2: result.b = 255; break;
    case 3: result.b = 0; break;
    }
    *output = result;
    return true;
}

bool evaluate_rdp_blender_selected_cycle_for_pixel(
        const BlenderCycleSelectors& selectors, uint8_t cycle_index,
        const RdpBlenderInputs& blender_inputs, const RdpDepthMemory* memory,
        uint32_t z_address, uint16_t pixel_delta_z, bool z_compare_enable,
        bool real_blender_shifters_needed,
        bool interpixel_blender_shifters_needed,
        RdpBlenderShiftHistory* history, bool force_blend,
        bool intermediate_cycle, RdpBlenderCycleResult* output) {
    if (!history || !output) return false;
    RdpBlenderCycleInputs resolved{};
    if (!resolve_rdp_blender_cycle_inputs(
            selectors, cycle_index, blender_inputs, &resolved))
        return false;

    RdpBlenderShiftHistory next_history = *history;
    RdpBlenderCycleResult result{};
    if (!evaluate_rdp_blender_cycle_for_pixel(
            resolved, memory, z_address, pixel_delta_z, z_compare_enable,
            real_blender_shifters_needed, interpixel_blender_shifters_needed,
            &next_history, force_blend, intermediate_cycle, &result))
        return false;

    *history = next_history;
    *output = result;
    return true;
}

bool resolve_rdp_blender_cycle_from_combiner(
        const BlenderCycleSelectors& selectors, uint8_t cycle_index,
        const CombineCycleResult& combiner_result,
        const RdpBlenderInputs& other_inputs, RdpBlenderCycleInputs* output) {
    if (!output) return false;
    RdpBlenderInputs resolved = other_inputs;
    if (!convert_combine_result_to_blender_pixel(
            combiner_result, &resolved.pixel))
        return false;
    RdpBlenderCycleInputs candidate{};
    if (!resolve_rdp_blender_cycle_inputs(
            selectors, cycle_index, resolved, &candidate))
        return false;
    *output = candidate;
    return true;
}

bool resolve_rdp_blender_cycle_from_pixel(
        const BlenderCycleSelectors& selectors, uint8_t cycle_index,
        const RdpPixelResult& pixel_result,
        const RdpBlenderInputs& other_inputs, RdpBlenderCycleInputs* output) {
    if (!output) return false;
    RdpBlenderInputs resolved = other_inputs;
    if (!convert_combine_result_to_blender_pixel(
            pixel_result.color, &resolved.pixel))
        return false;
    resolved.pixel.a = pixel_result.blender_alpha;
    RdpBlenderCycleInputs candidate{};
    if (!resolve_rdp_blender_cycle_inputs(
            selectors, cycle_index, resolved, &candidate))
        return false;
    *output = candidate;
    return true;
}

bool evaluate_rdp_blender_pixel(
        const BlenderCycleSelectors& selectors, uint8_t cycle_index,
        const RdpPixelResult& pixel_result,
        const RdpBlenderInputs& other_inputs,
        bool force_blend, bool intermediate_cycle, bool color_on_coverage,
        RdpBlenderCycleResult* output,
        uint8_t shift_a, uint8_t shift_b) {
    if (!output || !pixel_result.covered ||
        pixel_result.framebuffer_coverage > 7u)
        return false;

    RdpBlenderCycleInputs cycle_inputs{};
    if (!resolve_rdp_blender_cycle_from_pixel(
            selectors, cycle_index, pixel_result, other_inputs,
            &cycle_inputs))
        return false;

    RdpBlenderCycleResult candidate{};
    if (!evaluate_rdp_blender_cycle_with_coverage_rules(
            cycle_inputs, force_blend, intermediate_cycle,
            pixel_result.blend_enable, color_on_coverage,
            pixel_result.coverage_wrap, &candidate,
            selectors.b == 1u, shift_a, shift_b))
        return false;

    *output = candidate;
    return true;
}

bool evaluate_rdp_blender_two_cycle_pixel(
        const BlenderCycleSelectors selectors[2],
        const RdpPixelResult& pixel_result,
        const RdpBlenderInputs& other_inputs,
        bool force_blend, bool color_on_coverage,
        const RdpBlenderShiftResult& shifts,
        RdpBlenderTwoCycleResult* output) {
    if (!selectors || !output || !pixel_result.covered ||
        pixel_result.framebuffer_coverage > 7u ||
        shifts.shift_a > 4u || shifts.shift_b > 4u ||
        shifts.previous_shift_a > 4u || shifts.previous_shift_b > 4u)
        return false;

    // Cycle 0 is always the intermediate path: it cannot use final-cycle
    // blend-enable or color-on-coverage bypasses.
    RdpBlenderCycleResult cycle0{};
    if (!evaluate_rdp_blender_pixel(
            selectors[0], 0u, pixel_result, other_inputs,
            force_blend, true, false, &cycle0,
            shifts.previous_shift_a, shifts.previous_shift_b))
        return false;

    // The first cycle's RGB becomes pixel_color for the second cycle. Its
    // alpha is still the original combiner pixel alpha, as on the RDP.
    RdpBlenderInputs cycle1_inputs = other_inputs;
    cycle1_inputs.cycle0_blended = cycle0.color;

    RdpBlenderCycleResult cycle1{};
    if (!evaluate_rdp_blender_pixel(
            selectors[1], 1u, pixel_result, cycle1_inputs,
            force_blend, false, color_on_coverage, &cycle1,
            shifts.shift_a, shifts.shift_b))
        return false;

    RdpBlenderTwoCycleResult candidate{};
    candidate.cycle0 = cycle0;
    candidate.cycle1 = cycle1;
    *output = candidate;
    return true;
}

bool evaluate_rdp_blender_mode_pixel(
        const RdpBlenderModeState& mode,
        const RdpPixelResult& pixel_result,
        const RdpBlenderInputs& other_inputs,
        const RdpBlenderShiftResult& shifts,
        RdpBlenderPipelineResult* output) {
    if (!output || mode.cycle_type > 1u)
        return false;

    RdpBlenderPipelineResult candidate{};
    if (mode.cycle_type == 0u) {
        // One-cycle mode uses the first blender mux set as the final cycle.
        if (!evaluate_rdp_blender_pixel(
                mode.cycle[0], 0u, pixel_result, other_inputs,
                mode.force_blend, false, mode.color_on_cvg,
                &candidate.cycle[0], shifts.shift_a, shifts.shift_b))
            return false;
        candidate.cycle_count = 1u;
    } else {
        RdpBlenderTwoCycleResult two_cycle{};
        if (!evaluate_rdp_blender_two_cycle_pixel(
                mode.cycle, pixel_result, other_inputs,
                mode.force_blend, mode.color_on_cvg, shifts,
                &two_cycle))
            return false;
        candidate.cycle[0] = two_cycle.cycle0;
        candidate.cycle[1] = two_cycle.cycle1;
        candidate.cycle_count = 2u;
    }

    *output = candidate;
    return true;
}

bool prepare_rdp_blender_mode_pixel_row(
        const RdpPixelResult* pixel_results,
        const RdpBlenderInputs* blender_inputs, uint16_t pixel_count,
        RdpBlenderModePixelInput* output) {
    if (!pixel_results || !blender_inputs || pixel_count == 0u || !output)
        return false;

    RdpBlenderModePixelInput* candidate =
        new (std::nothrow) RdpBlenderModePixelInput[pixel_count]();
    if (!candidate) return false;

    bool success = true;
    for (uint16_t i = 0; i < pixel_count; ++i) {
        if (pixel_results[i].covered &&
            (pixel_results[i].coverage == 0u ||
             pixel_results[i].framebuffer_coverage > 7u ||
             (pixel_results[i].raw_memory_delta_z_valid &&
              pixel_results[i].raw_memory_delta_z > 0x0fu))) {
            success = false;
            break;
        }
        candidate[i].pixel = pixel_results[i];
        candidate[i].blender_inputs = blender_inputs[i];
        candidate[i].z_address = pixel_results[i].z_address;
        candidate[i].pixel_delta_z = pixel_results[i].pixel_delta_z;
        candidate[i].raw_memory_delta_z =
            pixel_results[i].raw_memory_delta_z;
        candidate[i].raw_memory_delta_z_valid =
            pixel_results[i].raw_memory_delta_z_valid;
    }

    if (success) {
        for (uint16_t i = 0; i < pixel_count; ++i)
            output[i] = candidate[i];
    }
    delete[] candidate;
    return success;
}

bool evaluate_rdp_blender_mode_row_for_pixels(
        const RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
        const RdpBlenderModeState& mode, const RdpDepthMemory* depth_memory,
        bool z_compare_enable, RdpBlenderShiftHistory* history,
        RdpBlenderPipelineResult* output) {
    if (!pixels || pixel_count == 0u || !history || !output ||
        mode.cycle_type > 1u || history->previous_rawdzmem > 0x0fu ||
        (z_compare_enable && !depth_memory))
        return false;

    RdpBlenderPipelineResult* evaluated =
        new (std::nothrow) RdpBlenderPipelineResult[pixel_count]();
    if (!evaluated) return false;

    // The first blend cycle uses the previous-pixel shifts only when its B
    // mux selects memory coverage. The final cycle uses current-pixel shifts
    // under the same condition for its own B mux.
    const bool real_shifters_needed = mode.cycle_type == 0u
        ? mode.cycle[0].b == 1u : mode.cycle[1].b == 1u;
    const bool interpixel_shifters_needed =
        mode.cycle_type == 1u && mode.cycle[0].b == 1u;

    RdpBlenderShiftHistory next_history = *history;
    bool success = true;
    for (uint16_t x = 0; x < pixel_count && success; ++x) {
        // Uncovered span positions are not RDP pixel transactions: they do
        // not invoke the Blender and do not advance the pipelined Delta-Z.
        if (!pixels[x].pixel.covered) continue;

        RdpBlenderShiftResult shifts{};
        bool shift_success = false;
        if (pixels[x].pixel.raw_memory_delta_z_valid) {
            // The triangle Z stage captured memory Delta-Z before Z writeback.
            // Use that saved value instead of rereading potentially updated Z RAM.
            RdpBlenderShiftInputs shift_inputs{};
            shift_inputs.dzpixenc =
                rdp_dz_encode_4(pixels[x].pixel_delta_z);
            shift_inputs.rawdzmem = z_compare_enable
                ? pixels[x].raw_memory_delta_z : 0x0fu;
            shift_inputs.previous_rawdzmem =
                next_history.previous_rawdzmem;
            shift_inputs.z_compare_enable = z_compare_enable;
            shift_inputs.real_blender_shifters_needed =
                real_shifters_needed;
            shift_inputs.interpixel_blender_shifters_needed =
                interpixel_shifters_needed;
            shift_success = derive_rdp_blender_shifts(
                shift_inputs, &shifts);
            if (shift_success)
                next_history.previous_rawdzmem =
                    shifts.next_previous_rawdzmem;
        } else {
            shift_success = derive_rdp_blender_shifts_for_pixel_with_history(
                depth_memory, pixels[x].z_address,
                pixels[x].pixel_delta_z, z_compare_enable,
                real_shifters_needed, interpixel_shifters_needed,
                &next_history, &shifts);
        }
        if (!shift_success ||
            !evaluate_rdp_blender_mode_pixel(
                mode, pixels[x].pixel, pixels[x].blender_inputs,
                shifts, &evaluated[x]))
            success = false;
    }

    if (success) {
        for (uint16_t x = 0; x < pixel_count; ++x)
            output[x] = evaluated[x];
        *history = next_history;
    }
    delete[] evaluated;
    return success;
}

bool decode_combine_mode(uint32_t high, uint32_t low, CombineModeState* output) {
    if (!output) return false;

    CombineModeState decoded{};
    CombineCycleSelectors& first = decoded.cycle[0];
    first.rgb_a = static_cast<uint8_t>((high >> 20) & 0x0fu);
    first.rgb_b = static_cast<uint8_t>((low >> 28) & 0x0fu);
    first.rgb_c = static_cast<uint8_t>((high >> 15) & 0x1fu);
    first.rgb_d = static_cast<uint8_t>((low >> 15) & 0x07u);
    first.alpha_a = static_cast<uint8_t>((high >> 12) & 0x07u);
    first.alpha_b = static_cast<uint8_t>((low >> 12) & 0x07u);
    first.alpha_c = static_cast<uint8_t>((high >> 9) & 0x07u);
    first.alpha_d = static_cast<uint8_t>((low >> 9) & 0x07u);

    CombineCycleSelectors& second = decoded.cycle[1];
    second.rgb_a = static_cast<uint8_t>((high >> 5) & 0x0fu);
    second.rgb_b = static_cast<uint8_t>((low >> 24) & 0x0fu);
    second.rgb_c = static_cast<uint8_t>(high & 0x1fu);
    second.rgb_d = static_cast<uint8_t>((low >> 6) & 0x07u);
    second.alpha_a = static_cast<uint8_t>((low >> 21) & 0x07u);
    second.alpha_b = static_cast<uint8_t>((low >> 3) & 0x07u);
    second.alpha_c = static_cast<uint8_t>((low >> 18) & 0x07u);
    second.alpha_d = static_cast<uint8_t>(low & 0x07u);

    *output = decoded;
    return true;
}


namespace {
int32_t combine_rgb_component(const CombineRgba& color, uint8_t channel) {
    return channel == 0 ? color.r : (channel == 1 ? color.g : color.b);
}
}

bool resolve_combine_rgb_input(CombineRgbCoefficient coefficient, uint8_t mux,
                               uint8_t channel, int32_t* output,
                               const CombineInputs& inputs) {
    if (!output || channel > 2) return false;
    int32_t value = 0;
    switch (coefficient) {
    case CombineRgbCoefficient::A:
        switch (mux) {
        case 0: value = combine_rgb_component(inputs.combined, channel); break;
        case 1: value = combine_rgb_component(inputs.texel0, channel); break;
        case 2: value = combine_rgb_component(inputs.texel1, channel); break;
        case 3: value = combine_rgb_component(inputs.primitive, channel); break;
        case 4: value = combine_rgb_component(inputs.shade, channel); break;
        case 5: value = combine_rgb_component(inputs.environment, channel); break;
        case 6: value = 256; break;
        case 7: value = inputs.noise; break;
        default: value = 0; break;
        }
        break;
    case CombineRgbCoefficient::B:
        switch (mux) {
        case 0: value = combine_rgb_component(inputs.combined, channel); break;
        case 1: value = combine_rgb_component(inputs.texel0, channel); break;
        case 2: value = combine_rgb_component(inputs.texel1, channel); break;
        case 3: value = combine_rgb_component(inputs.primitive, channel); break;
        case 4: value = combine_rgb_component(inputs.shade, channel); break;
        case 5: value = combine_rgb_component(inputs.environment, channel); break;
        case 6: value = combine_rgb_component(inputs.center, channel); break;
        case 7: value = inputs.k4; break;
        default: value = 0; break;
        }
        break;
    case CombineRgbCoefficient::C:
        switch (mux) {
        case 0: value = combine_rgb_component(inputs.combined, channel); break;
        case 1: value = combine_rgb_component(inputs.texel0, channel); break;
        case 2: value = combine_rgb_component(inputs.texel1, channel); break;
        case 3: value = combine_rgb_component(inputs.primitive, channel); break;
        case 4: value = combine_rgb_component(inputs.shade, channel); break;
        case 5: value = combine_rgb_component(inputs.environment, channel); break;
        case 6: value = combine_rgb_component(inputs.scale, channel); break;
        case 7: value = inputs.combined.a; break;
        case 8: value = inputs.texel0.a; break;
        case 9: value = inputs.texel1.a; break;
        case 10: value = inputs.primitive.a; break;
        case 11: value = inputs.shade.a; break;
        case 12: value = inputs.environment.a; break;
        case 13: value = inputs.lod_fraction; break;
        case 14: value = inputs.primitive_lod_fraction; break;
        case 15: value = inputs.k5; break;
        default: value = 0; break;
        }
        break;
    case CombineRgbCoefficient::D:
        switch (mux) {
        case 0: value = combine_rgb_component(inputs.combined, channel); break;
        case 1: value = combine_rgb_component(inputs.texel0, channel); break;
        case 2: value = combine_rgb_component(inputs.texel1, channel); break;
        case 3: value = combine_rgb_component(inputs.primitive, channel); break;
        case 4: value = combine_rgb_component(inputs.shade, channel); break;
        case 5: value = combine_rgb_component(inputs.environment, channel); break;
        case 6: value = 256; break;
        default: value = 0; break;
        }
        break;
    }
    *output = value;
    return true;
}

bool resolve_combine_alpha_input(uint8_t mux, bool coefficient_c,
                                 int32_t* output, const CombineInputs& inputs) {
    if (!output) return false;
    int32_t value = 0;
    if (!coefficient_c) {
        switch (mux) {
        case 0: value = inputs.combined.a; break;
        case 1: value = inputs.texel0.a; break;
        case 2: value = inputs.texel1.a; break;
        case 3: value = inputs.primitive.a; break;
        case 4: value = inputs.shade.a; break;
        case 5: value = inputs.environment.a; break;
        case 6: value = 256; break;
        default: value = 0; break;
        }
    } else {
        switch (mux) {
        case 0: value = inputs.lod_fraction; break;
        case 1: value = inputs.combined.a; break;
        case 2: value = inputs.texel0.a; break;
        case 3: value = inputs.texel1.a; break;
        case 4: value = inputs.primitive.a; break;
        case 5: value = inputs.shade.a; break;
        case 6: value = inputs.environment.a; break;
        case 7: value = inputs.primitive_lod_fraction; break;
        }
    }
    *output = value;
    return true;
}

namespace {
int32_t expand_combine_abd(int32_t value) {
    const int32_t raw = static_cast<uint32_t>(value) & 0x1ff;
    const int32_t biased = (raw - 0x80) & 0x1ff;
    const int32_t signed_value = (biased & 0x100) ? biased - 0x200 : biased;
    return signed_value + 0x80;
}

int32_t arithmetic_shift_right_8(int32_t value) {
    if (value >= 0) return value / 256;
    return -((-value + 255) / 256);
}
} // namespace

bool evaluate_combine_equation(int32_t a, int32_t b, int32_t c,
                               int32_t d, int32_t* output) {
    if (!output) return false;

    const int32_t expanded_a = expand_combine_abd(a);
    const int32_t expanded_b = expand_combine_abd(b);
    const int32_t expanded_d = expand_combine_abd(d);
    const uint32_t raw_multiplier = static_cast<uint32_t>(c) & 0x1ffu;
    const int32_t multiplier = (raw_multiplier & 0x100u) != 0u
        ? static_cast<int32_t>(raw_multiplier) - 0x200
        : static_cast<int32_t>(raw_multiplier);
    const int32_t product = (expanded_a - expanded_b) * multiplier;
    const int32_t rounded = arithmetic_shift_right_8(product + 0x80);
    *output = rounded + expanded_d;
    return true;
}

bool load_combine_state_colors(const RdpState& state, CombineInputs* inputs) {
    if (!inputs) return false;
    const uint32_t primitive = state.primitive_color;
    const uint32_t environment = state.environment_color;
    inputs->primitive = CombineRgba(
        static_cast<int32_t>((primitive >> 24) & 0xffu),
        static_cast<int32_t>((primitive >> 16) & 0xffu),
        static_cast<int32_t>((primitive >> 8) & 0xffu),
        static_cast<int32_t>(primitive & 0xffu));
    inputs->environment = CombineRgba(
        static_cast<int32_t>((environment >> 24) & 0xffu),
        static_cast<int32_t>((environment >> 16) & 0xffu),
        static_cast<int32_t>((environment >> 8) & 0xffu),
        static_cast<int32_t>(environment & 0xffu));
    return true;
}

bool evaluate_combine_cycle(const CombineCycleSelectors& selectors,
                            const CombineInputs& inputs,
                            CombineCycleResult* output) {
    if (!output) return false;
    const auto evaluate_rgb = [&inputs](uint8_t channel, uint8_t a_mux,
                                        uint8_t b_mux, uint8_t c_mux,
                                        uint8_t d_mux, int32_t* result) -> bool {
        int32_t a = 0, b = 0, c = 0, d = 0;
        return resolve_combine_rgb_input(CombineRgbCoefficient::A, a_mux, channel, &a, inputs) &&
               resolve_combine_rgb_input(CombineRgbCoefficient::B, b_mux, channel, &b, inputs) &&
               resolve_combine_rgb_input(CombineRgbCoefficient::C, c_mux, channel, &c, inputs) &&
               resolve_combine_rgb_input(CombineRgbCoefficient::D, d_mux, channel, &d, inputs) &&
               evaluate_combine_equation(a, b, c, d, result);
    };
    int32_t alpha_a = 0, alpha_b = 0, alpha_c = 0, alpha_d = 0;
    CombineCycleResult result{};
    if (!evaluate_rgb(0, selectors.rgb_a, selectors.rgb_b, selectors.rgb_c, selectors.rgb_d, &result.r) ||
        !evaluate_rgb(1, selectors.rgb_a, selectors.rgb_b, selectors.rgb_c, selectors.rgb_d, &result.g) ||
        !evaluate_rgb(2, selectors.rgb_a, selectors.rgb_b, selectors.rgb_c, selectors.rgb_d, &result.b) ||
        !resolve_combine_alpha_input(selectors.alpha_a, false, &alpha_a, inputs) ||
        !resolve_combine_alpha_input(selectors.alpha_b, false, &alpha_b, inputs) ||
        !resolve_combine_alpha_input(selectors.alpha_c, true, &alpha_c, inputs) ||
        !resolve_combine_alpha_input(selectors.alpha_d, false, &alpha_d, inputs) ||
        !evaluate_combine_equation(alpha_a, alpha_b, alpha_c, alpha_d, &result.a))
        return false;
    *output = result;
    return true;
}

bool evaluate_combine_pipeline(const CombineModeState& mode, bool two_cycle,
                               const CombineInputs& inputs,
                               CombineCycleResult* output) {
    if (!output) return false;
    if (!two_cycle) return evaluate_combine_cycle(mode.cycle[1], inputs, output);

    CombineCycleResult first{};
    if (!evaluate_combine_cycle(mode.cycle[0], inputs, &first)) return false;
    CombineInputs second_inputs = inputs;
    second_inputs.combined = CombineRgba(first.r, first.g, first.b, first.a);
    return evaluate_combine_cycle(mode.cycle[1], second_inputs, output);
}

bool evaluate_combine_state(const RdpState& state, bool two_cycle,
                            const CombineInputs& dynamic_inputs,
                            CombineCycleResult* output) {
    if (!output) return false;
    CombineInputs inputs = dynamic_inputs;
    if (!load_combine_state_colors(state, &inputs)) return false;
    return evaluate_combine_pipeline(state.combine_mode, two_cycle, inputs, output);
}

bool convert_combine_result_to_blender_pixel(
        const CombineCycleResult& input, CombineRgba* output) {
    if (!output) return false;
    const CombineRgba converted(
        clamp_rdp_9bit_to_8(input.r),
        clamp_rdp_9bit_to_8(input.g),
        clamp_rdp_9bit_to_8(input.b),
        clamp_rdp_9bit_to_8(input.a));
    *output = converted;
    return true;
}

bool evaluate_rdp_pixel(const RdpState& state, bool two_cycle,
                        uint8_t coverage, const CombineInputs& dynamic_inputs,
                        RdpPixelResult* output) {
    if (!output || coverage > 8) return false;
    RdpPixelResult result{};
    result.coverage = coverage;
    result.covered = coverage != 0;
    if (result.covered) {
        if (!evaluate_combine_state(
                state, two_cycle, dynamic_inputs, &result.color))
            return false;

        if (!resolve_rdp_coverage_and_alpha_from_combiner(
                coverage, result.color.a,
                state.blender_mode.cvg_times_alpha,
                state.blender_mode.alpha_cvg_select,
                &result.coverage, &result.blender_alpha))
            return false;
    }
    *output = result;
    return true;
}

bool fetch_tile_texel_rgba16(const RdpState& state, uint8_t tile_index,
                             int32_t s_16_16, int32_t t_16_16,
                             CombineRgba* output) {
    if (!output || tile_index >= 8 || s_16_16 < 0 || t_16_16 < 0)
        return false;
    const TileState& tile = state.tiles[tile_index];
    if (tile.format != 0u || tile.size != 2u || tile.line_words == 0u)
        return false;

    const uint64_t x = static_cast<uint32_t>(s_16_16) >> 16u;
    const uint64_t y = static_cast<uint32_t>(t_16_16) >> 16u;
    const uint64_t stride = static_cast<uint64_t>(tile.line_words) * 8u;
    const uint64_t base = static_cast<uint64_t>(tile.tmem_words) * 8u;
    const uint64_t byte_x = x * 2u;
    if (byte_x + 2u > stride) return false;
    const uint64_t row = base + y * stride;
    const uint64_t lane0 = (y & 1u) ? (byte_x ^ 4u) : byte_x;
    const uint64_t lane1 = (y & 1u) ? ((byte_x + 1u) ^ 4u) : (byte_x + 1u);
    if (row + lane0 >= sizeof(state.tmem) ||
        row + lane1 >= sizeof(state.tmem))
        return false;

    const uint16_t packed = static_cast<uint16_t>(
        (static_cast<uint16_t>(state.tmem[row + lane0]) << 8u) |
        state.tmem[row + lane1]);
    const uint8_t r5 = static_cast<uint8_t>((packed >> 11u) & 31u);
    const uint8_t g5 = static_cast<uint8_t>((packed >> 6u) & 31u);
    const uint8_t b5 = static_cast<uint8_t>((packed >> 1u) & 31u);
    const uint8_t alpha = (packed & 1u) ? 255u : 0u;
    const CombineRgba texel(
        static_cast<int32_t>((r5 << 3u) | (r5 >> 2u)),
        static_cast<int32_t>((g5 << 3u) | (g5 >> 2u)),
        static_cast<int32_t>((b5 << 3u) | (b5 >> 2u)),
        static_cast<int32_t>(alpha));
    *output = texel;
    return true;
}

bool load_tile_rgba16(const CommandView& command, const uint8_t* rdram,
                      size_t rdram_size, RdpState* state) {
    if (!state || !rdram || command.opcode != 0x34u ||
        !command.words || command.word_count < 2u)
        return false;

    const uint32_t hi = command.words[0];
    const uint32_t lo = command.words[1];
    const uint8_t tile_index = static_cast<uint8_t>((lo >> 24u) & 7u);
    const TileState& tile = state->tiles[tile_index];
    const ImageState& image = state->texture_image;

    // First supported upload path: RGBA16 source into an RGBA16 tile.
    if (image.format != 0u || image.size != 2u ||
        tile.format != 0u || tile.size != 2u || image.width == 0u ||
        tile.line_words == 0u)
        return false;

    const uint32_t sl = (hi >> 12u) & 0xfffu;
    const uint32_t tl = hi & 0xfffu;
    const uint32_t sh = (lo >> 12u) & 0xfffu;
    const uint32_t th = lo & 0xfffu;
    if (sh < sl || th < tl) return false;

    const uint32_t source_x = sl >> 2u;
    const uint32_t source_y = tl >> 2u;
    const uint32_t last_x = sh >> 2u;
    const uint32_t last_y = th >> 2u;
    const uint64_t width = static_cast<uint64_t>(last_x) - source_x + 1u;
    const uint64_t height = static_cast<uint64_t>(last_y) - source_y + 1u;
    const uint64_t row_bytes = width * 2u;
    const uint64_t destination_stride = static_cast<uint64_t>(tile.line_words) * 8u;
    const uint64_t destination_base = static_cast<uint64_t>(tile.tmem_words) * 8u;

    if (last_x >= image.width || row_bytes > destination_stride ||
        destination_base >= sizeof(state->tmem))
        return false;

    // Validate every source and destination byte before changing TMEM.
    for (uint64_t y = 0; y < height; ++y) {
        const uint64_t source_row =
            static_cast<uint64_t>(image.address) +
            ((static_cast<uint64_t>(source_y) + y) * image.width + source_x) * 2u;
        const uint64_t destination_row = destination_base + y * destination_stride;
        if (source_row > rdram_size || row_bytes > rdram_size - source_row)
            return false;
        for (uint64_t x = 0; x < row_bytes; ++x) {
            const uint64_t lane = (y & 1u) ? (x ^ 4u) : x;
            if (destination_row + lane >= sizeof(state->tmem))
                return false;
        }
    }

    for (uint64_t y = 0; y < height; ++y) {
        const uint64_t source_row =
            static_cast<uint64_t>(image.address) +
            ((static_cast<uint64_t>(source_y) + y) * image.width + source_x) * 2u;
        const uint64_t destination_row = destination_base + y * destination_stride;
        for (uint64_t x = 0; x < row_bytes; ++x) {
            const uint64_t source_address = source_row + x;
            const uint64_t destination_lane = (y & 1u) ? (x ^ 4u) : x;
            // RDRAM is word-byte-swizzled on little-endian hosts; TMEM stores
            // the logical byte sequence, with odd rows swapping 32-bit halves.
            state->tmem[destination_row + destination_lane] =
                rdram[source_address ^ 3u];
        }
    }
    return true;
}

StateCommandResult apply_state_command(const CommandView& command, RdpState* state) {
    if (!state || !command.words || command.word_count < 2 || command.opcode >= 64)
        return StateCommandResult::InvalidCommand;

    const uint32_t hi = command.words[0];
    const uint32_t lo = command.words[1];
    switch (command.opcode) {
    case 0x2d: // Set Scissor
        state->scissor.xh = static_cast<uint16_t>(field(hi, 12, 0xfff));
        state->scissor.yh = static_cast<uint16_t>(field(hi, 0, 0xfff));
        state->scissor.field_enable = (lo & (1u << 25)) != 0;
        state->scissor.odd_line = (lo & (1u << 24)) != 0;
        state->scissor.xl = static_cast<uint16_t>(field(lo, 12, 0xfff));
        state->scissor.yl = static_cast<uint16_t>(field(lo, 0, 0xfff));
        break;
    case 0x2e: // Set Primitive Depth: 15-bit integer Z plus 16-bit Delta Z.
        state->primitive_z_15 = static_cast<uint16_t>((lo >> 16u) & 0x7fffu);
        state->primitive_delta_z = static_cast<uint16_t>(lo & 0xffffu);
        break;
    case 0x2f: // Preserve raw Other Modes and decode depth/blender controls.
        state->other_modes_high = hi & 0x00ffffffu;
        state->other_modes_low = lo;
        state->depth_mode.z_mode = static_cast<uint8_t>((lo >> 10u) & 3u);
        state->depth_mode.z_update_enable = (lo & (1u << 5u)) != 0;
        state->depth_mode.z_compare_enable = (lo & (1u << 4u)) != 0;
        state->depth_mode.z_source_primitive = (lo & (1u << 2u)) != 0;
        if (!decode_blender_mode(state->other_modes_high, lo, &state->blender_mode))
            return StateCommandResult::InvalidCommand;
        break;
    case 0x32: { // Set Tile Size
        const uint8_t tile = static_cast<uint8_t>(field(lo, 24, 7));
        TileBounds& b = state->tile_bounds[tile];
        b.tile = tile;
        b.sl = static_cast<uint16_t>(field(hi, 12, 0xfff));
        b.tl = static_cast<uint16_t>(field(hi, 0, 0xfff));
        b.sh = static_cast<uint16_t>(field(lo, 12, 0xfff));
        b.th = static_cast<uint16_t>(field(lo, 0, 0xfff));
        break;
    }
    case 0x35: { // Set Tile
        const uint8_t tile = static_cast<uint8_t>(field(lo, 24, 7));
        TileState& t = state->tiles[tile];
        t.format = static_cast<uint8_t>(field(hi, 21, 7));
        t.size = static_cast<uint8_t>(field(hi, 19, 3));
        t.line_words = static_cast<uint16_t>(field(hi, 9, 0x1ff));
        t.tmem_words = static_cast<uint16_t>(field(hi, 0, 0x1ff));
        t.tile = tile;
        t.palette = static_cast<uint8_t>(field(lo, 20, 15));
        t.clamp_t = (lo & (1u << 19)) != 0;
        t.mirror_t = (lo & (1u << 18)) != 0;
        t.mask_t = static_cast<uint8_t>(field(lo, 14, 15));
        t.shift_t = static_cast<uint8_t>(field(lo, 10, 15));
        t.clamp_s = (lo & (1u << 9)) != 0;
        t.mirror_s = (lo & (1u << 8)) != 0;
        t.mask_s = static_cast<uint8_t>(field(lo, 4, 15));
        t.shift_s = static_cast<uint8_t>(field(lo, 0, 15));
        break;
    }
    case 0x36: // Fill Rectangle: first word is XL/YL, second is XH/YH.
    case 0x24: // Texture Rectangle uses the same rectangle word ordering.
    case 0x25: // Texture Rectangle Flip uses the same rectangle word ordering.
        state->last_rectangle.xl = static_cast<uint16_t>(field(hi, 12, 0xfff));
        state->last_rectangle.yl = static_cast<uint16_t>(field(hi, 0, 0xfff));
        state->last_rectangle.xh = static_cast<uint16_t>(field(lo, 12, 0xfff));
        state->last_rectangle.yh = static_cast<uint16_t>(field(lo, 0, 0xfff));
        break;
    case 0x37: state->fill_color = lo; break;
    case 0x38: state->fog_color = lo; break;
    case 0x39: state->blend_color = lo; break;
    case 0x3a: state->primitive_color = lo; break;
    case 0x3b: state->environment_color = lo; break;
    case 0x3c:
        state->combine_high = hi & 0x00ffffffu;
        state->combine_low = lo;
        if (!decode_combine_mode(state->combine_high, state->combine_low,
                                 &state->combine_mode))
            return StateCommandResult::InvalidCommand;
        break;
    case 0x3d: // Set Texture Image
        state->texture_image.format = static_cast<uint8_t>(field(hi, 21, 7));
        state->texture_image.size = static_cast<uint8_t>(field(hi, 19, 3));
        state->texture_image.width = static_cast<uint16_t>(field(hi, 0, 0x3ff) + 1u);
        state->texture_image.address = lo & 0x03ffffffu;
        break;
    case 0x3e: state->depth_address = lo & 0x03ffffffu; break;
    case 0x3f: // Set Color Image
        state->color_image.format = static_cast<uint8_t>(field(hi, 21, 7));
        state->color_image.size = static_cast<uint8_t>(field(hi, 19, 3));
        state->color_image.width = static_cast<uint16_t>(field(hi, 0, 0x3ff) + 1u);
        state->color_image.address = lo & 0x03ffffffu;
        break;
    default:
        return StateCommandResult::Unsupported;
    }
    ++state->commands_applied;
    return StateCommandResult::Applied;
}

} } // namespace n64vk::rdp
