#include "n64_renderer/rdp_command_stream.h"
#include "n64_renderer/rdp_dma_reader.h"
#include "n64_renderer/rdp_dma_pipeline.h"
#include "n64_renderer/rdp_state.h"
#include "n64_renderer/rdp_framebuffer.h"
#include "n64_renderer/rdp_triangle.h"
#include "n64_renderer/rdp_depth.h"

#include <cassert>
#include <cstdint>
#include <vector>

using namespace n64vk::rdp;

namespace {
struct DecodeCapture {
    size_t calls = 0;
    size_t last_words = 0;
    uint8_t last_opcode = 0;
    bool keep_going = true;
};

bool capture(const CommandView& command, void* user) {
    auto& state = *static_cast<DecodeCapture*>(user);
    ++state.calls;
    state.last_words = command.word_count;
    state.last_opcode = command.opcode;
    return state.keep_going;
}



void test_blender_cycle_resolves_final_combiner_pixel() {
    CombineCycleResult combined{};
    combined.r = -5; combined.g = 96; combined.b = 270; combined.a = 180;
    RdpBlenderInputs other{};
    other.memory = CombineRgba(20, 30, 40, 0);
    other.fog_register = CombineRgba(0, 0, 0, 90);
    other.shade = CombineRgba(0, 0, 0, 70);
    other.memory_alpha = 128;
    BlenderCycleSelectors selectors{};
    selectors.p = 0; selectors.m = 1; selectors.a = 0; selectors.b = 0;
    RdpBlenderCycleInputs output{};
    assert(resolve_rdp_blender_cycle_from_combiner(
        selectors, 0, combined, other, &output));
    assert(output.p.r == 0 && output.p.g == 96 && output.p.b == 255);
    assert(output.a == 180 && output.b == 75);

    // RDP clamp wraps through signed 9-bit space before saturating to 8 bits.
    const CombineCycleResult edge_values{-129, -128, 383, 384};
    CombineRgba edge_pixel{};
    assert(convert_combine_result_to_blender_pixel(edge_values, &edge_pixel));
    assert(edge_pixel.r == 255 && edge_pixel.g == 0 &&
           edge_pixel.b == 255 && edge_pixel.a == 0);
    assert(output.m.r == 20 && output.m.g == 30 && output.m.b == 40);
    output.p.r = 77;
    other.memory_alpha = 300;
    assert(!resolve_rdp_blender_cycle_from_combiner(
        selectors, 0, combined, other, &output));
    assert(output.p.r == 77);
    assert(!resolve_rdp_blender_cycle_from_combiner(
        selectors, 0, combined, other, nullptr));
}

void test_rdp_blender_selector_resolution() {
    RdpBlenderInputs inputs{};
    inputs.pixel = CombineRgba(10, 11, 12, 64);
    inputs.cycle0_blended = CombineRgba(20, 21, 22, 0);
    inputs.memory = CombineRgba(30, 31, 32, 0);
    inputs.blend_register = CombineRgba(40, 41, 42, 0);
    inputs.fog_register = CombineRgba(50, 51, 52, 80);
    inputs.shade = CombineRgba(60, 61, 62, 96);
    inputs.memory_alpha = 128;

    RdpBlenderCycleInputs result{};
    BlenderCycleSelectors selectors{};
    selectors.p = 0; selectors.m = 1; selectors.a = 0; selectors.b = 0;
    assert(resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, &result));
    assert(result.p.r == 10 && result.p.g == 11 && result.p.b == 12);
    assert(result.m.r == 30 && result.m.g == 31 && result.m.b == 32);
    assert(result.a == 64 && result.b == 191);

    selectors.p = 2; selectors.m = 3; selectors.a = 1; selectors.b = 1;
    assert(resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, &result));
    assert(result.p.r == 40 && result.m.r == 50);
    assert(result.a == 80 && result.b == 128);

    selectors.p = 3; selectors.m = 2; selectors.a = 2; selectors.b = 2;
    assert(resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, &result));
    assert(result.p.r == 50 && result.m.r == 40);
    assert(result.a == 96 && result.b == 255);

    selectors.a = 3; selectors.b = 3;
    assert(resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, &result));
    assert(result.a == 0 && result.b == 0);

    // Selector zero switches from combiner pixel to cycle-0 blender result.
    selectors.p = 0; selectors.m = 0;
    assert(resolve_rdp_blender_cycle_inputs(selectors, 1, inputs, &result));
    assert(result.p.r == 20 && result.m.b == 22);
    assert(!resolve_rdp_blender_cycle_inputs(selectors, 2, inputs, &result));
    assert(!resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, nullptr));
    inputs.memory_alpha = 256;
    assert(!resolve_rdp_blender_cycle_inputs(selectors, 0, inputs, &result));
}

void test_rdp_blender_uses_resolved_pixel_alpha() {
    RdpPixelResult pixel{};
    pixel.color = CombineCycleResult{20, 40, 60, 200};
    pixel.coverage = 3u;
    pixel.blender_alpha = 96u;
    pixel.covered = true;

    RdpBlenderInputs other_inputs{};
    BlenderCycleSelectors selectors{};
    RdpBlenderCycleInputs output{};
    assert(resolve_rdp_blender_cycle_from_pixel(
        selectors, 0u, pixel, other_inputs, &output));
    assert(output.p.r == 20 && output.p.g == 40 && output.p.b == 60);
    assert(output.a == 96);
}

void test_rdp_coverage_destination_modes() {
    uint8_t output = 0xffu;
    for (uint8_t memory = 0u; memory < 8u; ++memory) {
        for (uint8_t pixel = 0u; pixel <= 15u; ++pixel) {
            const uint32_t sum = static_cast<uint32_t>(memory) + pixel;
            for (uint8_t blend = 0u; blend < 2u; ++blend) {
                const bool blend_enable = blend != 0u;
                assert(resolve_rdp_coverage_destination(
                    0u, memory, pixel, blend_enable, &output));
                const uint8_t expected_clamp = blend_enable
                    ? static_cast<uint8_t>(sum > 7u ? 7u : sum)
                    : static_cast<uint8_t>((pixel - 1u) & 7u);
                assert(output == expected_clamp);
                assert(resolve_rdp_coverage_destination(
                    1u, memory, pixel, blend_enable, &output));
                assert(output == (sum & 7u));
                assert(resolve_rdp_coverage_destination(
                    2u, memory, pixel, blend_enable, &output));
                assert(output == 7u);
                assert(resolve_rdp_coverage_destination(
                    3u, memory, pixel, blend_enable, &output));
                assert(output == memory);
            }
        }
    }

    output = 5u;
    assert(!resolve_rdp_coverage_destination(4u, 3u, 2u, true, &output));
    assert(output == 5u);
    assert(!resolve_rdp_coverage_destination(0u, 8u, 2u, true, &output));
    assert(output == 5u);
    assert(!resolve_rdp_coverage_destination(0u, 3u, 16u, true, &output));
    assert(output == 5u);
    assert(!resolve_rdp_coverage_destination(0u, 3u, 2u, true, nullptr));
}

void test_rdp_coverage_and_alpha_resolution() {
    // Exhaust every rasterizer coverage value, 9-bit full-scale alpha value,
    // and combination of the two SetOtherModes flags.
    for (uint8_t coverage = 0u; coverage <= 8u; ++coverage) {
        for (uint16_t alpha = 0u; alpha <= 256u; ++alpha) {
            for (uint8_t flags = 0u; flags < 4u; ++flags) {
                const bool cvg_times_alpha = (flags & 1u) != 0u;
                const bool alpha_cvg_select = (flags & 2u) != 0u;
                const uint32_t product =
                    (static_cast<uint32_t>(alpha) * coverage + 4u) >> 3u;
                const uint8_t expected_coverage = cvg_times_alpha
                    ? static_cast<uint8_t>((product >> 5u) & 0x0fu)
                    : coverage;
                uint32_t expected_alpha = alpha;
                if (alpha_cvg_select) {
                    expected_alpha = cvg_times_alpha
                        ? product
                        : (static_cast<uint32_t>(expected_coverage) << 5u);
                }
                if (expected_alpha > 255u) expected_alpha = 255u;

                uint8_t output_coverage = 0xffu;
                uint8_t output_alpha = 0xffu;
                assert(resolve_rdp_coverage_and_alpha(
                    coverage, alpha, cvg_times_alpha, alpha_cvg_select,
                    &output_coverage, &output_alpha));
                assert(output_coverage == expected_coverage);
                assert(output_alpha == expected_alpha);
            }
        }
    }

    // Exhaust all 9-bit combiner outputs through the RDP clamp lookup,
    // including the wrapped-negative range and the special full-alpha marker.
    for (int32_t raw_alpha = 0; raw_alpha < 512; ++raw_alpha) {
        uint16_t expanded_alpha = 0u;
        switch ((static_cast<uint32_t>(raw_alpha) >> 7u) & 3u) {
        case 0u:
        case 1u:
            expanded_alpha = static_cast<uint16_t>(raw_alpha & 0xff);
            break;
        case 2u:
            expanded_alpha = 255u;
            break;
        case 3u:
            expanded_alpha = 0u;
            break;
        }
        if (expanded_alpha == 255u) expanded_alpha = 256u;

        for (uint8_t input_coverage = 0u; input_coverage <= 8u; ++input_coverage) {
            for (uint8_t flags = 0u; flags < 4u; ++flags) {
                const bool cvg_times_alpha = (flags & 1u) != 0u;
                const bool alpha_cvg_select = (flags & 2u) != 0u;
                const uint32_t product =
                    (static_cast<uint32_t>(expanded_alpha) * input_coverage + 4u) >> 3u;
                const uint8_t expected_coverage = cvg_times_alpha
                    ? static_cast<uint8_t>((product >> 5u) & 0x0fu)
                    : input_coverage;
                uint32_t expected_alpha = expanded_alpha;
                if (alpha_cvg_select) {
                    expected_alpha = cvg_times_alpha
                        ? product
                        : (static_cast<uint32_t>(expected_coverage) << 5u);
                }
                if (expected_alpha > 255u) expected_alpha = 255u;

                uint8_t actual_coverage = 0xffu;
                uint8_t actual_alpha = 0xffu;
                assert(resolve_rdp_coverage_and_alpha_from_combiner(
                    input_coverage, raw_alpha, cvg_times_alpha,
                    alpha_cvg_select, &actual_coverage, &actual_alpha));
                assert(actual_coverage == expected_coverage);
                assert(actual_alpha == expected_alpha);
            }
        }
    }

    // Full-scale alpha is represented as 256 before the 8-bit output clamp.
    uint8_t coverage = 0u;
    uint8_t alpha = 0u;
    assert(resolve_rdp_coverage_and_alpha(8u, 256u, true, true,
                                          &coverage, &alpha));
    assert(coverage == 8u && alpha == 255u);
    assert(resolve_rdp_coverage_and_alpha(8u, 255u, true, true,
                                          &coverage, &alpha));
    assert(coverage == 7u && alpha == 255u);

    // Invalid inputs leave both outputs unchanged; aliased outputs are rejected.
    coverage = 0xa5u;
    alpha = 0x5au;
    assert(!resolve_rdp_coverage_and_alpha(9u, 128u, true, true,
                                           &coverage, &alpha));
    assert(coverage == 0xa5u && alpha == 0x5au);
    assert(!resolve_rdp_coverage_and_alpha(8u, 257u, true, true,
                                           &coverage, &alpha));
    assert(!resolve_rdp_coverage_and_alpha_from_combiner(
        9u, 0, true, true, &coverage, &alpha));
    assert(!resolve_rdp_coverage_and_alpha_from_combiner(
        8u, 0, true, true, &coverage, &coverage));
    assert(coverage == 0xa5u && alpha == 0x5au);
    assert(!resolve_rdp_coverage_and_alpha(8u, 128u, true, true,
                                           nullptr, &alpha));
    assert(!resolve_rdp_coverage_and_alpha(8u, 128u, true, true,
                                           &coverage, nullptr));
    assert(!resolve_rdp_coverage_and_alpha(8u, 128u, true, true,
                                           &coverage, &coverage));
}

void test_rdp_blender_coverage_rules() {
    RdpBlenderCycleInputs inputs{};
    inputs.p = CombineRgba(100, 110, 120, 200);
    inputs.m = CombineRgba(20, 30, 40, 64);
    inputs.a = 128;
    inputs.b = 127;

    RdpBlenderCycleResult output{};
    assert(evaluate_rdp_blender_cycle_with_coverage_rules(
        inputs, false, false, true, true, false, &output));
    assert(output.color.r == 20 && output.color.g == 30 &&
           output.color.b == 40 && output.color.a == 200);

    // Coverage overflow disables the color-on-coverage shortcut.
    RdpBlenderCycleResult ordinary{};
    assert(evaluate_rdp_blender_cycle(inputs, false, false, &ordinary));
    assert(evaluate_rdp_blender_cycle_with_coverage_rules(
        inputs, false, false, true, true, true, &output));
    assert(output.color.r == ordinary.color.r &&
           output.color.g == ordinary.color.g &&
           output.color.b == ordinary.color.b);

    // If blending is disabled, the final cycle returns the pixel color.
    assert(evaluate_rdp_blender_cycle_with_coverage_rules(
        inputs, false, false, false, false, false, &output));
    assert(output.color.r == inputs.p.r &&
           output.color.g == inputs.p.g &&
           output.color.b == inputs.p.b);

    // Intermediate cycles ignore final-cycle coverage bypass rules.
    RdpBlenderCycleResult intermediate{};
    assert(evaluate_rdp_blender_cycle(inputs, false, true, &intermediate));
    assert(evaluate_rdp_blender_cycle_with_coverage_rules(
        inputs, false, true, false, true, false, &output));
    assert(output.color.r == intermediate.color.r &&
           output.color.g == intermediate.color.g &&
           output.color.b == intermediate.color.b);
}

void test_rdp_blender_pixel_pipeline() {
    RdpPixelResult pixel{};
    pixel.color = CombineCycleResult{100, 110, 120, 200};
    pixel.coverage = 4u;
    pixel.blender_alpha = 200u;
    pixel.framebuffer_coverage = 6u;
    pixel.covered = true;
    pixel.blend_enable = true;
    pixel.coverage_wrap = false;

    RdpBlenderInputs other{};
    other.memory = CombineRgba(20, 30, 40, 0);
    other.memory_alpha = 160;
    BlenderCycleSelectors selectors{};
    selectors.p = 0u;
    selectors.m = 1u;
    selectors.a = 0u;
    selectors.b = 1u;

    RdpBlenderCycleResult output{};
    assert(evaluate_rdp_blender_pixel(
        selectors, 0u, pixel, other, false, false, true, &output));
    // color_on_cvg bypasses blending and chooses the framebuffer memory RGB.
    assert(output.color.r == 20 && output.color.g == 30 &&
           output.color.b == 40);
    assert(output.color.a == 200);

    // Coverage wrap disables the color_on_cvg shortcut and enters the blender.
    pixel.coverage_wrap = true;
    RdpBlenderCycleResult ordinary{};
    RdpBlenderCycleInputs ordinary_inputs{};
    assert(resolve_rdp_blender_cycle_from_pixel(
        selectors, 0u, pixel, other, &ordinary_inputs));
    assert(evaluate_rdp_blender_cycle(
        ordinary_inputs, false, false, &ordinary, true));
    assert(evaluate_rdp_blender_pixel(
        selectors, 0u, pixel, other, false, false, true, &output));
    assert(output.color.r == ordinary.color.r &&
           output.color.g == ordinary.color.g &&
           output.color.b == ordinary.color.b);

    // A final cycle with blend_enable disabled returns the combiner pixel.
    pixel.coverage_wrap = false;
    pixel.blend_enable = false;
    assert(evaluate_rdp_blender_pixel(
        selectors, 0u, pixel, other, false, false, false, &output));
    assert(output.color.r == 100 && output.color.g == 110 &&
           output.color.b == 120 && output.color.a == 200);

    // An intermediate cycle does not use the final-cycle coverage bypass.
    RdpBlenderCycleResult intermediate{};
    assert(evaluate_rdp_blender_pixel(
        selectors, 0u, pixel, other, false, true, true, &output));
    assert(evaluate_rdp_blender_cycle(
        ordinary_inputs, false, true, &intermediate, true));
    assert(output.color.r == intermediate.color.r &&
           output.color.g == intermediate.color.g &&
           output.color.b == intermediate.color.b);

    pixel.covered = false;
    output.color.r = 77;
    assert(!evaluate_rdp_blender_pixel(
        selectors, 0u, pixel, other, false, false, false, &output));
    assert(output.color.r == 77);
}

void test_rdp_blender_two_cycle_pipeline() {
    RdpPixelResult pixel{};
    pixel.color = CombineCycleResult{100, 120, 140, 200};
    pixel.coverage = 5u;
    pixel.blender_alpha = 180u;
    pixel.framebuffer_coverage = 5u;
    pixel.covered = true;
    pixel.blend_enable = true;
    pixel.coverage_wrap = false;

    RdpBlenderInputs other{};
    other.memory = CombineRgba(30, 60, 90, 0);
    other.blend_register = CombineRgba(200, 180, 160, 255);
    other.fog_register = CombineRgba(5, 10, 15, 255);
    other.shade = CombineRgba(40, 50, 60, 128);
    other.memory_alpha = 160;

    BlenderCycleSelectors selectors[2]{};
    selectors[0].p = 0u; // Combiner pixel RGB.
    selectors[0].m = 1u; // Framebuffer memory RGB.
    selectors[0].a = 0u; // Combiner pixel alpha.
    selectors[0].b = 1u; // Memory coverage, using previous-pixel shifts.
    selectors[1].p = 0u; // Cycle-0 Blender RGB feedback.
    selectors[1].m = 1u; // Framebuffer memory RGB.
    selectors[1].a = 0u; // Original combiner pixel alpha.
    selectors[1].b = 1u; // Framebuffer memory coverage.

    RdpBlenderShiftResult shifts{};
    shifts.previous_shift_a = 1u;
    shifts.previous_shift_b = 2u;
    shifts.shift_a = 3u;
    shifts.shift_b = 1u;

    RdpBlenderTwoCycleResult output{};
    assert(evaluate_rdp_blender_two_cycle_pixel(
        selectors, pixel, other, false, false, shifts, &output));

    RdpBlenderCycleResult expected_cycle0{};
    assert(evaluate_rdp_blender_pixel(
        selectors[0], 0u, pixel, other,
        false, true, false, &expected_cycle0,
        shifts.previous_shift_a, shifts.previous_shift_b));
    assert(output.cycle0.color.r == expected_cycle0.color.r &&
           output.cycle0.color.g == expected_cycle0.color.g &&
           output.cycle0.color.b == expected_cycle0.color.b);
    assert(output.cycle0.color.a == pixel.blender_alpha);

    RdpBlenderInputs cycle1_inputs = other;
    cycle1_inputs.cycle0_blended = expected_cycle0.color;
    RdpBlenderCycleResult expected_cycle1{};
    assert(evaluate_rdp_blender_pixel(
        selectors[1], 1u, pixel, cycle1_inputs,
        false, false, false, &expected_cycle1,
        shifts.shift_a, shifts.shift_b));
    assert(output.cycle1.color.r == expected_cycle1.color.r &&
           output.cycle1.color.g == expected_cycle1.color.g &&
           output.cycle1.color.b == expected_cycle1.color.b);
    assert(output.cycle1.color.a == pixel.blender_alpha);

    // P alpha is the original pixel alpha even when P's RGB source is memory.
    RdpBlenderCycleInputs selector_inputs{};
    BlenderCycleSelectors memory_p = selectors[0];
    memory_p.p = 1u;
    RdpBlenderInputs pixel_inputs = other;
    pixel_inputs.pixel = CombineRgba(100, 120, 140, pixel.blender_alpha);
    assert(resolve_rdp_blender_cycle_inputs(
        memory_p, 0u, pixel_inputs, &selector_inputs));
    assert(selector_inputs.p.r == other.memory.r);
    assert(selector_inputs.p.a == pixel.blender_alpha);

    // Invalid second-cycle selectors fail without changing the caller's output.
    selectors[1].p = 4u;
    output.cycle1.color.r = 77;
    assert(!evaluate_rdp_blender_two_cycle_pixel(
        selectors, pixel, other, false, false, shifts, &output));
    assert(output.cycle1.color.r == 77);
}

void test_rdp_blender_mode_row_input_preparation() {
    RdpPixelResult pixels[2]{};
    pixels[0].covered = true;
    pixels[0].coverage = 4u;
    pixels[0].framebuffer_coverage = 5u;
    pixels[0].z_address = 0x120u;
    pixels[0].pixel_delta_z = 0x1235u;
    pixels[1].covered = true;
    pixels[1].coverage = 7u;
    pixels[1].framebuffer_coverage = 3u;
    pixels[1].z_address = 0x124u;
    pixels[1].pixel_delta_z = 0x20u;

    RdpBlenderInputs sources[2]{};
    sources[0].pixel = CombineRgba(10, 20, 30, 40);
    sources[1].pixel = CombineRgba(50, 60, 70, 80);
    sources[1].memory = CombineRgba(90, 100, 110, 0);

    RdpBlenderModePixelInput prepared[2]{};
    assert(prepare_rdp_blender_mode_pixel_row(
        pixels, sources, 2u, prepared));
    assert(prepared[0].z_address == 0x120u &&
           prepared[0].pixel_delta_z == 0x1235u);
    assert(prepared[1].z_address == 0x124u &&
           prepared[1].pixel_delta_z == 0x20u);
    assert(prepared[0].blender_inputs.pixel.r == 10);
    assert(prepared[1].blender_inputs.pixel.r == 50);
    assert(prepared[1].blender_inputs.memory.r == 90);

    // Validation failure leaves the caller's prepared row untouched.
    prepared[0].z_address = 0xdeadbeefu;
    RdpPixelResult invalid[2] = {pixels[0], pixels[1]};
    invalid[1].pixel_delta_z = 0u;
    assert(!prepare_rdp_blender_mode_pixel_row(
        invalid, sources, 2u, prepared));
    assert(prepared[0].z_address == 0xdeadbeefu);
}

void test_rdp_blender_mode_row_history() {
    std::vector<uint8_t> rdram(128u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 1000u, 8u));
    assert(memory.write_z(16u, 1100u, 16u));

    RdpBlenderModeState mode{};
    mode.cycle_type = 1u;
    mode.cycle[0].p = 0u;
    mode.cycle[0].m = 1u;
    mode.cycle[0].a = 0u;
    mode.cycle[0].b = 1u; // Previous-pixel Delta-Z shifts.
    mode.cycle[1].p = 0u;
    mode.cycle[1].m = 1u;
    mode.cycle[1].a = 0u;
    mode.cycle[1].b = 1u; // Current-pixel Delta-Z shifts.

    RdpBlenderModePixelInput pixels[2]{};
    for (uint16_t x = 0; x < 2u; ++x) {
        pixels[x].pixel.color = CombineCycleResult{100 + x, 110 + x, 120 + x, 200};
        pixels[x].pixel.coverage = 4u;
        pixels[x].pixel.blender_alpha = 180u;
        pixels[x].pixel.framebuffer_coverage = 4u;
        pixels[x].pixel.covered = true;
        pixels[x].pixel.blend_enable = true;
        pixels[x].blender_inputs.memory = CombineRgba(20, 30, 40, 0);
        pixels[x].blender_inputs.memory_alpha = 160;
        pixels[x].z_address = 8u + static_cast<uint32_t>(x) * 8u;
        pixels[x].pixel_delta_z = 12u;
    }

    RdpBlenderShiftHistory history{};
    RdpBlenderPipelineResult output[2]{};
    assert(evaluate_rdp_blender_mode_row_for_pixels(
        pixels, 2u, mode, &memory, true, &history, output));
    assert(output[0].cycle_count == 2u && output[1].cycle_count == 2u);
    assert(history.previous_rawdzmem == rdp_dz_encode_4(16u));

    // Compare the row outputs with the per-pixel shifter calculations,
    // carrying the previous memory Delta-Z code from pixel zero to pixel one.
    RdpBlenderShiftResult first_shifts{};
    assert(derive_rdp_blender_shifts_for_pixel(
        &memory, 8u, 12u, true, true, true, 0u, &first_shifts));
    RdpBlenderShiftResult second_shifts{};
    assert(derive_rdp_blender_shifts_for_pixel(
        &memory, 16u, 12u, true, true, true,
        first_shifts.next_previous_rawdzmem, &second_shifts));
    assert(output[0].cycle[0].weight_a ==
           static_cast<uint8_t>(((180u >> 3u) >> first_shifts.previous_shift_a) & 0x3cu));
    assert(output[0].cycle[1].weight_a ==
           static_cast<uint8_t>(((180u >> 3u) >> first_shifts.shift_a) & 0x3cu));
    assert(output[1].cycle[0].weight_a ==
           static_cast<uint8_t>(((180u >> 3u) >> second_shifts.previous_shift_a) & 0x3cu));
    assert(output[1].cycle[1].weight_a ==
           static_cast<uint8_t>(((180u >> 3u) >> second_shifts.shift_a) & 0x3cu));

    // A later bad pixel must not commit earlier results or advance history.
    RdpBlenderPipelineResult unchanged[2]{};
    unchanged[0].cycle_count = 7u;
    unchanged[1].cycle_count = 8u;
    RdpBlenderShiftHistory unchanged_history{};
    unchanged_history.previous_rawdzmem = 3u;
    RdpBlenderModePixelInput invalid[2] = {pixels[0], pixels[1]};
    invalid[1].pixel.covered = false;
    assert(!evaluate_rdp_blender_mode_row_for_pixels(
        invalid, 2u, mode, &memory, true, &unchanged_history, unchanged));
    assert(unchanged_history.previous_rawdzmem == 3u);
    assert(unchanged[0].cycle_count == 7u && unchanged[1].cycle_count == 8u);
}

void test_rdp_blender_mode_dispatch() {
    RdpPixelResult pixel{};
    pixel.color = CombineCycleResult{90, 100, 110, 200};
    pixel.coverage = 4u;
    pixel.blender_alpha = 200u;
    pixel.framebuffer_coverage = 3u;
    pixel.covered = true;
    pixel.blend_enable = true;

    RdpBlenderInputs inputs{};
    inputs.pixel = CombineRgba(90, 100, 110, 200);
    inputs.memory = CombineRgba(15, 25, 35, 0);
    inputs.blend_register = CombineRgba(40, 50, 60, 255);
    inputs.fog_register = CombineRgba(70, 80, 90, 255);
    inputs.shade = CombineRgba(100, 110, 120, 160);
    inputs.memory_alpha = 96;

    RdpBlenderShiftResult shifts{};
    RdpBlenderModeState mode{};
    mode.cycle_type = 0u;
    mode.cycle[0].p = 0u;
    mode.cycle[0].m = 1u;
    mode.cycle[0].a = 0u;
    mode.cycle[0].b = 1u;

    RdpBlenderPipelineResult output{};
    assert(evaluate_rdp_blender_mode_pixel(
        mode, pixel, inputs, shifts, &output));
    assert(output.cycle_count == 1u);
    RdpBlenderCycleResult expected_one{};
    assert(evaluate_rdp_blender_pixel(
        mode.cycle[0], 0u, pixel, inputs, false, false, false,
        &expected_one));
    assert(output.cycle[0].color.r == expected_one.color.r &&
           output.cycle[0].color.g == expected_one.color.g &&
           output.cycle[0].color.b == expected_one.color.b);

    mode.cycle_type = 1u;
    mode.cycle[1].p = 0u;
    mode.cycle[1].m = 1u;
    mode.cycle[1].a = 0u;
    mode.cycle[1].b = 1u;
    assert(evaluate_rdp_blender_mode_pixel(
        mode, pixel, inputs, shifts, &output));
    assert(output.cycle_count == 2u);

    mode.cycle_type = 2u; // Copy mode is a separate pipeline.
    output.cycle_count = 9u;
    assert(!evaluate_rdp_blender_mode_pixel(
        mode, pixel, inputs, shifts, &output));
    assert(output.cycle_count == 9u);
    mode.cycle_type = 3u; // Fill mode is a separate pipeline.
    assert(!evaluate_rdp_blender_mode_pixel(
        mode, pixel, inputs, shifts, &output));
}

void test_rdp_blender_memory_coverage_expansion() {
    RdpBlenderInputs inputs{};
    inputs.memory_alpha = 19;
    assert(set_rdp_blender_memory_coverage(0, true, &inputs));
    assert(inputs.memory_alpha == 0);
    assert(set_rdp_blender_memory_coverage(3, true, &inputs));
    assert(inputs.memory_alpha == 96);
    assert(set_rdp_blender_memory_coverage(7, true, &inputs));
    assert(inputs.memory_alpha == 224);

    // Without image-read, the RDP treats stored coverage as full.
    assert(set_rdp_blender_memory_coverage(0, false, &inputs));
    assert(inputs.memory_alpha == 224);
    assert(!set_rdp_blender_memory_coverage(8, true, &inputs));
    assert(inputs.memory_alpha == 224);
    assert(!set_rdp_blender_memory_coverage(1, true, nullptr));
}

void test_rdp_state_registers() {
    RdpState state;
    const uint32_t texture_image[] = {
        0x3d1000ffu, 0x00200000u
    };
    const CommandView texture{0x3d, texture_image, 2};
    assert(apply_state_command(texture, &state) == StateCommandResult::Applied);
    assert(state.texture_image.size == 2);
    assert(state.texture_image.width == 256);
    assert(state.texture_image.address == 0x00200000u);

    const uint32_t depth_image[] = {0x3e000000u, 0x00300000u};
    const CommandView depth{0x3e, depth_image, 2};
    assert(apply_state_command(depth, &state) == StateCommandResult::Applied);
    assert(state.depth_address == 0x00300000u);

    const uint32_t tile_size[] = {
        0x32000000u | (2u << 12) | 3u,
        (5u << 24) | (40u << 12) | 60u
    };
    const CommandView size{0x32, tile_size, 2};
    assert(apply_state_command(size, &state) == StateCommandResult::Applied);
    assert(state.tile_bounds[5].sl == 2 && state.tile_bounds[5].tl == 3);
    assert(state.tile_bounds[5].sh == 40 && state.tile_bounds[5].th == 60);

    const uint32_t modes[] = {0x2fabcdefu, 0x12345678u};
    const CommandView other{0x2f, modes, 2};
    assert(apply_state_command(other, &state) == StateCommandResult::Applied);
    assert(state.other_modes_high == 0x00abcdefu);
    assert(state.other_modes_low == 0x12345678u);

    const uint32_t combine[] = {0x3c654321u, 0x89abcdefu};
    const CommandView comb{0x3c, combine, 2};
    assert(apply_state_command(comb, &state) == StateCommandResult::Applied);
    assert(state.combine_high == 0x00654321u);
    assert(state.combine_low == 0x89abcdefu);
    assert(state.combine_mode.cycle[0].rgb_a == ((0x00654321u >> 20) & 0x0fu));
    assert(state.combine_mode.cycle[0].rgb_b == ((0x89abcdefu >> 28) & 0x0fu));

    const uint32_t rectangle[] = {
        0x36000000u | (12u << 12) | 220u, // XL/YL: left and lower edge
        (200u << 12) | 16u                // XH/YH: right and upper edge
    };
    const CommandView rect{0x36, rectangle, 2};
    assert(apply_state_command(rect, &state) == StateCommandResult::Applied);
    assert(state.last_rectangle.xh == 200 && state.last_rectangle.yh == 16);
    assert(state.last_rectangle.xl == 12 && state.last_rectangle.yl == 220);

    const uint32_t texture_rectangle[4] = {
        0x24000000u | (20u << 12) | 200u,
        (180u << 12) | 24u,
        0u, 0u
    };
    const uint32_t flipped_rectangle[4] = {
        0x25000000u | (28u << 12) | 176u,
        (160u << 12) | 32u,
        0u, 0u
    };
    assert(apply_state_command(CommandView{0x24, texture_rectangle, 4}, &state) ==
           StateCommandResult::Applied);
    assert(state.last_rectangle.xh == 180 && state.last_rectangle.yh == 24);
    assert(state.last_rectangle.xl == 20 && state.last_rectangle.yl == 200);
    assert(apply_state_command(CommandView{0x25, flipped_rectangle, 4}, &state) ==
           StateCommandResult::Applied);
    assert(state.last_rectangle.xh == 160 && state.last_rectangle.yh == 32);
    assert(state.last_rectangle.xl == 28 && state.last_rectangle.yl == 176);
    assert(state.commands_applied == 8);
}

void test_combine_mode_decode() {
    const uint32_t high = (0xau << 20) | (0x15u << 15) | (0x5u << 12) |
                          (0x3u << 9) | (0xcu << 5) | 0x12u;
    const uint32_t low = (0x9u << 28) | (0x6u << 24) | (0x2u << 21) |
                         (0x5u << 18) | (0x3u << 15) | (0x4u << 12) |
                         (0x6u << 9) | (0x7u << 6) | (0x1u << 3) | 0x2u;
    CombineModeState decoded{};
    assert(decode_combine_mode(high, low, &decoded));

    const CombineCycleSelectors& first = decoded.cycle[0];
    assert(first.rgb_a == 0xau && first.rgb_b == 0x9u);
    assert(first.rgb_c == 0x15u && first.rgb_d == 0x3u);
    assert(first.alpha_a == 0x5u && first.alpha_b == 0x4u);
    assert(first.alpha_c == 0x3u && first.alpha_d == 0x6u);

    const CombineCycleSelectors& second = decoded.cycle[1];
    assert(second.rgb_a == 0xcu && second.rgb_b == 0x6u);
    assert(second.rgb_c == 0x12u && second.rgb_d == 0x7u);
    assert(second.alpha_a == 0x2u && second.alpha_b == 0x1u);
    assert(second.alpha_c == 0x5u && second.alpha_d == 0x2u);
    assert(!decode_combine_mode(high, low, nullptr));
}

void test_combine_equation() {
    int32_t result = 0;
    // (A-B)*C with 8-bit fractional precision, then add expanded D.
    assert(evaluate_combine_equation(200, 40, 128, 16, &result));
    assert(result == 96);

    // C is a signed 9-bit multiplier; 0x100 represents -1.0.
    assert(evaluate_combine_equation(20, 100, 256, 0, &result));
    assert(result == 80);

    // A/B/D use asymmetric expansion; negative C and D remain unclamped.
    assert(evaluate_combine_equation(511, 0, 256, 511, &result));
    assert(result == 0);
    assert(evaluate_combine_equation(384, 0, 256, 0, &result));
    assert(result == 128);
    assert(!evaluate_combine_equation(0, 0, 0, 0, nullptr));
}


void test_combine_input_resolution() {
    CombineInputs inputs{};
    inputs.combined = CombineRgba{10, 11, 12, 13};
    inputs.texel0 = CombineRgba{20, 21, 22, 23};
    inputs.texel1 = CombineRgba{30, 31, 32, 33};
    inputs.primitive = CombineRgba{40, 41, 42, 43};
    inputs.shade = CombineRgba{50, 51, 52, 53};
    inputs.environment = CombineRgba{60, 61, 62, 63};
    inputs.center = CombineRgba{70, 71, 72, 0};
    inputs.scale = CombineRgba{80, 81, 82, 0};
    inputs.k4 = 90;
    inputs.k5 = 100;
    inputs.noise = 110;
    inputs.lod_fraction = 120;
    inputs.primitive_lod_fraction = 130;

    int32_t value = 0;
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::A, 1, 0, &value, inputs) && value == 20);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::A, 6, 0, &value, inputs) && value == 256);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::A, 7, 0, &value, inputs) && value == 110);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::B, 6, 1, &value, inputs) && value == 71);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::B, 7, 0, &value, inputs) && value == 90);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::C, 6, 2, &value, inputs) && value == 82);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::C, 7, 0, &value, inputs) && value == 13);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::C, 15, 0, &value, inputs) && value == 100);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::D, 6, 0, &value, inputs) && value == 256);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::D, 7, 0, &value, inputs) && value == 0);
    assert(resolve_combine_rgb_input(CombineRgbCoefficient::A, 15, 0, &value, inputs) && value == 0);
    assert(!resolve_combine_rgb_input(CombineRgbCoefficient::A, 0, 3, &value, inputs));
    assert(!resolve_combine_rgb_input(CombineRgbCoefficient::A, 0, 0, nullptr, inputs));

    assert(resolve_combine_alpha_input(0, false, &value, inputs) && value == 13);
    assert(resolve_combine_alpha_input(6, false, &value, inputs) && value == 256);
    assert(resolve_combine_alpha_input(7, false, &value, inputs) && value == 0);
    assert(resolve_combine_alpha_input(0, true, &value, inputs) && value == 120);
    assert(resolve_combine_alpha_input(7, true, &value, inputs) && value == 130);
    assert(!resolve_combine_alpha_input(0, false, nullptr, inputs));
}


void test_combine_state_color_inputs() {
    RdpState state{};
    CombineInputs inputs{};
    inputs.texel0 = CombineRgba(1, 2, 3, 4);
    const uint32_t primitive[] = {0x3a000000u, 0x12345678u};
    const uint32_t environment[] = {0x3b000000u, 0x90abcdefu};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) == StateCommandResult::Applied);
    assert(apply_state_command(CommandView{0x3b, environment, 2}, &state) == StateCommandResult::Applied);
    assert(load_combine_state_colors(state, &inputs));
    assert(inputs.primitive.r == 0x12 && inputs.primitive.g == 0x34);
    assert(inputs.primitive.b == 0x56 && inputs.primitive.a == 0x78);
    assert(inputs.environment.r == 0x90 && inputs.environment.g == 0xab);
    assert(inputs.environment.b == 0xcd && inputs.environment.a == 0xef);
    assert(inputs.texel0.r == 1 && inputs.texel0.a == 4);
    assert(!load_combine_state_colors(state, nullptr));
}

void test_rdp_pixel_evaluation() {
    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x20406080u};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) == StateCommandResult::Applied);
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 3; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 3; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;
    CombineInputs inputs{};
    inputs.scale = CombineRgba(255, 255, 255, 0);
    inputs.lod_fraction = 255;

    RdpPixelResult pixel{};
    assert(evaluate_rdp_pixel(state, false, 5, inputs, &pixel));
    assert(pixel.covered && pixel.coverage == 5);
    assert(pixel.blender_alpha == 0x80);
    assert(pixel.color.r == 0x20 && pixel.color.g == 0x40);
    assert(pixel.color.b == 0x60 && pixel.color.a == 0x80);

    state.blender_mode.cvg_times_alpha = true;
    state.blender_mode.alpha_cvg_select = true;
    assert(evaluate_rdp_pixel(state, false, 5, inputs, &pixel));
    assert(pixel.covered && pixel.coverage == 2u);
    assert(pixel.blender_alpha == 80u);
    assert(pixel.color.a == 0x80); // Raw combiner result remains preserved.

    state.blender_mode.cvg_times_alpha = false;
    assert(evaluate_rdp_pixel(state, false, 5, inputs, &pixel));
    assert(pixel.coverage == 5u && pixel.blender_alpha == 160u);

    assert(evaluate_rdp_pixel(state, false, 0, inputs, &pixel));
    assert(!pixel.covered && pixel.coverage == 0);
    assert(!evaluate_rdp_pixel(state, false, 9, inputs, &pixel));
    assert(!evaluate_rdp_pixel(state, false, 1, inputs, nullptr));
}

void test_combine_state_evaluation() {
    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x12345678u};
    const uint32_t environment[] = {0x3b000000u, 0x90abcdefu};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) == StateCommandResult::Applied);
    assert(apply_state_command(CommandView{0x3b, environment, 2}, &state) == StateCommandResult::Applied);

    // One-cycle selectors: primitive RGB/alpha multiplied by unity.
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 3; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 3; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;
    CombineInputs dynamic_inputs{};
    dynamic_inputs.scale = CombineRgba(255, 255, 255, 0);
    dynamic_inputs.lod_fraction = 255;

    CombineCycleResult result{};
    assert(evaluate_combine_state(state, false, dynamic_inputs, &result));
    assert(result.r == 0x12 && result.g == 0x34);
    assert(result.b == 0x56 && result.a == 0x78);
    assert(!evaluate_combine_state(state, false, dynamic_inputs, nullptr));
}

void test_combine_cycle_pipeline() {
    CombineModeState mode{};
    CombineInputs inputs{};
    // Cycle 0: (texel0 - zero) * shade + zero.
    mode.cycle[0].rgb_a = 1;
    mode.cycle[0].rgb_b = 8; // Reserved B selector resolves to zero.
    mode.cycle[0].rgb_c = 4;
    mode.cycle[0].rgb_d = 7; // D zero.
    mode.cycle[0].alpha_a = 1;
    mode.cycle[0].alpha_b = 7;
    mode.cycle[0].alpha_c = 5;
    mode.cycle[0].alpha_d = 7;
    inputs.texel0 = CombineRgba(100, 80, 60, 200);
    inputs.shade = CombineRgba(128, 128, 128, 128);
    inputs.scale = CombineRgba(255, 255, 255, 0);
    inputs.environment.a = 255;

    // Cycle 1 uses Combined as A and a zero D/B; C=one.
    mode.cycle[1].rgb_a = 0;
    mode.cycle[1].rgb_b = 8;
    mode.cycle[1].rgb_c = 6;
    mode.cycle[1].rgb_d = 7;
    mode.cycle[1].alpha_a = 0;
    mode.cycle[1].alpha_b = 7;
    mode.cycle[1].alpha_c = 6;
    mode.cycle[1].alpha_d = 7;

    CombineCycleResult first{};
    assert(evaluate_combine_cycle(mode.cycle[0], inputs, &first));
    assert(first.r == 50 && first.g == 40 && first.b == 30 && first.a == 100);

    CombineCycleResult second{};
    assert(evaluate_combine_pipeline(mode, true, inputs, &second));
    assert(second.r == 50 && second.g == 40 && second.b == 30 && second.a == 100);

    // One-cycle mode must ignore cycle 0 and execute cycle 1 directly.
    CombineCycleResult one_cycle{};
    assert(evaluate_combine_pipeline(mode, false, inputs, &one_cycle));
    assert(one_cycle.r == 0 && one_cycle.g == 0 && one_cycle.b == 0);
    assert(!evaluate_combine_pipeline(mode, true, inputs, nullptr));
}

void test_rdp_state_decoder() {
    RdpState state;
    const uint32_t color_image[] = {
        0xFF10013Fu, 0x00123456u
    };
    const CommandView ci{0x3f, color_image, 2};
    assert(apply_state_command(ci, &state) == StateCommandResult::Applied);
    assert(state.color_image.format == 0);
    assert(state.color_image.size == 2);
    assert(state.color_image.width == 320);
    assert(state.color_image.address == 0x00123456u);

    const uint32_t scissor[] = {0x2D000000u | (4u << 12) | 8u,
                                (320u * 4u << 12) | (240u * 4u)};
    const CommandView sc{0x2d, scissor, 2};
    assert(apply_state_command(sc, &state) == StateCommandResult::Applied);
    assert(state.scissor.xh == 4 && state.scissor.yh == 8);
    assert(state.scissor.xl == 1280 && state.scissor.yl == 960);

    const uint32_t tile[] = {
        0x35000000u | (3u << 19) | (8u << 9) | 12u,
        (2u << 24) | (1u << 20) | (1u << 19) | (1u << 18) | (4u << 14) |
        (2u << 10) | (1u << 9) | (1u << 8) | (3u << 4) | 1u
    };
    const CommandView st{0x35, tile, 2};
    assert(apply_state_command(st, &state) == StateCommandResult::Applied);
    assert(state.tiles[2].size == 3 && state.tiles[2].line_words == 8);
    assert(state.tiles[2].tmem_words == 12 && state.tiles[2].palette == 1);
    assert(state.tiles[2].clamp_t && state.tiles[2].mirror_t);
    assert(state.tiles[2].mask_t == 4 && state.tiles[2].shift_t == 2);
    assert(state.tiles[2].clamp_s && state.tiles[2].mirror_s);
    assert(state.tiles[2].mask_s == 3 && state.tiles[2].shift_s == 1);

    const uint32_t fill[] = {0x37000000u, 0xF81F07C1u};
    const CommandView fc{0x37, fill, 2};
    assert(apply_state_command(fc, &state) == StateCommandResult::Applied);
    assert(state.fill_color == 0xF81F07C1u);
    assert(state.commands_applied == 4);
}

void test_triangle_packet_sections() {
    for (uint8_t opcode = 0x08; opcode <= 0x0f; ++opcode) {
        const size_t words = command_word_count(opcode);
        std::vector<uint32_t> packet(words, 0);
        packet[0] = static_cast<uint32_t>(opcode) << 24u;
        const CommandView command{opcode, packet.data(), packet.size()};
        TriangleCommandView triangle;
        assert(decode_triangle_command(command, &triangle));
        assert(triangle.edge_words == packet.data());
        assert(triangle.edge_word_count == 8);
        assert(triangle.shade == ((opcode & 0x04u) != 0));
        assert(triangle.texture == ((opcode & 0x02u) != 0));
        assert(triangle.depth == ((opcode & 0x01u) != 0));
        assert(triangle.shade_word_count == (triangle.shade ? 16u : 0u));
        assert(triangle.texture_word_count == (triangle.texture ? 16u : 0u));
        assert(triangle.depth_word_count == (triangle.depth ? 4u : 0u));
        if (triangle.shade) {
            assert(triangle.shade_words != nullptr);
            for (size_t i = 0; i < 16; ++i)
                packet[8 + i] = static_cast<uint32_t>(0x10000u + i);
            TriangleShadeCoefficients shade{};
            assert(decode_triangle_shade_coefficients(triangle, &shade));
            assert(shade.rgba[0] == 0x00010001);
            assert(shade.rgba[1] == 0x00000004);
            assert(shade.rgba[2] == 0x00010001);
            assert(shade.rgba[3] == 0x00010005);
            assert(shade.drdx[0] == 0x00010001);
            assert(shade.drde[2] == 0x00010001);
            assert(shade.drdy[3] == 0x000b000f);
        }
        if (triangle.texture) assert(triangle.texture_words != nullptr);
        if (triangle.depth) assert(triangle.depth_words != nullptr);
    }

    const uint32_t invalid_packet[8] = {};
    TriangleCommandView invalid;
    assert(!decode_triangle_command(CommandView{0x08, invalid_packet, 7}, &invalid));
    assert(!decode_triangle_command(CommandView{0x07, invalid_packet, 8}, &invalid));
    assert(!decode_triangle_command(CommandView{0x08, nullptr, 8}, &invalid));
}

void test_triangle_attribute_interpolation_16_16() {
    int32_t value = 0;
    // Base + 2 horizontal pixel steps + 3 major-edge scanline steps.
    assert(interpolate_triangle_attribute_16_16(
        0x00010000, 0x00002000, 0x00004000, 2, 3, &value));
    assert(value == 0x00020000);

    // Negative gradients and negative offsets retain signed arithmetic.
    assert(interpolate_triangle_attribute_16_16(
        0x00010000, -0x00001000, 0x00002000, 4, -1, &value));
    assert(value == 0x0000a000);

    // Exact endpoints are accepted; values outside signed 16.16 are rejected.
    assert(interpolate_triangle_attribute_16_16(
        INT32_MAX, 0, 0, 0, 0, &value));
    assert(value == INT32_MAX);
    assert(!interpolate_triangle_attribute_16_16(
        INT32_MAX, 1, 0, 1, 0, &value));
    assert(!interpolate_triangle_attribute_16_16(
        INT32_MIN, -1, 0, 1, 0, &value));
    assert(!interpolate_triangle_attribute_16_16(
        0, INT32_MAX, 0, INT32_MAX, 0, &value));
    assert(!interpolate_triangle_attribute_16_16(
        0, 0, 0, 0, 0, nullptr));
}

void test_triangle_shade_to_rgba8_conversion() {
    const int32_t input[4] = {
        0x00ff8000, 0x00008000, -0x00010000, 0x01000000
    };
    uint8_t output[4] = {9, 9, 9, 9};
    assert(convert_triangle_shade_to_rgba8(input, output));
    assert(output[0] == 255 && output[1] == 0 &&
           output[2] == 0 && output[3] == 255);
    assert(!convert_triangle_shade_to_rgba8(nullptr, output));
    assert(!convert_triangle_shade_to_rgba8(input, nullptr));
}

void test_triangle_shade_interpolation_16_16() {
    TriangleShadeCoefficients coefficients{};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = (channel + 1) * 0x00010000;
        coefficients.drdx[channel] = 0x00001000;
        coefficients.drde[channel] = -0x00000800;
    }
    int32_t rgba[4] = {-1, -1, -1, -1};
    assert(interpolate_triangle_shade_16_16(coefficients, 4, 2, rgba));
    // 4 * 0x1000 horizontal contribution plus 2 * -0x0800
    // edge contribution yields a net +0x3000 per channel.
    assert(rgba[0] == 0x00013000);
    assert(rgba[1] == 0x00023000);
    assert(rgba[2] == 0x00033000);
    assert(rgba[3] == 0x00043000);

    // A failed channel must not partially overwrite the caller's output.
    coefficients.rgba[2] = INT32_MAX;
    coefficients.drdx[2] = 1;
    rgba[0] = 11; rgba[1] = 22; rgba[2] = 33; rgba[3] = 44;
    assert(!interpolate_triangle_shade_16_16(coefficients, 1, 0, rgba));
    assert(rgba[0] == 11 && rgba[1] == 22 &&
           rgba[2] == 33 && rgba[3] == 44);
    assert(!interpolate_triangle_shade_16_16(coefficients, 0, 0, nullptr));
}

void test_triangle_shade_xy_interpolation_16_16() {
    TriangleShadeCoefficients coefficients{};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = (channel + 1) * 0x00010000;
        coefficients.drdx[channel] = 0x00001000;
        coefficients.drdy[channel] = -0x00000400;
    }
    int32_t rgba[4] = {-1, -1, -1, -1};
    assert(interpolate_triangle_shade_xy_16_16(coefficients, 4, 3, rgba));
    // 4 * 0x1000 horizontal contribution plus 3 * -0x0400
    // vertical contribution yields a net +0x3400 per channel.
    assert(rgba[0] == 0x00013400);
    assert(rgba[1] == 0x00023400);
    assert(rgba[2] == 0x00033400);
    assert(rgba[3] == 0x00043400);

    // Overflow in any channel leaves all caller outputs unchanged.
    coefficients.rgba[1] = INT32_MAX;
    coefficients.drdx[1] = 1;
    rgba[0] = 10; rgba[1] = 20; rgba[2] = 30; rgba[3] = 40;
    assert(!interpolate_triangle_shade_xy_16_16(coefficients, 1, 0, rgba));
    assert(rgba[0] == 10 && rgba[1] == 20 &&
           rgba[2] == 30 && rgba[3] == 40);
    assert(!interpolate_triangle_shade_xy_16_16(coefficients, 0, 0, nullptr));
}

void test_triangle_shade_subpixel_interpolation_16_16() {
    TriangleShadeCoefficients coefficients{};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = (channel + 1) * 0x00010000;
        coefficients.drdx[channel] = 0x00010000;
        coefficients.drdy[channel] = -0x00008000;
    }
    int32_t rgba[4] = {-1, -1, -1, -1};
    assert(interpolate_triangle_shade_subpixel_16_16(
        coefficients, 0x00008000, 0x00004000, rgba));
    assert(rgba[0] == 0x00016000);
    assert(rgba[1] == 0x00026000);
    assert(rgba[2] == 0x00036000);
    assert(rgba[3] == 0x00046000);

    // Negative fractional offsets use signed division toward zero.
    assert(interpolate_triangle_shade_subpixel_16_16(
        coefficients, -0x00008000, 0x00004000, rgba));
    assert(rgba[0] == 0x00006000);

    // A failed channel cannot partially update the output array.
    coefficients.rgba[2] = INT32_MAX;
    coefficients.drdx[2] = 0x00010000;
    rgba[0] = 1; rgba[1] = 2; rgba[2] = 3; rgba[3] = 4;
    assert(!interpolate_triangle_shade_subpixel_16_16(
        coefficients, 0x00010000, 0, rgba));
    assert(rgba[0] == 1 && rgba[1] == 2 && rgba[2] == 3 && rgba[3] == 4);
    assert(!interpolate_triangle_shade_subpixel_16_16(
        coefficients, 0, 0, nullptr));
}

void test_triangle_shade_sample_major_edge_interpolation_16_16() {
    TriangleShadeCoefficients coefficients{};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = (channel + 1) * 0x00010000;
        coefficients.drdx[channel] = 0x00020000;
        coefficients.drde[channel] = 0x00001000;
        // dRdy is deliberately nonzero: normal interpolation uses dRde
        // along the major edge; dRdy belongs to coverage/LOD correction.
        coefficients.drdy[channel] = 0x00040000;
    }

    int32_t rgba[4] = {-1, -1, -1, -1};
    // Half-pixel X contributes +1.0; quarter-pixel edge travel contributes
    // +0.015625. The dRdy values must not contaminate this ordinary sample.
    assert(interpolate_triangle_shade_sample_16_16(
        coefficients, 0x00008000, 0x00004000, rgba));
    assert(rgba[0] == 0x00020400);
    assert(rgba[1] == 0x00030400);
    assert(rgba[2] == 0x00040400);
    assert(rgba[3] == 0x00050400);

    // Negative edge travel is applied using the signed dRde coefficient.
    assert(interpolate_triangle_shade_sample_16_16(
        coefficients, 0, -0x00008000, rgba));
    assert(rgba[0] == 0x0000f800);
    assert(rgba[1] == 0x0001f800);
    assert(rgba[2] == 0x0002f800);
    assert(rgba[3] == 0x0003f800);

    // Negative horizontal and vertical gradients remain signed.
    coefficients.drdx[0] = -0x00020000;
    coefficients.drde[0] = -0x00001000;
    assert(interpolate_triangle_shade_sample_16_16(
        coefficients, 0x00008000, 0x00004000, rgba));
    assert(rgba[0] == -0x00000400);

    // A failed channel leaves all caller outputs unchanged.
    coefficients.rgba[2] = INT32_MAX;
    coefficients.drdx[2] = 0x00020000;
    rgba[0] = 11; rgba[1] = 22; rgba[2] = 33; rgba[3] = 44;
    assert(!interpolate_triangle_shade_sample_16_16(
        coefficients, 0x00010000, 0, rgba));
    assert(rgba[0] == 11 && rgba[1] == 22 &&
           rgba[2] == 33 && rgba[3] == 44);
    assert(!interpolate_triangle_shade_sample_16_16(
        coefficients, 0, 0, nullptr));
}

void test_triangle_shade_inputs_per_pixel_row() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00008000;

    TriangleShadeCoefficients coefficients{};
    const int32_t base[4] = {10, 20, 30, 40};
    const int32_t dx[4] = {2, 2, 2, 2};
    const int32_t de[4] = {4, 4, 4, 4};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = base[channel] * 0x00010000;
        coefficients.drdx[channel] = dx[channel] * 0x00010000;
        coefficients.drde[channel] = de[channel] * 0x00010000;
    }

    TriangleSubscanlineSpan spans[4]{};
    spans[0].valid = true;
    spans[0].y_subscanline = 8;
    spans[0].left_subpixel = 0;
    spans[0].right_subpixel = 8;
    const int32_t sample_x[2] = {0x00028000, 0x00038000};
    CombineInputs base_inputs{};
    base_inputs.shade = CombineRgba(1, 2, 3, 4);
    base_inputs.texel0 = CombineRgba(5, 6, 7, 8);
    CombineInputs output[2]{};
    output[0].shade = CombineRgba(91, 92, 93, 94);
    output[1].shade = CombineRgba(81, 82, 83, 84);

    assert(prepare_triangle_shade_inputs_for_row(
        spans, 2, edges, coefficients, 8, sample_x, base_inputs, output));
    // At y=2 px, XH=1.5 px; first sample x=2.5 px.
    // Shade = base + 2*1px + 4*1px = base + 6.
    assert(output[0].shade.r == 16 && output[0].shade.g == 26 &&
           output[0].shade.b == 36 && output[0].shade.a == 46);
    // Uncovered pixels retain the supplied base shade and all other inputs.
    assert(output[1].shade.r == 1 && output[1].shade.g == 2 &&
           output[1].shade.b == 3 && output[1].shade.a == 4);
    assert(output[0].texel0.r == 5 && output[1].texel0.a == 8);

    // Overflow in one covered sample must leave the entire output row unchanged.
    coefficients.rgba[3] = INT32_MAX;
    coefficients.drdx[3] = 0x00010000;
    output[0].shade = CombineRgba(91, 92, 93, 94);
    output[1].shade = CombineRgba(81, 82, 83, 84);
    assert(!prepare_triangle_shade_inputs_for_row(
        spans, 2, edges, coefficients, 8, sample_x, base_inputs, output));
    assert(output[0].shade.r == 91 && output[0].shade.a == 94);
    assert(output[1].shade.r == 81 && output[1].shade.a == 84);
    assert(!prepare_triangle_shade_inputs_for_row(
        spans, 2, edges, coefficients, 8, nullptr, base_inputs, output));
}
void test_triangle_shade_xh_yh_anchor_evaluation() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;   // YH = 1.0 pixel
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;    // XH = 1.0 pixel at YH
    edges.dxhdy = 0x00008000; // major edge advances 0.5 px per row

    TriangleShadeCoefficients coefficients{};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = (channel + 1) * 0x00010000;
        coefficients.drdx[channel] = (channel + 1) * 0x00020000;
        coefficients.drde[channel] = (channel + 1) * 0x00040000;
        coefficients.drdy[channel] = 0x7fffffff; // not used by normal interpolation
    }

    int32_t rgba[4] = {-1, -1, -1, -1};
    // One row below YH: major X is 1.5 px. The sample is at 2.5 px,
    // so dx=1 px and dy=1 px from the XH/YH anchor.
    assert(evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00028000, 8, rgba));
    assert(rgba[0] == 0x00070000);
    assert(rgba[1] == 0x000e0000);
    assert(rgba[2] == 0x00150000);
    assert(rgba[3] == 0x001c0000);

    // A quarter-pixel Y advance checks the 10.2 -> 16.16 conversion and
    // the fractional major-edge X position.
    assert(evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00022000, 5, rgba));
    assert(rgba[0] == 0x00040000);
    assert(rgba[1] == 0x00080000);
    assert(rgba[2] == 0x000c0000);
    assert(rgba[3] == 0x00100000);

    // Major-edge orientation does not change the XH/YH attribute anchor.
    edges.left_major = false;
    assert(evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00028000, 8, rgba));
    assert(rgba[0] == 0x00070000);

    // YL is exclusive and invalid edge ordering is rejected atomically.
    rgba[0] = 11; rgba[1] = 22; rgba[2] = 33; rgba[3] = 44;
    assert(!evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00028000, 20, rgba));
    assert(rgba[0] == 11 && rgba[1] == 22 &&
           rgba[2] == 33 && rgba[3] == 44);
    edges.ym = 21;
    assert(!evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00028000, 8, rgba));
    assert(!evaluate_triangle_shade_at_sample_16_16(
        edges, coefficients, 0x00028000, 8, nullptr));
}

void test_triangle_shade_coefficient_decode() {
    uint32_t words[16] = {
        0x00010002u, 0x00030004u, 0x00050006u, 0x00070008u,
        0x0009000au, 0x000b000cu, 0x000d000eu, 0x000f0010u,
        0x00110012u, 0x00130014u, 0x00150016u, 0x00170018u,
        0x0019001au, 0x001b001cu, 0x001d001eu, 0x001f0020u
    };
    TriangleCommandView triangle{};
    triangle.shade = true;
    triangle.shade_words = words;
    triangle.shade_word_count = 16;

    TriangleShadeCoefficients decoded{};
    assert(decode_triangle_shade_coefficients(triangle, &decoded));
    assert(decoded.rgba[0] == 0x00010009);
    assert(decoded.rgba[1] == 0x0002000a);
    assert(decoded.rgba[2] == 0x0003000b);
    assert(decoded.rgba[3] == 0x0004000c);
    assert(decoded.drdx[0] == 0x0005000d);
    assert(decoded.drdx[1] == 0x0006000e);
    assert(decoded.drdx[2] == 0x0007000f);
    assert(decoded.drdx[3] == 0x00080010);
    assert(decoded.drde[0] == 0x00110019);
    assert(decoded.drde[1] == 0x0012001a);
    assert(decoded.drde[2] == 0x0013001b);
    assert(decoded.drde[3] == 0x0014001c);
    assert(decoded.drdy[0] == 0x0015001d);
    assert(decoded.drdy[1] == 0x0016001e);
    assert(decoded.drdy[2] == 0x0017001f);
    assert(decoded.drdy[3] == 0x00180020);

    // End-to-end coefficient decode -> caller-anchored interpolation.
    // X=1/2 px from XH and Y=1/4 px along the major edge.
    int32_t sample[4] = {};
    assert(interpolate_triangle_shade_sample_16_16(
        decoded, 0x00008000, 0x00004000, sample));
    assert(sample[0] == 0x0007c015);
    assert(sample[1] == 0x00098017);
    assert(sample[2] == 0x000b4019);
    assert(sample[3] == 0x000d001b);

    // Negative 16.16 values must retain their exact two's-complement bits.
    words[0] = 0xffff0000u;
    words[4] = 0x80000000u;
    assert(decode_triangle_shade_coefficients(triangle, &decoded));
    assert(decoded.rgba[0] == -32768);

    triangle.shade = false;
    assert(!decode_triangle_shade_coefficients(triangle, &decoded));
    triangle.shade = true;
    triangle.shade_words = nullptr;
    assert(!decode_triangle_shade_coefficients(triangle, &decoded));
    triangle.shade_words = words;
    triangle.shade_word_count = 15;
    assert(!decode_triangle_shade_coefficients(triangle, &decoded));
    assert(!decode_triangle_shade_coefficients(triangle, nullptr));
}

void test_triangle_depth_sample_interpolation_16_16() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00008000;

    TriangleDepthCoefficients depth{};
    depth.z = 0x00100000;
    depth.dzdx = 0x00020000;
    depth.dzde = 0x00040000;
    depth.dzdy = INT32_MAX; // reserved for later hardware-specific correction

    int32_t z = -1;
    // At Y=2 px, the major edge is X=1.5 px; sample X=2.5 px.
    // Z = base + 2*1 px + 4*1 px = base + 6.
    assert(evaluate_triangle_depth_at_sample_16_16(
        edges, depth, 0x00028000, 8, &z));
    assert(z == 0x00160000);

    // Quarter-pixel Y offset and half-pixel X offset.
    assert(evaluate_triangle_depth_at_sample_16_16(
        edges, depth, 0x00022000, 5, &z));
    assert(z == 0x00130000);

    depth.z = INT32_MAX;
    depth.dzdx = INT32_MAX;
    z = 12345;
    assert(!evaluate_triangle_depth_at_sample_16_16(
        edges, depth, 0x00028000, 8, &z));
    assert(z == 12345); // failure leaves output untouched

    assert(!evaluate_triangle_depth_at_sample_16_16(
        edges, depth, 0x00028000, 20, &z)); // YL is exclusive
    assert(!evaluate_triangle_depth_at_sample_16_16(
        edges, depth, 0x00028000, 8, nullptr));
}



void test_triangle_depth_test_row_integration() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
        spans[row].y_subscanline = static_cast<int16_t>(row);
    }
    TriangleEdgeSetup edges{};
    edges.yh = 0; edges.ym = 4; edges.yl = 8;
    TriangleDepthCoefficients coefficients{};
    coefficients.z = 0x00100000;
    coefficients.dzdx = 0x00040000;
    const int32_t sample_x[1] = {0};
    const uint8_t memory_coverage[1] = {0};
    RdpState state{};
    state.depth_address = 8u;
    state.color_image.width = 1u;
    state.depth_mode.z_mode = static_cast<uint8_t>(RdpZMode::Opaque);
    state.depth_mode.z_compare_enable = true;
    state.depth_mode.z_update_enable = true;

    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 200u, 8u));
    RdpZCompareResult output[1]{};
    assert(evaluate_triangle_depth_test_row(
        spans, 1, edges, coefficients, 0, sample_x, state, &memory, 0,
        memory_coverage, true, false, output));
    assert(output[0].passed && output[0].pixel_coverage == 8u);
    uint32_t stored_z = 0;
    uint16_t stored_dz = 0;
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z == 128u && stored_dz == 8u);

    state.depth_mode.z_source_primitive = true;
    state.primitive_z_15 = 100u;
    state.primitive_delta_z = 0x1235u;
    assert(memory.write_z(8u, 1000u, 8u));
    assert(evaluate_triangle_depth_test_row(
        spans, 1, edges, coefficients, 0, nullptr, state, &memory, 0,
        memory_coverage, true, false, output));
    assert(output[0].passed);
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z == 768u && stored_dz == 0x1000u);

    const uint8_t invalid_coverage[1] = {9};
    output[0].passed = true;
    assert(!evaluate_triangle_depth_test_row(
        spans, 1, edges, coefficients, 0, nullptr, state, &memory, 0,
        invalid_coverage, true, false, output));
    assert(output[0].passed);
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z == 768u && stored_dz == 0x1000u);
}

void test_triangle_corrected_z_row_integration() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
        spans[row].y_subscanline = static_cast<int16_t>(row);
    }
    TriangleEdgeSetup edges{};
    edges.yh = 0; edges.ym = 4; edges.yl = 8;
    edges.xh = 0; edges.xm = 0; edges.xl = 0;
    TriangleDepthCoefficients coefficients{};
    coefficients.z = 0x00100000;
    coefficients.dzdx = 0x00040000;
    int32_t sample_x[1] = {0};
    uint32_t output[1] = {0xdeadbeefu};
    assert(prepare_triangle_corrected_z_row(
        spans, 1, edges, coefficients, 0, sample_x, output));
    assert(output[0] == 128u);
    output[0] = 0xdeadbeefu;
    assert(!prepare_triangle_corrected_z_row(
        spans, 0, edges, coefficients, 0, sample_x, output));
    assert(output[0] == 0xdeadbeefu);
}

void test_triangle_depth_samples_per_pixel_row() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00008000;

    TriangleDepthCoefficients coefficients{};
    coefficients.z = 0x00100000;
    coefficients.dzdx = 0x00020000;
    coefficients.dzde = 0x00040000;
    coefficients.dzdy = INT32_MAX; // reserved; ordinary interpolation ignores it

    TriangleSubscanlineSpan spans[4]{};
    spans[0].valid = true;
    spans[0].y_subscanline = 8;
    spans[0].left_subpixel = 0;
    spans[0].right_subpixel = 8;
    const int32_t sample_x[2] = {0x00028000, 0x00048000};
    int32_t row[2] = {111, 222};

    assert(prepare_triangle_depth_samples_for_row(
        spans, 2, edges, coefficients, 8, sample_x, row));
    // Pixel 0 is covered: Z = base + 2*1 px + 4*1 px.
    assert(row[0] == 0x00160000);
    // Pixel 1 is uncovered and is explicitly initialized to zero.
    assert(row[1] == 0);

    // A failure in any covered sample must leave the complete output row intact.
    coefficients.z = INT32_MAX;
    coefficients.dzdx = 0x00010000;
    row[0] = 111;
    row[1] = 222;
    assert(!prepare_triangle_depth_samples_for_row(
        spans, 2, edges, coefficients, 8, sample_x, row));
    assert(row[0] == 111 && row[1] == 222);

    assert(!prepare_triangle_depth_samples_for_row(
        spans, 2, edges, coefficients, 8, nullptr, row));
    assert(!prepare_triangle_depth_samples_for_row(
        spans, 0, edges, coefficients, 8, sample_x, row));
    assert(!prepare_triangle_depth_samples_for_row(
        nullptr, 2, edges, coefficients, 8, sample_x, row));
    assert(!prepare_triangle_depth_samples_for_row(
        spans, 2, edges, coefficients, 20, sample_x, row));
}

void test_triangle_depth_coefficient_decode() {
    TriangleCommandView triangle{};
    TriangleDepthCoefficients decoded{};
    uint32_t words[4] = {
        0x00012345u, 0xffff0001u, 0x00020003u, 0x80000000u
    };

    triangle.depth = true;
    triangle.depth_words = words;
    triangle.depth_word_count = 4;
    assert(decode_triangle_depth_coefficients(triangle, &decoded));
    assert(decoded.z == 0x00012345);
    assert(decoded.dzdx == -65535);
    assert(decoded.dzde == 0x00020003);
    assert(decoded.dzdy == INT32_MIN);

    triangle.depth_word_count = 3;
    TriangleDepthCoefficients unchanged{};
    unchanged.z = 77;
    assert(!decode_triangle_depth_coefficients(triangle, &unchanged));
    assert(unchanged.z == 77);

    triangle.depth_word_count = 4;
    triangle.depth = false;
    assert(!decode_triangle_depth_coefficients(triangle, &unchanged));
    assert(unchanged.z == 77);
    assert(!decode_triangle_depth_coefficients(triangle, nullptr));
}

void test_triangle_texture_depth_decode_rejections() {
    TriangleCommandView triangle{};
    TriangleTextureCoefficients texture{};
    TriangleDepthCoefficients depth{};
    uint32_t texture_words[16] = {};
    uint32_t depth_words[4] = {};

    triangle.texture = true;
    triangle.texture_words = texture_words;
    triangle.texture_word_count = 16;
    texture_words[0] = 0x00010002u;
    texture_words[1] = 0x00030000u;
    texture_words[2] = 0x00040005u;
    texture_words[3] = 0x00060000u;
    texture_words[4] = 0x00070008u;
    texture_words[5] = 0x00090000u;
    texture_words[6] = 0x000a000bu;
    texture_words[7] = 0x000c0000u;
    texture_words[8] = 0x000d000eu;
    texture_words[9] = 0x000f0000u;
    texture_words[10] = 0x00100011u;
    texture_words[11] = 0x00120000u;
    texture_words[12] = 0x00130014u;
    texture_words[13] = 0x00150000u;
    texture_words[14] = 0x00160017u;
    texture_words[15] = 0x00180000u;
    assert(decode_triangle_texture_coefficients(triangle, &texture));
    assert(texture.stw[0] == 0x00010007);
    assert(texture.stw[1] == 0x00020008);
    assert(texture.stw[2] == 0x00030009);
    assert(texture.dstdx[0] == 0x0004000a);
    assert(texture.dstdx[1] == 0x0005000b);
    assert(texture.dstdx[2] == 0x0006000c);
    assert(texture.dstde[0] == 0x000d0013);
    assert(texture.dstde[1] == 0x000e0014);
    assert(texture.dstde[2] == 0x000f0015);
    assert(texture.dstdy[0] == 0x00100016);
    assert(texture.dstdy[1] == 0x00110017);
    assert(texture.dstdy[2] == 0x00120018);
    triangle.texture_word_count = 15;
    assert(!decode_triangle_texture_coefficients(triangle, &texture));
    assert(!decode_triangle_texture_coefficients(triangle, nullptr));

    triangle = TriangleCommandView{};
    triangle.depth = true;
    triangle.depth_words = depth_words;
    triangle.depth_word_count = 4;
    depth_words[0] = 0xfffffff0u;
    depth_words[3] = 0x20u;
    assert(decode_triangle_depth_coefficients(triangle, &depth));
    assert(depth.z == -16 && depth.dzdy == 32);
    triangle.depth_words = nullptr;
    assert(!decode_triangle_depth_coefficients(triangle, &depth));
    assert(!decode_triangle_depth_coefficients(triangle, nullptr));
}

void test_triangle_texture_sample_interpolation() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00008000;

    TriangleTextureCoefficients coefficients{};
    coefficients.stw[0] = 10 * 0x00010000;
    coefficients.stw[1] = 20 * 0x00010000;
    coefficients.stw[2] = 30 * 0x00010000;
    coefficients.dstdx[0] = 2 * 0x00010000;
    coefficients.dstdx[1] = 3 * 0x00010000;
    coefficients.dstdx[2] = 4 * 0x00010000;
    coefficients.dstde[0] = 4 * 0x00010000;
    coefficients.dstde[1] = 5 * 0x00010000;
    coefficients.dstde[2] = 6 * 0x00010000;
    // dstdy is retained for later coverage/LOD handling, not added to the
    // ordinary XH/YH-anchored interpolation path.
    coefficients.dstdy[0] = INT32_MAX;

    TriangleTextureSample sample{};
    assert(evaluate_triangle_texture_at_sample_16_16(
        edges, coefficients, 0x00028000, 8, &sample));
    // At Y=2 px the major edge is X=1.5 px. The sample is X=2.5 px,
    // so S/T/W advance by one horizontal pixel and one edge pixel.
    assert(sample.s == 16 * 0x00010000);
    assert(sample.t == 28 * 0x00010000);
    assert(sample.w == 40 * 0x00010000);

    // A quarter-pixel sample checks the conversion from 10.2 Y to 16.16.
    assert(evaluate_triangle_texture_at_sample_16_16(
        edges, coefficients, 0x00024000, 5, &sample));
    assert(sample.s == 0x000d4000); // 13.25
    assert(sample.t == 0x0018a000); // 24.625
    assert(sample.w == 0x00240000); // 36.0

    TriangleSubscanlineSpan spans[4]{};
    spans[0].valid = true;
    spans[0].y_subscanline = 8;
    spans[0].left_subpixel = 0;
    spans[0].right_subpixel = 8;
    const int32_t sample_x[2] = {0x00028000, 0x00048000};
    TriangleTextureSample row[2]{};
    row[0].s = 101; row[0].t = 102; row[0].w = 103;
    row[1].s = 201; row[1].t = 202; row[1].w = 203;
    assert(prepare_triangle_texture_samples_for_row(
        spans, 2, edges, coefficients, 8, sample_x, row));
    assert(row[0].s == 16 * 0x00010000);
    assert(row[0].t == 28 * 0x00010000);
    assert(row[0].w == 40 * 0x00010000);
    // Pixel 1 is outside this coverage span, so its sample is initialized to 0.
    assert(row[1].s == 0 && row[1].t == 0 && row[1].w == 0);

    // An overflow in any covered sample must not partially update the row.
    coefficients.stw[2] = INT32_MAX;
    coefficients.dstdx[2] = 0x00010000;
    row[0].s = 101; row[0].t = 102; row[0].w = 103;
    row[1].s = 201; row[1].t = 202; row[1].w = 203;
    assert(!prepare_triangle_texture_samples_for_row(
        spans, 2, edges, coefficients, 8, sample_x, row));
    assert(row[0].s == 101 && row[0].t == 102 && row[0].w == 103);
    assert(row[1].s == 201 && row[1].t == 202 && row[1].w == 203);
    assert(!prepare_triangle_texture_samples_for_row(
        spans, 2, edges, coefficients, 8, nullptr, row));
    assert(!evaluate_triangle_texture_at_sample_16_16(
        edges, coefficients, 0x00028000, 20, &sample));
}

void test_triangle_texture_tile_coordinate_processing() {
    RdpState state{};
    TileState& tile = state.tiles[2];
    TileBounds& bounds = state.tile_bounds[2];
    tile.shift_s = 0;
    tile.shift_t = 0;
    bounds.sl = 4;
    bounds.tl = 8;
    bounds.sh = 20;
    bounds.th = 24;

    int32_t s = -1, t = -1;
    // SetTileSize origin is 10.2 fixed point: (4,8) means (1,2) texels.
    assert(process_triangle_texture_coordinates_for_tile_16_16(
        3 * 65536, 4 * 65536, 2, state, &s, &t));
    assert(s == 2 * 65536 && t == 2 * 65536);

    tile.clamp_s = true;
    tile.clamp_t = true;
    assert(process_triangle_texture_coordinates_for_tile_16_16(
        30 * 65536, 1 * 65536, 2, state, &s, &t));
    assert(s == 4 * 65536 && t == 0);

    tile.clamp_s = false;
    tile.clamp_t = false;
    tile.mask_s = 2;
    tile.mask_t = 2;
    assert(process_triangle_texture_coordinates_for_tile_16_16(
        10 * 65536, 11 * 65536, 2, state, &s, &t));
    assert(s == 1 * 65536 && t == 1 * 65536);

    tile.mirror_s = true;
    assert(process_triangle_texture_coordinates_for_tile_16_16(
        11 * 65536, 11 * 65536, 2, state, &s, &t));
    assert(s == 2 * 65536 && t == 1 * 65536);

    const int32_t old_s = s, old_t = t;
    assert(!process_triangle_texture_coordinates_for_tile_16_16(
        0, 0, 8, state, &s, &t));
    assert(s == old_s && t == old_t);
    assert(!process_triangle_texture_coordinates_for_tile_16_16(
        0, 0, 2, state, nullptr, &t));
    assert(!process_triangle_texture_coordinates_for_tile_16_16(
        0, 0, 2, state, &s, nullptr));

    bounds.sh = 3;
    assert(!process_triangle_texture_coordinates_for_tile_16_16(
        0, 0, 2, state, &s, &t));
}

void test_triangle_texture_perspective_divide() {
    int32_t s = 111;
    int32_t t = 222;
    TriangleTextureSample sample{};
    sample.s = 2 * 0x00010000;
    sample.t = 3 * 0x00010000;
    sample.w = 2 * 0x00010000;
    assert(perspective_divide_triangle_texture_sample_16_16(sample, &s, &t));
    assert(s == 0x00010000);
    assert(t == 0x00018000);

    // Signed division truncates toward zero and supports negative W.
    sample.s = -3 * 0x00010000;
    sample.t = 1 * 0x00010000;
    sample.w = 2 * 0x00010000;
    assert(perspective_divide_triangle_texture_sample_16_16(sample, &s, &t));
    assert(s == -0x00018000);
    assert(t == 0x00008000);

    // Invalid W and overflow must leave both outputs unchanged.
    s = 111; t = 222; sample.w = 0;
    assert(!perspective_divide_triangle_texture_sample_16_16(sample, &s, &t));
    assert(s == 111 && t == 222);
    sample.w = 1;
    sample.s = INT32_MAX;
    assert(!perspective_divide_triangle_texture_sample_16_16(sample, &s, &t));
    assert(s == 111 && t == 222);
    assert(!perspective_divide_triangle_texture_sample_16_16(sample, nullptr, &t));
}

void test_triangle_edge_setup() {
    // Edge word 0: right-major flag, tile 5, signed YL=-4.
    // Edge word 1: YM=12, YH=20. Remaining words are signed 16.16 values.
    const uint32_t packet[8] = {
        (1u << 23) | (5u << 16) | 0x3ffcu,
        (12u << 16) | 20u,
        0x00018000u, 0xffffc000u,
        0x00024000u, 0x00008000u,
        0x00010000u, 0xffff8000u
    };
    TriangleCommandView triangle{};
    triangle.opcode = 0x08;
    triangle.edge_words = packet;
    triangle.edge_word_count = 8;
    TriangleEdgeSetup setup{};
    assert(decode_triangle_edge_setup(triangle, &setup));
    assert(!setup.left_major);
    assert(setup.tile == 5);
    assert(setup.yl == -4 && setup.ym == 12 && setup.yh == 20);
    assert(setup.xl == 0x00018000);
    assert(setup.dxldy == static_cast<int32_t>(0xffffc000u));
    assert(setup.xh == 0x00024000);
    assert(setup.dxhdy == 0x00008000);
    assert(setup.xm == 0x00010000);
    assert(setup.dxmdy == static_cast<int32_t>(0xffff8000u));

    TriangleEdgeSetup invalid{};
    triangle.edge_words = nullptr;
    assert(!decode_triangle_edge_setup(triangle, &invalid));
}


void test_triangle_edge_evaluation() {
    TriangleEdgeSetup edges{};
    edges.left_major = true;
    edges.yh = 0;
    edges.ym = 8;
    edges.yl = 16;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00004000;
    edges.xm = 0x00030000;
    edges.dxmdy = 0x00008000;
    edges.xl = 0x00040000;
    edges.dxldy = static_cast<int32_t>(0xffffc000u);

    TriangleSpan span{};
    assert(evaluate_triangle_edges_at_y(edges, 4, &span));
    assert(!span.lower_half);
    assert(span.left_x == 0x00014000);
    assert(span.right_x == 0x00038000);

    assert(evaluate_triangle_edges_at_y(edges, 12, &span));
    assert(span.lower_half);
    assert(span.left_x == 0x0001c000);
    assert(span.right_x == 0x0003c000);

    // A right-major triangle must place the major edge on the right.
    edges.left_major = false;
    edges.xh = 0x00040000;
    edges.dxhdy = 0x00004000;
    edges.xm = 0x00020000;
    edges.dxmdy = 0x00008000;
    edges.xl = 0x00010000;
    edges.dxldy = static_cast<int32_t>(0xffffc000u);
    assert(evaluate_triangle_edges_at_y(edges, 4, &span));
    assert(span.left_x == 0x00028000);
    assert(span.right_x == 0x00044000);
    assert(span.left_x <= span.right_x);

    // Negative fractional slopes use floor division, not truncation to zero.
    edges.left_major = true;
    edges.dxhdy = static_cast<int32_t>(0xffffc000u);
    assert(evaluate_triangle_edges_at_y(edges, 1, &span));
    assert(span.left_x == 0x0003f000);

    // Reject a result that cannot be represented by signed 16.16 X.
    edges.xh = 0x7fffffff;
    edges.dxhdy = 0x7fffffff;
    assert(!evaluate_triangle_edges_at_y(edges, 4, &span));

    assert(!evaluate_triangle_edges_at_y(edges, -1, &span));
    assert(!evaluate_triangle_edges_at_y(edges, 16, &span));
    edges.ym = 20;
    assert(!evaluate_triangle_edges_at_y(edges, 4, &span));
    assert(!evaluate_triangle_edges_at_y(edges, 4, nullptr));
}

void test_triangle_scissor_clipping() {
    ScissorState scissor{};
    scissor.xh = 2u * 4u;
    scissor.xl = 5u * 4u;
    scissor.yh = 1u * 4u;
    scissor.yl = 3u * 4u;

    TriangleSpan input{};
    input.left_x = 0x00014000;
    input.right_x = 0x00064000;
    input.lower_half = true;
    TriangleSpan output{};

    assert(clip_triangle_span_to_scissor(input, 8, scissor, &output));
    assert(output.left_x == 0x00020000);
    assert(output.right_x == 0x00050000);
    assert(output.lower_half);

    // The scissor bottom edge is exclusive.
    assert(!clip_triangle_span_to_scissor(input, 12, scissor, &output));
    assert(!clip_triangle_span_to_scissor(input, 3, scissor, &output));

    input.left_x = 0x00060000;
    input.right_x = 0x00070000;
    assert(!clip_triangle_span_to_scissor(input, 8, scissor, &output));

    input.left_x = 0x00030000;
    input.right_x = 0x00040000;
    scissor.xl = scissor.xh;
    assert(!clip_triangle_span_to_scissor(input, 8, scissor, &output));
    assert(!clip_triangle_span_to_scissor(input, 8, scissor, nullptr));
}

void test_triangle_pixel_span_quantization() {
    TriangleSpan input{};
    TrianglePixelSpan pixels{};

    input.left_x = 0x00014000;   // 1.25
    input.right_x = 0x00054000;  // 5.25
    input.lower_half = true;
    assert(quantize_triangle_span_to_pixels(input, &pixels));
    assert(pixels.first_pixel == 1);
    assert(pixels.end_pixel == 6);
    assert(pixels.lower_half);

    // Exact integer right edge stays exclusive.
    input.left_x = 0x00020000;
    input.right_x = 0x00050000;
    assert(quantize_triangle_span_to_pixels(input, &pixels));
    assert(pixels.first_pixel == 2);
    assert(pixels.end_pixel == 5);

    // Mathematical floor/ceil also work for negative coordinates.
    input.left_x = static_cast<int32_t>(0xffffc000u); // -0.25
    input.right_x = 0x00008000;                       // 0.5
    assert(quantize_triangle_span_to_pixels(input, &pixels));
    assert(pixels.first_pixel == -1);
    assert(pixels.end_pixel == 1);

    input.left_x = 0x00050000;
    input.right_x = 0x00050000;
    assert(!quantize_triangle_span_to_pixels(input, &pixels));
    input.left_x = 0x00060000;
    input.right_x = 0x00050000;
    assert(!quantize_triangle_span_to_pixels(input, &pixels));
    assert(!quantize_triangle_span_to_pixels(input, nullptr));
}

void test_triangle_pixel_span_framebuffer_width() {
    TrianglePixelSpan input{};
    input.first_pixel = -3;
    input.end_pixel = 8;
    input.lower_half = true;
    TrianglePixelSpan clipped{};

    assert(clip_triangle_pixel_span_to_width(input, 5, &clipped));
    assert(clipped.first_pixel == 0 && clipped.end_pixel == 5);
    assert(clipped.lower_half);

    input.first_pixel = 2;
    input.end_pixel = 9;
    assert(clip_triangle_pixel_span_to_width(input, 320, &clipped));
    assert(clipped.first_pixel == 2 && clipped.end_pixel == 9);

    input.first_pixel = -8;
    input.end_pixel = -1;
    assert(!clip_triangle_pixel_span_to_width(input, 320, &clipped));
    input.first_pixel = 320;
    input.end_pixel = 400;
    assert(!clip_triangle_pixel_span_to_width(input, 320, &clipped));
    input.first_pixel = 4;
    input.end_pixel = 4;
    assert(!clip_triangle_pixel_span_to_width(input, 320, &clipped));
    assert(!clip_triangle_pixel_span_to_width(input, 0, &clipped));
    assert(!clip_triangle_pixel_span_to_width(input, 320, nullptr));
}

void test_triangle_pixel_span_preparation() {
    ScissorState scissor{};
    scissor.xh = 2 * 4;
    scissor.xl = 8 * 4;
    scissor.yh = 1 * 4;
    scissor.yl = 4 * 4;

    TriangleSpan input{};
    input.left_x = 0x00010000;  // 1.0, clipped to 2.0 by scissor
    input.right_x = 0x000a0000; // 10.0, clipped to 8.0 by scissor
    input.lower_half = true;
    TrianglePixelSpan output{};

    assert(prepare_triangle_pixel_span(input, 6, scissor, 6, &output));
    assert(output.first_pixel == 2 && output.end_pixel == 6);
    assert(output.lower_half);

    // Vertical scissor exclusion, zero width, and fully offscreen spans fail.
    assert(!prepare_triangle_pixel_span(input, 16, scissor, 320, &output));
    assert(!prepare_triangle_pixel_span(input, 6, scissor, 0, &output));
    input.left_x = 0x00090000;
    input.right_x = 0x000a0000;
    assert(!prepare_triangle_pixel_span(input, 6, scissor, 320, &output));
    assert(!prepare_triangle_pixel_span(input, 6, scissor, 320, nullptr));
}




void test_triangle_subpixel_mask_for_pixel() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
    }

    // A full pixel covers the eight checkerboard samples selected by 0xa5a5.
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0xa5a5u);
    assert(triangle_subpixel_coverage_value(
        triangle_subpixel_mask_for_pixel(spans, 0)) == 8);

    // Left half: one sample per row (columns 0,1,0,1).
    for (int row = 0; row < 4; ++row)
        spans[row].right_subpixel = 4;
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0x2121u);

    // Right half: the complementary sample in each row (columns 2,3,2,3).
    for (int row = 0; row < 4; ++row) {
        spans[row].left_subpixel = 4;
        spans[row].right_subpixel = 8;
    }
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0x8484u);

    // A span touching a sample at its right edge excludes that sample.
    spans[0].left_subpixel = 0;
    spans[0].right_subpixel = 2; // sample center at 1/8 px is inside [0, 2/8)
    spans[1].valid = false;
    spans[2].valid = false;
    spans[3].valid = false;
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0x0001u);

    // Pixel coordinates are absolute, so a span for pixel 1 is not counted in pixel 0.
    spans[0].left_subpixel = 8;
    spans[0].right_subpixel = 16;
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0);
    assert(triangle_subpixel_mask_for_pixel(spans, 1) == 0x0005u);

    assert(triangle_subpixel_mask_for_pixel(nullptr, 0) == 0);

    // The convenience path must return the same selected-sample count.
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
    }
    assert(triangle_pixel_coverage_value(spans, 0) == 8);
    spans[0].valid = false;
    spans[1].valid = false;
    spans[2].valid = false;
    spans[3].valid = false;
    assert(triangle_pixel_coverage_value(spans, 0) == 0);
    assert(triangle_pixel_coverage_value(nullptr, 0) == 0);
}



void test_triangle_pixel_coverage_derivatives() {
    TriangleSubscanlineSpan spans[4]{};
    uint8_t ox = 0xffu, oy = 0xffu;

    // The complete checkerboard maps to the zero derivative origin.
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
    }
    assert(triangle_pixel_coverage_derivatives(spans, 0, &ox, &oy));
    assert(ox == 0u && oy == 0u);

    // Each partial mask is looked up from its actual sample positions,
    // not from the coverage count alone.
    for (int row = 0; row < 4; ++row)
        spans[row].right_subpixel = 4;
    assert(triangle_pixel_coverage_derivatives(spans, 0, &ox, &oy));
    assert(ox == 2u && oy == 0u);

    for (int row = 0; row < 4; ++row) {
        spans[row].left_subpixel = 4;
        spans[row].right_subpixel = 8;
    }
    assert(triangle_pixel_coverage_derivatives(spans, 0, &ox, &oy));
    assert(ox == 0u && oy == 0u);

    // A single selected sample uses the far corner derivative lookup.
    for (int row = 0; row < 4; ++row) spans[row].valid = false;
    spans[0].valid = true;
    spans[0].left_subpixel = 0;
    spans[0].right_subpixel = 2;
    assert(triangle_pixel_coverage_derivatives(spans, 0, &ox, &oy));
    assert(ox == 3u && oy == 3u);

    for (int row = 0; row < 4; ++row) spans[row].valid = false;
    ox = 0xffu; oy = 0xffu;
    assert(triangle_pixel_coverage_derivatives(spans, 0, &ox, &oy));
    assert(ox == 0u && oy == 0u);
    assert(!triangle_pixel_coverage_derivatives(spans, 0, nullptr, &oy));
    assert(!triangle_pixel_coverage_derivatives(spans, 0, &ox, nullptr));
}

void test_triangle_pixel_row_combiner_integration() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 4;
    }
    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x20406080u};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) == StateCommandResult::Applied);
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 3; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 3; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;
    CombineInputs inputs{};
    inputs.scale = CombineRgba(255, 255, 255, 0);
    inputs.lod_fraction = 255;

    RdpPixelResult pixels[2]{};
    assert(evaluate_triangle_pixel_row(spans, 2, state, false, inputs, pixels));
    assert(pixels[0].covered && pixels[0].coverage == 4);
    assert(pixels[0].color.r == 0x20 && pixels[0].color.g == 0x40);
    assert(!pixels[1].covered && pixels[1].coverage == 0);
    assert(!evaluate_triangle_pixel_row(spans, 0, state, false, inputs, pixels));
    assert(!evaluate_triangle_pixel_row(nullptr, 2, state, false, inputs, pixels));
    assert(!evaluate_triangle_pixel_row(spans, 2, state, false, inputs, nullptr));
}

void test_triangle_pixel_row_per_pixel_inputs() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 16;
    }

    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x20406080u};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) == StateCommandResult::Applied);
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 4; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 4; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;

    CombineInputs inputs[2]{};
    inputs[0].shade = CombineRgba(0x20, 0x40, 0x60, 0x80);
    inputs[1].shade = CombineRgba(0x90, 0xa0, 0xb0, 0xc0);
    inputs[0].scale = inputs[1].scale = CombineRgba(255, 255, 255, 0);
    inputs[0].lod_fraction = inputs[1].lod_fraction = 255;

    RdpPixelResult pixels[2]{};
    assert(evaluate_triangle_pixel_row_with_inputs(spans, 2, state, false, inputs, pixels));
    assert(pixels[0].covered && pixels[1].covered);
    assert(pixels[0].color.r == 0x20 && pixels[0].color.g == 0x40);
    // Positive C is limited to 255/256, so this larger sample rounds down.
    assert(pixels[1].color.r == 0x8f && pixels[1].color.g == 0x9f);
    assert(!evaluate_triangle_pixel_row_with_inputs(spans, 0, state, false, inputs, pixels));
    assert(!evaluate_triangle_pixel_row_with_inputs(spans, 2, state, false, nullptr, pixels));
    assert(!evaluate_triangle_pixel_row_with_inputs(spans, 2, state, false, inputs, nullptr));
}


void test_triangle_shade_to_combiner_row_integration() {
    TriangleEdgeSetup edges{};
    edges.yh = 4;
    edges.ym = 8;
    edges.yl = 20;
    edges.xh = 0x00010000;
    edges.dxhdy = 0x00008000;

    TriangleShadeCoefficients coefficients{};
    const int32_t base[4] = {10, 20, 30, 40};
    const int32_t dx[4] = {2, 2, 2, 2};
    const int32_t de[4] = {4, 4, 4, 4};
    for (int channel = 0; channel < 4; ++channel) {
        coefficients.rgba[channel] = base[channel] * 0x00010000;
        coefficients.drdx[channel] = dx[channel] * 0x00010000;
        coefficients.drde[channel] = de[channel] * 0x00010000;
    }

    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8; // Only pixel zero receives coverage.
    }
    const int32_t sample_x[2] = {0x00028000, 0x00038000};

    CombineInputs base_inputs{};
    base_inputs.texel0 = CombineRgba(5, 6, 7, 8);
    base_inputs.scale = CombineRgba(255, 255, 255, 0);
    base_inputs.lod_fraction = 255;
    CombineInputs pixel_inputs[2]{};
    assert(prepare_triangle_shade_inputs_for_row(
        spans, 2, edges, coefficients, 8, sample_x, base_inputs, pixel_inputs));

    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x20406080u};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) ==
           StateCommandResult::Applied);
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 4; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 4; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;

    RdpPixelResult pixels[2]{};
    assert(evaluate_triangle_pixel_row_with_inputs(
        spans, 2, state, false, pixel_inputs, pixels));
    // The interpolated shade reaches the combiner as the covered pixel's color.
    assert(pixels[0].covered && pixels[0].color.r == 16 &&
           pixels[0].color.g == 26 && pixels[0].color.b == 36 &&
           pixels[0].color.a == 46);
    // Uncovered pixels are not shaded or emitted by the combiner.
    assert(!pixels[1].covered && pixels[1].coverage == 0);
    // Per-pixel setup preserves unrelated texture inputs.
    assert(pixel_inputs[0].texel0.r == 5 && pixel_inputs[0].texel0.a == 8);
}

void test_triangle_coverage_row_rasterization() {
    TriangleSubscanlineSpan spans[4]{};
    uint8_t coverage[3] = {99, 99, 99};

    // The first span covers all three pixels; the next case narrows to pixel zero.
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 24;
    }
    assert(rasterize_triangle_coverage_row(spans, 3, coverage));
    assert(coverage[0] == 8 && coverage[1] == 8 && coverage[2] == 8);

    for (int row = 0; row < 4; ++row)
        spans[row].right_subpixel = 4;
    assert(rasterize_triangle_coverage_row(spans, 3, coverage));
    assert(coverage[0] == 4 && coverage[1] == 0 && coverage[2] == 0);

    for (int row = 0; row < 4; ++row)
        spans[row].valid = false;
    assert(rasterize_triangle_coverage_row(spans, 3, coverage));
    assert(coverage[0] == 0 && coverage[1] == 0 && coverage[2] == 0);

    assert(!rasterize_triangle_coverage_row(nullptr, 3, coverage));
    assert(!rasterize_triangle_coverage_row(spans, 3, nullptr));
    assert(!rasterize_triangle_coverage_row(spans, 0, coverage));
}


void test_triangle_coverage_scanline_integration() {
    TriangleEdgeSetup edges{};
    edges.left_major = true;
    edges.yh = 0;
    edges.ym = 4;
    edges.yl = 4;
    edges.xh = 0;
    edges.xm = 0x00080000;
    edges.xl = 0x00080000;

    ScissorState scissor{};
    scissor.xh = 1;
    scissor.xl = 7;
    scissor.yh = 1;
    scissor.yl = 3;

    uint8_t coverage[1] = {99};
    assert(rasterize_triangle_coverage_scanline(edges, 0, scissor, 1, coverage));
    assert(coverage[0] == 3);

    assert(!rasterize_triangle_coverage_scanline(edges, 0, scissor, 0, coverage));
    assert(!rasterize_triangle_coverage_scanline(edges, 0, scissor, 1, nullptr));

    scissor.xl = scissor.xh;
    assert(!rasterize_triangle_coverage_scanline(edges, 0, scissor, 1, coverage));
}

void test_triangle_coverage_row_scissor_and_framebuffer() {
    TriangleEdgeSetup edges{};
    edges.left_major = true;
    edges.yh = 0;
    edges.ym = 4;
    edges.yl = 4;
    edges.xh = 0;
    edges.xm = 0x00080000; // 8 pixels
    edges.xl = 0x00080000;

    ScissorState scissor{};
    scissor.xh = 1;  // 1/4 pixel = 2 eighth-pixels
    scissor.xl = 7;  // 7/4 pixels
    scissor.yh = 1;
    scissor.yl = 3;

    TriangleSubscanlineSpan spans[4]{};
    assert(prepare_triangle_coverage_row(edges, 0, scissor, 1, spans));
    assert(!spans[0].valid);
    assert(spans[1].valid && spans[1].left_subpixel == 2 &&
           spans[1].right_subpixel == 8);
    assert(spans[2].valid && spans[2].left_subpixel == 2 &&
           spans[2].right_subpixel == 8);
    assert(!spans[3].valid);
    assert(triangle_subpixel_mask_for_pixel(spans, 0) == 0x04a0u);

    assert(!prepare_triangle_coverage_row(edges, 0, scissor, 0, spans));
    assert(!prepare_triangle_coverage_row(edges, 0, scissor, 1, nullptr));
    scissor.xl = scissor.xh;
    assert(!prepare_triangle_coverage_row(edges, 0, scissor, 1, spans));
}


void test_triangle_subpixel_coverage_value() {
    assert(triangle_subpixel_coverage_value(0x0000u) == 0);
    assert(triangle_subpixel_coverage_value(0xffffu) == 8);
    // Reference examples from the Nintendo 64 Programming Manual.
    assert(triangle_subpixel_coverage_value(0x8cceu) == 4);
    assert(triangle_subpixel_coverage_value(0x037fu) == 4);
    // Bits outside the hardware dither mask must not affect coverage.
    assert(triangle_subpixel_coverage_value(static_cast<uint16_t>(~0xa5a5u)) == 0);
    assert(triangle_subpixel_coverage_value(0xa5a5u) == 8);
}


void test_triangle_four_subscanline_setup() {
    TriangleEdgeSetup edges{};
    edges.left_major = true;
    edges.yh = 1;   // begins one quarter-pixel below the row boundary
    edges.ym = 2;   // switch from XM to XL at the third sub-scanline
    edges.yl = 4;   // exclusive
    edges.xh = 0x00012000; // 1.125 px -> 9 eighth-pixels
    edges.xm = 0x00032000; // 3.125 px -> 25 eighth-pixels
    edges.xl = 0x00042000; // 4.125 px -> 33 eighth-pixels

    TriangleSubscanlineSpan spans[4]{};
    assert(evaluate_triangle_subscanlines(edges, 0, spans));
    assert(!spans[0].valid); // YH excludes the first quarter-row
    assert(spans[1].valid && spans[1].y_subscanline == 1);
    assert(!spans[1].lower_half);
    assert(spans[1].left_subpixel == 9 && spans[1].right_subpixel == 25);
    assert(spans[2].valid && spans[2].lower_half);
    assert(spans[2].left_subpixel == 9 && spans[2].right_subpixel == 33);
    assert(spans[3].valid && spans[3].lower_half);
    assert(spans[3].left_subpixel == 9 && spans[3].right_subpixel == 33);

    // The final YL sub-scanline is exclusive.
    assert(evaluate_triangle_subscanlines(edges, 1, spans));
    for (int i = 0; i < 4; ++i) assert(!spans[i].valid);

    // Right-major orientation swaps the horizontal bounds.
    edges.left_major = false;
    edges.xh = 0x00042000;
    edges.xm = 0x00022000;
    edges.xl = 0x00012000;
    assert(evaluate_triangle_subscanlines(edges, 0, spans));
    assert(spans[1].valid);
    assert(spans[1].left_subpixel == 17 && spans[1].right_subpixel == 33);

    assert(!evaluate_triangle_subscanlines(edges, 0, nullptr));
    edges.ym = 5; // invalid ordering
    assert(!evaluate_triangle_subscanlines(edges, 0, spans));
}

void test_triangle_scanline_span_preparation() {
    TriangleEdgeSetup edges{};
    edges.left_major = true;
    edges.yh = 0;
    edges.ym = 8;
    edges.yl = 16;
    edges.xh = 0x00010000; // 1 pixel
    edges.xm = 0x00060000; // 6 pixels
    edges.xl = 0x00060000;

    ScissorState scissor{};
    scissor.xh = 2 * 4;
    scissor.xl = 5 * 4;
    scissor.yh = 0;
    scissor.yl = 4 * 4;

    TrianglePixelSpan output{};
    assert(prepare_triangle_scanline_span(edges, 4, scissor, 4, &output));
    assert(output.first_pixel == 2 && output.end_pixel == 4);
    assert(!output.lower_half);

    // The selected sample must be inside the triangle's vertical extent.
    assert(!prepare_triangle_scanline_span(edges, 16, scissor, 320, &output));
    // The selected sample must also pass the scissor's vertical interval.
    assert(!prepare_triangle_scanline_span(edges, 20, scissor, 320, &output));
    assert(!prepare_triangle_scanline_span(edges, 4, scissor, 4, nullptr));
}

void test_command_decoder() {
    const uint32_t stream[] = {
        0x00000000u, 0x00000000u,
        0x24000000u, 0x11111111u,
        0x22222222u, 0x33333333u
    };
    DecodeCapture state;
    size_t consumed = 0;
    assert(decode_command_stream(stream, 6, capture, &state, &consumed) ==
           DecodeStatus::Complete);
    assert(state.calls == 2 && state.last_opcode == 0x24);
    assert(state.last_words == 4 && consumed == 6);

    const uint32_t truncated[] = {0x24000000u, 0u, 0u};
    consumed = 99;
    assert(decode_command_stream(truncated, 3, capture, &state, &consumed) ==
           DecodeStatus::IncompleteCommand);
    assert(consumed == 0);
    assert(command_word_count(0x08) == 8);
    assert(command_word_count(0x24) == 4);
    assert(command_word_count(0x25) == 4);
    assert(command_word_count(0x28) == 2);
    assert(command_word_count(0x29) == 2);
    assert(decode_command_stream(nullptr, 1, capture, &state, nullptr) ==
           DecodeStatus::InvalidInput);
}

void test_split_command_accumulation() {
    uint32_t storage[16] = {};
    CommandStreamAccumulator accumulator(storage, 16);
    DecodeCapture state;
    const uint32_t first[] = {0x08000000u, 1u};
    const uint32_t second[] = {2u, 3u};
    const uint32_t third[] = {4u, 5u, 6u, 7u};
    size_t emitted = 99;

    assert(accumulator.append(first, 2, capture, &state, &emitted) ==
           DecodeStatus::IncompleteCommand);
    assert(emitted == 0 && state.calls == 0 && accumulator.pending_words() == 2);

    assert(accumulator.append(second, 2, capture, &state, &emitted) ==
           DecodeStatus::IncompleteCommand);
    assert(emitted == 0 && state.calls == 0 && accumulator.pending_words() == 4);

    assert(accumulator.append(third, 4, capture, &state, &emitted) ==
           DecodeStatus::Complete);
    assert(emitted == 1 && state.calls == 1);
    assert(state.last_opcode == 0x08 && state.last_words == 8);
    assert(accumulator.pending_words() == 0);
}

void test_multiple_commands_and_callback_stop() {
    uint32_t storage[8] = {};
    CommandStreamAccumulator accumulator(storage, 8);
    DecodeCapture state;
    const uint32_t commands[] = {
        0x00000000u, 0x11111111u,
        0x00000000u, 0x22222222u
    };
    size_t emitted = 0;

    state.keep_going = false;
    assert(accumulator.append(commands, 4, capture, &state, &emitted) ==
           DecodeStatus::InvalidInput);
    assert(emitted == 0 && state.calls == 1);
    assert(accumulator.pending_words() == 4);

    state.keep_going = true;
    state.calls = 0;
    assert(accumulator.append(nullptr, 0, capture, &state, &emitted) ==
           DecodeStatus::Complete);
    assert(emitted == 2 && state.calls == 2);
    assert(accumulator.pending_words() == 0);

    // Stop on the second command: the first accepted command must be consumed,
    // while the refused command and all following words remain pending.
    uint32_t second_storage[8] = {};
    CommandStreamAccumulator second_accumulator(second_storage, 8);
    struct StopOnSecond {
        size_t calls = 0;
    } stop_state;
    const auto stop_on_second = [](const CommandView&, void* opaque) -> bool {
        auto& state = *static_cast<StopOnSecond*>(opaque);
        ++state.calls;
        return state.calls == 1;
    };
    assert(second_accumulator.append(commands, 4, stop_on_second,
                                     &stop_state, &emitted) ==
           DecodeStatus::InvalidInput);
    assert(stop_state.calls == 2 && emitted == 1);
    assert(second_accumulator.pending_words() == 2);
    assert(second_storage[0] == 0x00000000u);
    assert(second_storage[1] == 0x22222222u);

    stop_state.calls = 0;
    assert(second_accumulator.append(nullptr, 0, capture, &state, &emitted) ==
           DecodeStatus::Complete);
    assert(emitted == 1 && second_accumulator.pending_words() == 0);
}

void test_accumulator_capacity() {
    uint32_t storage[4] = {};
    CommandStreamAccumulator accumulator(storage, 4);
    DecodeCapture state;
    const uint32_t too_many[5] = {};
    size_t emitted = 77;
    assert(accumulator.append(too_many, 5, capture, &state, &emitted) ==
           DecodeStatus::InvalidInput);
    assert(emitted == 0 && accumulator.pending_words() == 0);
}

void test_dma_reader() {
    const uint32_t dram[] = {0, 1, 2, 3, 4, 5, 6, 7};
    uint32_t output[4] = {};
    const DmaMemoryView memory{dram, 8, nullptr, 0};
    const auto result = read_dma_commands(
        0x00000008u, 0x00000010u, false, memory, output, 2);
    assert(result.status == DmaReadStatus::Complete);
    assert(result.words_written == 2 && result.commands_read == 1);
    assert(output[0] == 2 && output[1] == 3);
    assert(read_dma_commands(0x20u, 0x28u, false, memory, output, 2).status ==
           DmaReadStatus::AddressOutOfRange);
}

void test_xbus_wrap() {
    std::vector<uint32_t> dmem(1024);
    for (size_t i = 0; i < dmem.size(); ++i) dmem[i] = static_cast<uint32_t>(i);
    uint32_t output[4] = {};
    const DmaMemoryView memory{nullptr, 0, dmem.data(), dmem.size()};
    const auto result = read_dma_commands(
        0x00000ff8u, 0x00001008u, true, memory, output, 4);
    assert(result.status == DmaReadStatus::Complete);
    assert(result.commands_read == 2);
    assert(output[0] == 1022 && output[1] == 1023);
    assert(output[2] == 0 && output[3] == 1);
}


void test_dma_to_accumulator_pipeline() {
    // The core exposes byte-swapped RDRAM as uint32_t words to graphics
    // plugins. The DMA reader must preserve that word sequence exactly;
    // the decoder then joins command fragments across separate DPC ranges.
    const uint32_t dram[] = {
        0x08000000u, 0x11111111u,
        0x22222222u, 0x33333333u,
        0x44444444u, 0x55555555u,
        0x66666666u, 0x77777777u
    };
    const DmaMemoryView memory{dram, 8, nullptr, 0};
    uint32_t dma_words[4] = {};
    uint32_t accumulator_storage[8] = {};
    CommandStreamAccumulator accumulator(accumulator_storage, 8);
    DecodeCapture state;
    size_t emitted = 0;

    const auto first = read_dma_commands(
        0x00u, 0x10u, false, memory, dma_words, 4);
    assert(first.status == DmaReadStatus::Complete);
    assert(first.words_written == 4);
    assert(dma_words[0] == 0x08000000u);
    assert(dma_words[1] == 0x11111111u);
    assert(accumulator.append(dma_words, first.words_written,
                              capture, &state, &emitted) ==
           DecodeStatus::IncompleteCommand);
    assert(emitted == 0 && accumulator.pending_words() == 4);

    const auto second = read_dma_commands(
        0x10u, 0x20u, false, memory, dma_words, 4);
    assert(second.status == DmaReadStatus::Complete);
    assert(second.words_written == 4);
    assert(accumulator.append(dma_words, second.words_written,
                              capture, &state, &emitted) ==
           DecodeStatus::Complete);
    assert(emitted == 1 && state.calls == 1);
    assert(state.last_opcode == 0x08 && state.last_words == 8);
    assert(accumulator.pending_words() == 0);
}


void test_dma_command_pipeline() {
    const uint32_t dram[] = {
        0x08000000u, 0x11111111u, 0x22222222u, 0x33333333u,
        0x44444444u, 0x55555555u, 0x66666666u, 0x77777777u
    };
    uint32_t dma_scratch[4] = {};
    uint32_t pending_storage[8] = {};
    const DmaMemoryView memory{dram, 8, nullptr, 0};
    DmaCommandPipeline pipeline(dma_scratch, 4, pending_storage, 8);
    DecodeCapture state;

    const auto first = pipeline.process(0x00u, 0x10u, false, memory, capture, &state);
    assert(first.status == DmaPipelineStatus::Processed);
    assert(first.dma_status == DmaReadStatus::Complete);
    assert(first.decode_status == DecodeStatus::IncompleteCommand);
    assert(first.words_read == 4 && first.commands_emitted == 0);
    assert(pipeline.pending_words() == 4 && state.calls == 0);

    const auto second = pipeline.process(0x10u, 0x20u, false, memory, capture, &state);
    assert(second.status == DmaPipelineStatus::Processed);
    assert(second.decode_status == DecodeStatus::Complete);
    assert(second.words_read == 4 && second.commands_emitted == 1);
    assert(state.calls == 1 && state.last_opcode == 0x08);
    assert(state.last_words == 8 && pipeline.pending_words() == 0);

    const auto empty = pipeline.process(0x20u, 0x20u, false, memory, capture, &state);
    assert(empty.status == DmaPipelineStatus::Empty);
    assert(empty.dma_status == DmaReadStatus::Empty);
}

void test_dma_rejections() {
    const uint32_t dram[2] = {0, 0};
    uint32_t output[2] = {};
    const DmaMemoryView memory{dram, 2, nullptr, 0};
    assert(read_dma_commands(0, 8, false, memory, output, 1).status ==
           DmaReadStatus::OutputTooSmall);
    assert(read_dma_commands(0, 7, false, memory, output, 2).status ==
           DmaReadStatus::Empty);
    assert(read_dma_commands(0, 8, false, memory, nullptr, 2).status ==
           DmaReadStatus::InvalidInput);
    assert(read_dma_commands(0, 8, true, memory, output, 2).status ==
           DmaReadStatus::InvalidInput);
}

void test_framebuffer_rgba16_roundtrip() {
    std::vector<uint8_t> rdram(256, 0);
    ImageState image{};
    image.format = 0; // RGBA
    image.size = 2;   // 16-bit
    image.width = 3;
    image.address = 0x20;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    const Rgba8 input{255, 127, 31, 200};
    assert(write_framebuffer_pixel(view, 2, 1, input));
    Rgba8 output{};
    assert(read_framebuffer_pixel(view, 2, 1, &output));
    assert(output.r == 255);
    assert(output.g == 123);
    assert(output.b == 24);
    assert(output.a == 255);
    assert(!write_framebuffer_pixel(view, 3, 1, input));
    assert(!read_framebuffer_pixel(view, 0, 0, nullptr));
}

void test_framebuffer_rgba32_stride_and_bounds() {
    std::vector<uint8_t> rdram(256, 0);
    ImageState image{};
    image.format = 0;
    image.size = 3; // 32-bit
    image.width = 3;
    image.address = 0x20;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    const Rgba8 input{0x12, 0x34, 0x56, 0x78};
    // Pixel (2,1) is the sixth pixel: base + (1*3+2)*4.
    assert(write_framebuffer_pixel(view, 2, 1, input));
    Rgba8 output{};
    assert(read_framebuffer_pixel(view, 2, 1, &output));
    assert(output.r == input.r && output.g == input.g);
    assert(output.b == input.b && output.a == input.a);

    FramebufferView near_end = view;
    near_end.address = 252;
    near_end.width = 2;
    assert(!write_framebuffer_pixel(near_end, 1, 0, input));
    assert(!read_framebuffer_pixel(near_end, 1, 0, &output));
}


void test_framebuffer_fill_color_rgba16_alternates_halves() {
    std::vector<uint8_t> rdram(128, 0);
    ImageState image{};
    image.format = 0;
    image.size = 2;
    image.width = 2;
    image.address = 0x20;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    const uint32_t fill_color = 0xf80107c1u;
    assert(write_fill_color_pixel(view, 0, 0, fill_color));
    assert(write_fill_color_pixel(view, 1, 0, fill_color));

    // RDRAM byte lanes are word-swizzled on little-endian hosts.
    // Pixel 0 selects the high half; pixel 1 selects the low half.
    assert(rdram[0x23] == 0xf8 && rdram[0x22] == 0x01);
    assert(rdram[0x21] == 0x07 && rdram[0x20] == 0xc1);

    Rgba8 first{}, second{};
    assert(read_framebuffer_pixel(view, 0, 0, &first));
    assert(read_framebuffer_pixel(view, 1, 0, &second));
    assert(first.r == 255 && first.g == 0 && first.b == 0 && first.a == 255);
    assert(second.r == 0 && second.g == 255 && second.b == 0 && second.a == 255);
}

void test_framebuffer_fill_color_uses_framebuffer_base_parity() {
    std::vector<uint8_t> rdram(128, 0);
    ImageState image{};
    image.format = 0;
    image.size = 2;
    image.width = 1;
    image.address = 0x22; // The first framebuffer halfword has odd parity.
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    assert(write_fill_color_pixel(view, 0, 0, 0xf80107c1u));
    // Odd framebuffer halfword address chooses the low half (0x07c1).
    assert(rdram[0x21] == 0x07 && rdram[0x20] == 0xc1);
}

void test_framebuffer_fill_color_rgba32_direct_word() {
    std::vector<uint8_t> rdram(128, 0);
    ImageState image{};
    image.format = 0;
    image.size = 3;
    image.width = 2;
    image.address = 0x20;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    assert(write_fill_color_pixel(view, 1, 0, 0x12345678u));
    assert(rdram[0x27] == 0x12 && rdram[0x26] == 0x34);
    assert(rdram[0x25] == 0x56 && rdram[0x24] == 0x78);
    Rgba8 output{};
    assert(read_framebuffer_pixel(view, 1, 0, &output));
    assert(output.r == 0x12 && output.g == 0x34);
    assert(output.b == 0x56 && output.a == 0x78);
}


void test_fetch_tile_texel_rgba16_from_tmem() {
    RdpState state{};
    TileState& tile = state.tiles[0];
    tile.format = 0;
    tile.size = 2;
    tile.line_words = 1;
    tile.tmem_words = 0;
    // RGBA16: red=31, green=0, blue=0, alpha=1.
    state.tmem[0] = 0xf8;
    state.tmem[1] = 0x01;
    CombineRgba texel;
    assert(fetch_tile_texel_rgba16(state, 0, 0, 0, &texel));
    assert(texel.r == 255 && texel.g == 0 && texel.b == 0 && texel.a == 255);

    // Odd row reverses the two 32-bit halves within the 64-bit TMEM word.
    state.tmem[12] = 0x00;
    state.tmem[13] = 0x3f; // blue=31, alpha=1
    assert(fetch_tile_texel_rgba16(state, 0, 0, 65536, &texel));
    assert(texel.r == 0 && texel.g == 0 && texel.b == 255 && texel.a == 255);

    const CombineRgba before = texel;
    assert(!fetch_tile_texel_rgba16(state, 8, 0, 0, &texel));
    assert(!fetch_tile_texel_rgba16(state, 0, -1, 0, &texel));
    assert(!fetch_tile_texel_rgba16(state, 0, 8 * 65536, 0, &texel));
    assert(texel.r == before.r && texel.g == before.g &&
           texel.b == before.b && texel.a == before.a);
}

void test_load_tile_rgba16_into_tmem() {
    std::vector<uint8_t> rdram(128, 0);
    RdpState state{};
    state.texture_image.format = 0;
    state.texture_image.size = 2;
    state.texture_image.width = 4;
    state.texture_image.address = 0x20;
    state.tiles[0].format = 0;
    state.tiles[0].size = 2;
    state.tiles[0].line_words = 1;
    state.tiles[0].tmem_words = 0;

    // Two rows of four RGBA16 texels. Populate logical RDRAM byte lanes.
    for (uint32_t i = 0; i < 16; ++i)
        rdram[(0x20u + i) ^ 3u] = static_cast<uint8_t>(0x40u + i);

    const uint32_t packet[2] = {
        0x00000000u, // SL=0, TL=0
        0x00000000u  // tile 0, SH=0, TH=0 (single texel)
    };
    const CommandView one_pixel{0x34u, packet, 2u};
    assert(load_tile_rgba16(one_pixel, rdram.data(), rdram.size(), &state));
    assert(state.tmem[0] == 0x40u && state.tmem[1] == 0x41u);

    const uint32_t two_rows[2] = {
        0x00000000u,
        (12u << 12u) | 4u
    };
    const CommandView full_tile{0x34u, two_rows, 2u};
    assert(load_tile_rgba16(full_tile, rdram.data(), rdram.size(), &state));
    for (uint32_t i = 0; i < 8; ++i)
        assert(state.tmem[i] == static_cast<uint8_t>(0x40u + i));
    // Odd TMEM rows swap the two 32-bit halves of each 64-bit word.
    assert(state.tmem[8] == 0x4cu && state.tmem[9] == 0x4du);
    assert(state.tmem[10] == 0x4eu && state.tmem[11] == 0x4fu);
    assert(state.tmem[12] == 0x48u && state.tmem[13] == 0x49u);
    assert(state.tmem[14] == 0x4au && state.tmem[15] == 0x4bu);

    const uint8_t before[16] = {};
    (void)before;
    const uint32_t out_of_range[2] = {0u, (16u << 12u)};
    const CommandView invalid{0x34u, out_of_range, 2u};
    const uint8_t snapshot[16] = {
        state.tmem[0],state.tmem[1],state.tmem[2],state.tmem[3],
        state.tmem[4],state.tmem[5],state.tmem[6],state.tmem[7],
        state.tmem[8],state.tmem[9],state.tmem[10],state.tmem[11],
        state.tmem[12],state.tmem[13],state.tmem[14],state.tmem[15]
    };
    assert(!load_tile_rgba16(invalid, rdram.data(), rdram.size(), &state));
    for (uint32_t i = 0; i < 16; ++i) assert(state.tmem[i] == snapshot[i]);
}

void test_rdp_fill_rectangle_rasterization() {
    std::vector<uint8_t> rdram(4096, 0);
    ImageState image{};
    image.format = 0;
    image.size = 2;
    image.width = 8;
    image.address = 0x100;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    ScissorState scissor{};
    scissor.xh = 0;
    scissor.xl = 8u * 4u;
    scissor.yh = 0;
    scissor.yl = 8u * 4u;

    RectangleState rectangle{};
    rectangle.xl = 2u * 4u; // left edge
    rectangle.xh = 5u * 4u; // right edge
    rectangle.yh = 1u * 4u; // top edge
    rectangle.yl = 4u * 4u; // inclusive fill-cycle bottom edge

    assert(rasterize_fill_rectangle(view, rectangle, scissor, 0xf80107c1u));

    // The 10.2 rectangle covers pixels x=2..4 and rows y=1..4.
    // RGBA16 fill register halves alternate by framebuffer halfword address.
    for (uint32_t y = 1; y <= 4; ++y) {
        Rgba8 red{}, green{}, outside{};
        assert(read_framebuffer_pixel(view, 2, y, &red));
        assert(read_framebuffer_pixel(view, 3, y, &green));
        assert(red.r == 255 && red.g == 0 && red.b == 0 && red.a == 255);
        assert(green.r == 0 && green.g == 255 && green.b == 0 && green.a == 255);
        assert(read_framebuffer_pixel(view, 5, y, &outside));
        assert(outside.r == 0 && outside.g == 0 && outside.b == 0 && outside.a == 0);
    }
    Rgba8 outside_row{};
    assert(read_framebuffer_pixel(view, 3, 5, &outside_row));
    assert(outside_row.r == 0 && outside_row.g == 0 &&
           outside_row.b == 0 && outside_row.a == 0);
}

void test_rdp_fill_rectangle_scissor_and_bounds() {
    std::vector<uint8_t> rdram(4096, 0);
    ImageState image{};
    image.format = 0;
    image.size = 3;
    image.width = 8;
    image.address = 0x100;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    ScissorState scissor{};
    scissor.xh = 3u * 4u;
    scissor.xl = 4u * 4u;
    scissor.yh = 2u * 4u;
    scissor.yl = 3u * 4u;

    RectangleState rectangle{};
    rectangle.xl = 1u * 4u;
    rectangle.xh = 6u * 4u;
    rectangle.yh = 0;
    rectangle.yl = 6u * 4u;

    assert(rasterize_fill_rectangle(view, rectangle, scissor, 0x12345678u));
    Rgba8 clipped{}, left{}, right{}, above{}, below{};
    assert(read_framebuffer_pixel(view, 3, 2, &clipped));
    assert(clipped.r == 0x12 && clipped.g == 0x34);
    assert(clipped.b == 0x56 && clipped.a == 0x78);
    assert(read_framebuffer_pixel(view, 2, 2, &left));
    assert(read_framebuffer_pixel(view, 4, 2, &right));
    assert(read_framebuffer_pixel(view, 3, 1, &above));
    assert(read_framebuffer_pixel(view, 3, 3, &below));
    assert(left.r == 0 && right.r == 0 && above.r == 0 && below.r == 0);

    std::vector<uint8_t> short_rdram(64, 0);
    image.address = 0x3e;
    image.size = 2;
    FramebufferView short_view{};
    assert(create_framebuffer_view(short_rdram.data(), short_rdram.size(),
                                   image, &short_view));
    ScissorState full_scissor{};
    full_scissor.xh = 0;
    full_scissor.xl = 8u * 4u;
    full_scissor.yh = 0;
    full_scissor.yl = 8u * 4u;
    assert(!rasterize_fill_rectangle(short_view, rectangle,
                                     full_scissor, 0xf80107c1u));
    for (uint8_t value : short_rdram) assert(value == 0);
}


void test_framebuffer_read_into_blender_memory_preserves_coverage() {
    std::vector<uint8_t> rdram(256u, 0u);
    ImageState image{};
    image.format = 0;
    image.size = 2;
    image.width = 2;
    image.address = 0x20u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    assert(write_framebuffer_pixel(view, 1u, 0u, Rgba8{255u, 127u, 31u, 200u}));

    RdpBlenderInputs inputs{};
    inputs.memory = CombineRgba(1, 2, 3, 4);
    inputs.memory_alpha = 137;
    assert(read_framebuffer_pixel_into_blender_memory(view, 1u, 0u, &inputs));
    assert(inputs.memory.r == 255 && inputs.memory.g == 123);
    assert(inputs.memory.b == 24 && inputs.memory.a == 255);
    // RGBA16 alpha expands from one bit, but coverage remains caller-owned.
    assert(inputs.memory_alpha == 137);

    image.size = 3;
    image.width = 2;
    image.address = 0x40u;
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    assert(write_framebuffer_pixel(view, 0u, 0u, Rgba8{12u, 34u, 56u, 78u}));
    inputs.memory_alpha = 91;
    assert(read_framebuffer_pixel_into_blender_memory(view, 0u, 0u, &inputs));
    assert(inputs.memory.r == 12 && inputs.memory.g == 34);
    assert(inputs.memory.b == 56 && inputs.memory.a == 78);
    assert(inputs.memory_alpha == 91);

    inputs.memory = CombineRgba(7, 8, 9, 10);
    inputs.memory_alpha = 55;
    assert(!read_framebuffer_pixel_into_blender_memory(view, 2u, 0u, &inputs));
    assert(inputs.memory.r == 7 && inputs.memory.g == 8);
    assert(inputs.memory.b == 9 && inputs.memory.a == 10);
    assert(inputs.memory_alpha == 55);
    assert(!read_framebuffer_pixel_into_blender_memory(view, 0u, 0u, nullptr));
}


void test_framebuffer_rgba16_color_and_coverage_write() {
    std::vector<uint8_t> rdram(512u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 8u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore shared_hidden_bits;
    assert(shared_hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory writer_view;
    RdpDepthMemory reader_view;
    assert(writer_view.initialize(rdram.data(), rdram.size(), shared_hidden_bits));
    assert(reader_view.initialize(rdram.data(), rdram.size(), shared_hidden_bits));

    // All eight coverage values round-trip through visible alpha and hidden bits.
    for (uint8_t expected = 0u; expected < 8u; ++expected) {
        const uint8_t deliberately_opposite_alpha =
            (expected & 4u) != 0u ? 0u : 255u;
        const Rgba8 color{255u, 0u, 255u, deliberately_opposite_alpha};
        assert(write_framebuffer_pixel_and_coverage_rgba16(
            view, expected, 0u, color, &writer_view, expected));

        Rgba8 actual_color{};
        assert(read_framebuffer_pixel(view, expected, 0u, &actual_color));
        assert(actual_color.r == 255u && actual_color.g == 0u &&
               actual_color.b == 255u);
        assert(actual_color.a == ((expected & 4u) != 0u ? 255u : 0u));

        uint8_t actual_coverage = 0xffu;
        assert(read_framebuffer_coverage_rgba16(
            view, expected, 0u, &reader_view, true, &actual_coverage));
        assert(actual_coverage == expected);

        uint8_t hidden = 0xffu;
        const uint32_t address = image.address + expected * 2u;
        assert(reader_view.read_hidden_bits(address, &hidden));
        assert(hidden == (expected & 3u));
    }

    // Invalid coverage and out-of-range pixels leave both stores unchanged.
    const uint32_t target_address = image.address;
    const size_t high_offset = rdram_host_byte_offset(target_address);
    const size_t low_offset = rdram_host_byte_offset(target_address + 1u);
    const uint8_t before_high = rdram[high_offset];
    const uint8_t before_low = rdram[low_offset];
    uint8_t before_hidden = 0xffu;
    assert(reader_view.read_hidden_bits(target_address, &before_hidden));

    assert(!write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{1u, 2u, 3u, 4u}, &writer_view, 8u));
    assert(!write_framebuffer_pixel_and_coverage_rgba16(
        view, 8u, 0u, Rgba8{1u, 2u, 3u, 4u}, &writer_view, 2u));
    assert(rdram[high_offset] == before_high && rdram[low_offset] == before_low);
    uint8_t after_hidden = 0xffu;
    assert(reader_view.read_hidden_bits(target_address, &after_hidden));
    assert(after_hidden == before_hidden);

    // A sideband view backed by another RDRAM allocation must be rejected.
    std::vector<uint8_t> other_rdram(512u, 0u);
    RdpDepthMemory unrelated_view;
    assert(unrelated_view.initialize(other_rdram.data(), other_rdram.size()));
    assert(!write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{9u, 8u, 7u, 6u}, &unrelated_view, 7u));
    assert(rdram[high_offset] == before_high && rdram[low_offset] == before_low);
    assert(reader_view.read_hidden_bits(target_address, &after_hidden));
    assert(after_hidden == before_hidden);

    // RGBA32 does not have verified N64 coverage semantics yet.
    image.size = 3u;
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    assert(!write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{1u, 2u, 3u, 4u}, &writer_view, 7u));
}

void test_framebuffer_rgba16_coverage_reads_shared_hidden_bits() {
    std::vector<uint8_t> rdram(512u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 8u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore shared_hidden_bits;
    assert(shared_hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory depth_view;
    RdpDepthMemory framebuffer_view;
    assert(depth_view.initialize(rdram.data(), rdram.size(), shared_hidden_bits));
    assert(framebuffer_view.initialize(rdram.data(), rdram.size(), shared_hidden_bits));

    for (uint8_t expected = 0u; expected < 8u; ++expected) {
        const uint32_t x = expected;
        const uint32_t address = image.address + x * 2u;
        const uint8_t alpha_bit = static_cast<uint8_t>((expected >> 2u) & 1u);
        assert(write_framebuffer_pixel(
            view, x, 0u, Rgba8{20u, 40u, 60u,
                              static_cast<uint8_t>(alpha_bit ? 255u : 0u)}));
        assert(depth_view.write_hidden_bits(address,
                                        static_cast<uint8_t>(expected & 3u)));
        uint8_t actual = 0xffu;
        assert(read_framebuffer_coverage_rgba16(
            view, x, 0u, &framebuffer_view, true, &actual));
        assert(actual == expected);
    }

    // With image reads disabled, the RDP memory coverage input is full.
    uint8_t coverage = 0u;
    assert(read_framebuffer_coverage_rgba16(
        view, 3u, 0u, &framebuffer_view, false, &coverage));
    assert(coverage == 7u);

    // Invalid reads are atomic and RGBA32 remains explicitly unsupported.
    coverage = 5u;
    assert(!read_framebuffer_coverage_rgba16(
        view, 8u, 0u, &framebuffer_view, true, &coverage));
    assert(coverage == 5u);
    assert(!read_framebuffer_coverage_rgba16(
        view, 0u, 0u, nullptr, true, &coverage));
    assert(coverage == 5u);

    // The combined loader transfers both memory color and coverage atomically.
    image.size = 2u;
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    RdpBlenderInputs blender{};
    blender.memory_alpha = 19;
    assert(read_framebuffer_pixel_and_coverage_into_blender_memory(
        view, 3u, 0u, &framebuffer_view, true, &blender));
    assert(blender.memory.r == 16 && blender.memory.g == 41 &&
           blender.memory.b == 57);
    assert(blender.memory_alpha == (3 << 5));
    BlenderCycleSelectors memory_coverage_selector{};
    memory_coverage_selector.b = 1u;
    RdpBlenderCycleInputs resolved_memory{};
    assert(resolve_rdp_blender_cycle_inputs(
        memory_coverage_selector, 0u, blender, &resolved_memory));
    assert(resolved_memory.b == (3 << 5));
    assert(!read_framebuffer_pixel_and_coverage_into_blender_memory(
        view, 8u, 0u, &framebuffer_view, true, &blender));
    assert(blender.memory_alpha == (3 << 5));

    image.size = 3u;
    image.address = 0x100u;
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    assert(!read_framebuffer_coverage_rgba16(
        view, 0u, 0u, &framebuffer_view, true, &coverage));
    assert(coverage == 5u);
}

void test_framebuffer_blender_row_transaction() {
    std::vector<uint8_t> rdram(512u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 2u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));
    assert(memory.write_z(8u, 1000u, 8u));
    assert(memory.write_z(16u, 1100u, 16u));

    RdpBlenderModeState mode{};
    mode.cycle_type = 1u;
    mode.cycle[0].p = 0u;
    mode.cycle[0].m = 1u;
    mode.cycle[0].a = 0u;
    mode.cycle[0].b = 1u;
    mode.cycle[1] = mode.cycle[0];
    mode.color_on_cvg = true;

    RdpBlenderModePixelInput pixels[2]{};
    for (uint16_t i = 0; i < 2u; ++i) {
        pixels[i].pixel.color = CombineCycleResult{80 + i, 90 + i, 100 + i, 200};
        pixels[i].pixel.coverage = 4u;
        pixels[i].pixel.blender_alpha = 200u;
        pixels[i].pixel.framebuffer_coverage = static_cast<uint8_t>(4u + i);
        pixels[i].pixel.covered = true;
        pixels[i].pixel.blend_enable = true;
        pixels[i].blender_inputs.memory = CombineRgba(200, 160, 120, 0);
        pixels[i].blender_inputs.memory_alpha = 160;
        pixels[i].z_address = 8u + static_cast<uint32_t>(i) * 8u;
        pixels[i].pixel_delta_z = 12u;
    }

    RdpBlenderShiftHistory history{};
    RdpBlenderPipelineResult output[2]{};
    assert(blend_and_write_rdp_pixel_row_rgba16(
        view, 2u, 0u, pixels, 2u, mode, &memory, true,
        &history, output));
    assert(output[0].cycle_count == 2u && output[1].cycle_count == 2u);
    assert(history.previous_rawdzmem == rdp_dz_encode_4(16u));

    for (uint16_t i = 0; i < 2u; ++i) {
        Rgba8 color{};
        uint8_t coverage = 0u;
        assert(read_framebuffer_pixel(view, i, 2u, &color));
        assert(read_framebuffer_coverage_rgba16(
            view, i, 2u, &memory, true, &coverage));
        // This writer test supplies the same prepared memory RGB to both
        // pixels; per-pixel framebuffer-memory loading has its own test.
        if (i == 0u) {
            assert(color.r == 206u && color.g == 165u && color.b == 123u);
        } else {
            assert(color.r == 99u && color.g == 82u && color.b == 57u);
        }
        assert(coverage == static_cast<uint8_t>(4u + i));
    }

    // Uncovered span positions are skipped: no Blender call, framebuffer
    // write, output cycle, or Delta-Z history advance for pixel one.
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 3u, Rgba8{200u, 160u, 120u, 0u}, &memory, 3u));
    RdpBlenderModePixelInput sparse[2] = {pixels[0], pixels[1]};
    sparse[1].pixel.covered = false;
    RdpBlenderPipelineResult sparse_output[2]{};
    RdpBlenderShiftHistory sparse_history{};
    sparse_history.previous_rawdzmem = 3u;
    assert(process_rdp_blender_framebuffer_row_rgba16(
        view, 3u, 0u, sparse, 2u, mode, &memory, true, true,
        &sparse_history, sparse_output));
    assert(sparse_output[0].cycle_count == 2u);
    assert(sparse_output[1].cycle_count == 0u);
    assert(sparse_history.previous_rawdzmem == rdp_dz_encode_4(8u));
    Rgba8 covered_color{};
    Rgba8 uncovered_color{};
    assert(read_framebuffer_pixel(view, 0u, 3u, &covered_color));
    assert(read_framebuffer_pixel(view, 1u, 3u, &uncovered_color));
    assert(covered_color.r == 206u && covered_color.g == 165u &&
           covered_color.b == 123u);
    assert(uncovered_color.r == 0u && uncovered_color.g == 0u &&
           uncovered_color.b == 0u);

    // The first pixel is addressable but the second pixel crosses the end of
    // RDRAM. Preflight must reject the row before modifying the first pixel.
    FramebufferView edge_view = view;
    edge_view.address = 510u;
    const size_t edge_high = rdram_host_byte_offset(510u);
    const size_t edge_low = rdram_host_byte_offset(511u);
    rdram[edge_high] = 0xa5u;
    rdram[edge_low] = 0x5au;
    RdpBlenderPipelineResult edge_output[2]{};
    edge_output[0].cycle_count = 6u;
    edge_output[1].cycle_count = 9u;
    RdpBlenderShiftHistory edge_history{};
    edge_history.previous_rawdzmem = 4u;
    assert(!blend_and_write_rdp_pixel_row_rgba16(
        edge_view, 0u, 0u, pixels, 2u, mode, &memory, true,
        &edge_history, edge_output));
    assert(rdram[edge_high] == 0xa5u && rdram[edge_low] == 0x5au);
    assert(edge_output[0].cycle_count == 6u &&
           edge_output[1].cycle_count == 9u);
    assert(edge_history.previous_rawdzmem == 4u);
}

void test_framebuffer_blender_memory_row_load() {
    std::vector<uint8_t> rdram(256u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 2u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{200u, 160u, 120u, 0u}, &memory, 3u));
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 1u, 0u, Rgba8{100u, 80u, 60u, 0u}, &memory, 5u));

    RdpBlenderModePixelInput pixels[2]{};
    pixels[0].pixel.color = CombineCycleResult{10, 20, 30, 40};
    pixels[0].pixel.covered = true;
    pixels[0].z_address = 8u;
    pixels[0].pixel_delta_z = 12u;
    pixels[0].blender_inputs.pixel = CombineRgba(50, 60, 70, 80);
    pixels[1].pixel.color = CombineCycleResult{90, 100, 110, 120};
    pixels[1].pixel.covered = true;
    pixels[1].z_address = 16u;
    pixels[1].pixel_delta_z = 20u;
    pixels[1].blender_inputs.pixel = CombineRgba(130, 140, 150, 160);

    assert(read_framebuffer_blender_memory_row_rgba16(
        view, 0u, 0u, &memory, true, pixels, 2u));
    assert(pixels[0].blender_inputs.memory.r == 206 &&
           pixels[0].blender_inputs.memory.g == 165 &&
           pixels[0].blender_inputs.memory.b == 123);
    assert(pixels[0].blender_inputs.memory_alpha == (3 << 5));
    assert(pixels[1].blender_inputs.memory.r == 99 &&
           pixels[1].blender_inputs.memory.g == 82 &&
           pixels[1].blender_inputs.memory.b == 57);
    assert(pixels[1].blender_inputs.memory_alpha == (5 << 5));

    // With image-read disabled, memory coverage is forced to full (7).
    assert(read_framebuffer_blender_memory_row_rgba16(
        view, 0u, 0u, &memory, false, pixels, 2u));
    assert(pixels[0].blender_inputs.memory_alpha == 224);
    assert(pixels[1].blender_inputs.memory_alpha == 224);

    // Invalid range/read requests leave all per-pixel Blender state untouched.
    const RdpBlenderModePixelInput before[2] = {pixels[0], pixels[1]};
    assert(!read_framebuffer_blender_memory_row_rgba16(
        view, 0u, 1u, &memory, true, pixels, 2u));
    assert(pixels[0].blender_inputs.memory.r ==
           before[0].blender_inputs.memory.r);
    assert(pixels[1].blender_inputs.memory.r ==
           before[1].blender_inputs.memory.r);
    assert(pixels[0].pixel.color.r == before[0].pixel.color.r);
    assert(pixels[1].z_address == before[1].z_address);    
    // A later uncovered sample may point beyond the end of RDRAM; the row
    // loader must not read memory for it.
    ImageState edge_image = image;
    edge_image.width = 2u;
    edge_image.address = 254u;
    FramebufferView edge_view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), edge_image, &edge_view));
    RdpBlenderModePixelInput sparse[2]{};
    sparse[0].pixel.covered = true;
    sparse[0].blender_inputs.memory.r = 11;
    sparse[1].pixel.covered = false;
    sparse[1].blender_inputs.memory.r = 77;
    assert(read_framebuffer_blender_memory_row_rgba16(
        edge_view, 0u, 0u, &memory, true, sparse, 2u));
    assert(sparse[0].blender_inputs.memory_alpha == 0);
    assert(sparse[1].blender_inputs.memory.r == 77);
}

void test_rdp_blender_framebuffer_row_pipeline() {
    std::vector<uint8_t> rdram(256u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 2u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));
    assert(memory.write_z(8u, 1000u, 8u));
    assert(memory.write_z(16u, 1100u, 16u));

    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{200u, 160u, 120u, 0u}, &memory, 3u));
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 1u, 0u, Rgba8{100u, 80u, 60u, 0u}, &memory, 5u));

    RdpBlenderModeState mode{};
    mode.cycle_type = 1u;
    mode.cycle[0].p = 0u;
    mode.cycle[0].m = 1u;
    mode.cycle[0].a = 0u;
    mode.cycle[0].b = 1u;
    mode.cycle[1] = mode.cycle[0];
    mode.color_on_cvg = true;

    RdpBlenderModePixelInput pixels[2]{};
    for (uint16_t i = 0; i < 2u; ++i) {
        pixels[i].pixel.color = CombineCycleResult{80 + i, 90 + i, 100 + i, 200};
        pixels[i].pixel.coverage = 4u;
        pixels[i].pixel.blender_alpha = 200u;
        pixels[i].pixel.framebuffer_coverage = static_cast<uint8_t>(4u + i);
        pixels[i].pixel.covered = true;
        pixels[i].pixel.blend_enable = true;
        pixels[i].z_address = 8u + static_cast<uint32_t>(i) * 8u;
        pixels[i].pixel_delta_z = 12u;
        // No memory color/coverage is supplied: the pipeline loads it itself.
        pixels[i].blender_inputs.memory = CombineRgba(1, 2, 3, 4);
        pixels[i].blender_inputs.memory_alpha = 0;
        pixels[i].blender_inputs.pixel = CombineRgba(9, 9, 9, 9);
    }

    RdpBlenderShiftHistory history{};
    RdpBlenderPipelineResult output[2]{};
    assert(process_rdp_blender_framebuffer_row_rgba16(
        view, 0u, 0u, pixels, 2u, mode, &memory, true, true,
        &history, output));
    assert(output[0].cycle_count == 2u && output[1].cycle_count == 2u);
    assert(history.previous_rawdzmem == rdp_dz_encode_4(16u));
    assert(pixels[0].blender_inputs.memory.r == 206 &&
           pixels[0].blender_inputs.memory.g == 165 &&
           pixels[0].blender_inputs.memory.b == 123);
    assert(pixels[0].blender_inputs.memory_alpha == (3 << 5));
    assert(pixels[1].blender_inputs.memory_alpha == (5 << 5));

    for (uint16_t i = 0; i < 2u; ++i) {
        Rgba8 color{};
        uint8_t coverage = 0u;
        assert(read_framebuffer_pixel(view, i, 0u, &color));
        assert(read_framebuffer_coverage_rgba16(
            view, i, 0u, &memory, true, &coverage));
        assert(color.r == 206u && color.g == 165u && color.b == 123u);
        assert(coverage == static_cast<uint8_t>(4u + i));
    }

    // An invalid second pixel must not update the caller inputs, history,
    // outputs, or the first pixel's framebuffer bytes.
    RdpBlenderModePixelInput invalid[2] = {pixels[0], pixels[1]};
    invalid[1].pixel.covered = false;
    const int32_t memory_red_before = pixels[0].blender_inputs.memory.r;
    const uint8_t history_before = history.previous_rawdzmem;
    RdpBlenderPipelineResult unchanged[2]{};
    unchanged[0].cycle_count = 7u;
    unchanged[1].cycle_count = 8u;
    assert(!process_rdp_blender_framebuffer_row_rgba16(
        view, 0u, 0u, invalid, 2u, mode, &memory, true, true,
        &history, unchanged));
    assert(pixels[0].blender_inputs.memory.r == memory_red_before);
    assert(history.previous_rawdzmem == history_before);
    assert(unchanged[0].cycle_count == 7u && unchanged[1].cycle_count == 8u);
    Rgba8 still_stored{};
    assert(read_framebuffer_pixel(view, 0u, 0u, &still_stored));
    assert(still_stored.r == 206u && still_stored.g == 165u &&
           still_stored.b == 123u);
}

void test_rdp_triangle_scanline_end_to_end() {
    std::vector<uint8_t> rdram(256u, 0u);
    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));

    RdpState state{};
    state.color_image.format = 0u;
    state.color_image.size = 2u;
    state.color_image.width = 1u;
    state.color_image.address = 0x40u;
    state.depth_address = 8u;
    state.depth_mode.z_mode = static_cast<uint8_t>(RdpZMode::Opaque);
    state.depth_mode.z_source_primitive = true;
    state.depth_mode.z_compare_enable = true;
    state.depth_mode.z_update_enable = true;
    state.primitive_z_15 = 100u;
    state.primitive_delta_z = 8u;
    state.blender_mode.cycle_type = 0u;
    state.blender_mode.cvg_dest = 0u;
    state.blender_mode.antialias_enable = true;
    state.blender_mode.image_read_enable = true;
    state.blender_mode.cvg_times_alpha = true;
    state.blender_mode.alpha_cvg_select = true;
    state.blender_mode.cycle[0].p = 0u;
    state.blender_mode.cycle[0].m = 1u;
    state.blender_mode.cycle[0].a = 0u;
    state.blender_mode.cycle[0].b = 1u;
    CombineCycleSelectors& combine_cycle = state.combine_mode.cycle[1];
    combine_cycle.rgb_a = 4u;
    combine_cycle.rgb_b = 8u;
    combine_cycle.rgb_c = 6u;
    combine_cycle.rgb_d = 7u;
    combine_cycle.alpha_a = 4u;
    combine_cycle.alpha_b = 7u;
    combine_cycle.alpha_c = 0u;
    combine_cycle.alpha_d = 7u;

    FramebufferView view{};
    assert(create_framebuffer_view(
        rdram.data(), rdram.size(), state.color_image, &view));
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{200u, 160u, 120u, 0u}, &memory, 3u));
    assert(memory.write_z(8u, 830u, 4u));

    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
    }
    TriangleEdgeSetup edges{};
    edges.yh = 0; edges.ym = 4; edges.yl = 8;
    TriangleDepthCoefficients depth{};
    depth.z = 0x00100000;
    depth.dzdx = 0x00040000;
    CombineInputs pixel_inputs[1]{};
    pixel_inputs[0].shade = CombineRgba(0x20, 0x40, 0x60, 0x80);
    pixel_inputs[0].scale = CombineRgba(255, 255, 255, 0);
    pixel_inputs[0].lod_fraction = 255;

    RdpBlenderInputs blender_sources[1]{};
    blender_sources[0].blend_register = CombineRgba(20, 30, 40, 255);
    blender_sources[0].fog_register = CombineRgba(5, 10, 15, 255);
    blender_sources[0].shade = CombineRgba(0x20, 0x40, 0x60, 0x80);

    RdpBlenderShiftHistory history{};
    RdpBlenderPipelineResult output[1]{};
    assert(rasterize_rdp_triangle_blender_row_rgba16(
        view, spans, 1u, edges, depth, 0, nullptr, state,
        pixel_inputs, &memory, 0u, blender_sources, &history, output));

    assert(output[0].cycle_count == 1u);
    assert(output[0].cycle[0].weight_a == 8u);
    assert(history.previous_rawdzmem == rdp_dz_encode_4(4u));

    Rgba8 final_color{};
    uint8_t final_coverage = 0u;
    uint32_t stored_z = 0u;
    uint16_t stored_delta_z = 0u;
    assert(read_framebuffer_pixel(view, 0u, 0u, &final_color));
    assert(read_framebuffer_coverage_rgba16(
        view, 0u, 0u, &memory, true, &final_coverage));
    assert(memory.read_z(8u, &stored_z, &stored_delta_z));
    assert(final_coverage == 7u);
    assert(stored_delta_z == 8u);

    // A Blender selector failure happens after the Z test, but deferred
    // writeback keeps both framebuffer and depth memory unchanged.
    RdpState invalid_state = state;
    invalid_state.blender_mode.cycle[0].p = 4u;
    const RdpBlenderPipelineResult output_before = output[0];
    const uint8_t history_before = history.previous_rawdzmem;
    const uint8_t framebuffer_r_before = final_color.r;
    assert(!rasterize_rdp_triangle_blender_row_rgba16(
        view, spans, 1u, edges, depth, 0, nullptr, invalid_state,
        pixel_inputs, &memory, 0u, blender_sources, &history, output));
    assert(history.previous_rawdzmem == history_before);
    assert(output[0].cycle_count == output_before.cycle_count);
    assert(output[0].cycle[0].color.r == output_before.cycle[0].color.r);
    assert(read_framebuffer_pixel(view, 0u, 0u, &final_color));
    assert(final_color.r == framebuffer_r_before);
    assert(memory.read_z(8u, &stored_z, &stored_delta_z));
    assert(stored_delta_z == 8u);
}

void test_rdp_triangle_to_blender_framebuffer_row() {
    std::vector<uint8_t> rdram(256u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 1u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));

    // Framebuffer currently holds coverage 3. Z memory has already been
    // updated to Delta-Z 8, but the triangle result captured old Delta-Z 4.
    assert(write_framebuffer_pixel_and_coverage_rgba16(
        view, 0u, 0u, Rgba8{200u, 160u, 120u, 0u}, &memory, 3u));
    assert(memory.write_z(8u, 800u, 8u));

    RdpPixelResult triangle_pixel{};
    triangle_pixel.color = CombineCycleResult{80, 90, 100, 128};
    triangle_pixel.coverage = 4u;
    triangle_pixel.blender_alpha = 128u;
    triangle_pixel.framebuffer_coverage = 5u;
    triangle_pixel.covered = true;
    triangle_pixel.blend_enable = true;
    triangle_pixel.z_address = 8u;
    triangle_pixel.pixel_delta_z = 8u;
    triangle_pixel.raw_memory_delta_z = rdp_dz_encode_4(4u);
    triangle_pixel.raw_memory_delta_z_valid = true;

    RdpBlenderInputs sources{};
    sources.pixel = CombineRgba(1, 2, 3, 4);
    sources.shade = CombineRgba(10, 20, 30, 255);

    RdpBlenderModeState mode{};
    mode.cycle_type = 0u;
    mode.cycle[0].p = 0u;
    mode.cycle[0].m = 1u;
    mode.cycle[0].a = 0u;
    mode.cycle[0].b = 1u; // Memory coverage enables the special shifter path.

    RdpBlenderShiftHistory history{};
    RdpBlenderPipelineResult output[1]{};
    assert(process_rdp_blender_triangle_row_rgba16(
        view, 0u, 0u, &triangle_pixel, &sources, 1u, mode, &memory,
        true, true, &history, output));
    assert(output[0].cycle_count == 1u);
    // dzpixenc=3 and saved old rawdzmem=2 gives shift_a=1.
    // Rereading the already-updated memory value 8 would give shift_a=0.
    assert(output[0].cycle[0].weight_a == 8u);
    assert(history.previous_rawdzmem == rdp_dz_encode_4(4u));

    Rgba8 result{};
    uint8_t stored_coverage = 0u;
    assert(read_framebuffer_pixel(view, 0u, 0u, &result));
    assert(read_framebuffer_coverage_rgba16(
        view, 0u, 0u, &memory, true, &stored_coverage));
    assert(stored_coverage == 5u);
    assert(result.r >= 0u && result.g >= 0u && result.b >= 0u);
}

void test_framebuffer_view_rejects_unsupported_images() {
    std::vector<uint8_t> rdram(64, 0);
    ImageState image{};
    image.width = 8;
    image.address = 0;
    FramebufferView view{};

    image.format = 3;
    image.size = 2;
    assert(!create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    image.format = 0;
    image.size = 1;
    assert(!create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    image.size = 2;
    image.width = 0;
    assert(!create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    image.width = 8;
    image.address = 64;
    assert(!create_framebuffer_view(rdram.data(), rdram.size(), image, &view));
    assert(!create_framebuffer_view(nullptr, rdram.size(), image, &view));
    assert(!create_framebuffer_view(rdram.data(), rdram.size(), image, nullptr));
}

} // namespace


void test_rdp_depth_state_commands() {
    RdpState state{};
    const uint32_t primitive_depth[] = {0x2e000000u, 0x92345678u};
    assert(apply_state_command(CommandView{0x2e, primitive_depth, 2}, &state) ==
           StateCommandResult::Applied);
    assert(state.primitive_z_15 == 0x1234u);
    assert(state.primitive_delta_z == 0x5678u);

    const uint32_t modes[] = {0x2f000000u, (2u << 10u) | (1u << 5u) |
                                                (1u << 4u) | (1u << 2u)};
    assert(apply_state_command(CommandView{0x2f, modes, 2}, &state) ==
           StateCommandResult::Applied);
    assert(state.depth_mode.z_mode == 2u);
    assert(state.depth_mode.z_update_enable);
    assert(state.depth_mode.z_compare_enable);
    assert(state.depth_mode.z_source_primitive);
    assert(state.other_modes_low == modes[1]);
}


void test_rdp_primitive_z_conversion() {
    uint32_t z = 123u;
    assert(rdp_primitive_z_to_internal_0_15_3(0u, &z));
    assert(z == 0u);
    assert(rdp_primitive_z_to_internal_0_15_3(1u, &z));
    assert(z == 8u); // primitive fractional bits are zero
    assert(rdp_primitive_z_to_internal_0_15_3(0x7fffu, &z));
    assert(z == 0x3fff8u);
    z = 123u;
    assert(!rdp_primitive_z_to_internal_0_15_3(0x8000u, &z));
    assert(z == 123u);
    assert(!rdp_primitive_z_to_internal_0_15_3(0u, nullptr));
}

void test_rdp_pixel_z_source_selection() {
    uint32_t selected = 0xdeadbeefu;

    // Primitive source ignores the triangle candidate and converts 15-bit Z
    // to 0.15.3 with zero fractional bits.
    assert(rdp_select_pixel_z_source(true, 0x1234u, 0x3ffffu, false, &selected));
    assert(selected == (0x1234u << 3u));

    // Pixel source accepts only a caller-certified internal 0.15.3 value.
    assert(rdp_select_pixel_z_source(false, 0u, 0x12345u, true, &selected));
    assert(selected == 0x12345u);

    selected = 0xdeadbeefu;
    assert(!rdp_select_pixel_z_source(false, 0u, 0x12345u, false, &selected));
    assert(selected == 0xdeadbeefu); // rejected input is transactional
    assert(!rdp_select_pixel_z_source(false, 0u, 0x40000u, true, &selected));
    assert(selected == 0xdeadbeefu);
    assert(!rdp_select_pixel_z_source(true, 0x8000u, 0u, false, &selected));
    assert(selected == 0xdeadbeefu);
    assert(!rdp_select_pixel_z_source(true, 0u, 0u, false, nullptr));
}

void test_rdp_interpolated_z_coverage_correction() {
    uint32_t z = 0xdeadbeefu;

    // Full coverage uses the uncorrected 22-bit sample divided by eight.
    assert(rdp_correct_interpolated_z_coverage_16_16(
        0x00100000, 8u, 0, 0, 0x00040000, 0, &z));
    assert(z == 128u);

    // Partial coverage applies the X subpixel derivative correction.
    assert(rdp_correct_interpolated_z_coverage_16_16(
        0x00100000, 4u, 1, 0, 0x00040000, 0, &z));
    assert(z == 136u);

    // Signed derivative correction is retained for partial coverage.
    assert(rdp_correct_interpolated_z_coverage_16_16(
        0x00100000, 4u, 1, 0, -0x00040000, 0, &z));
    assert(z == 120u);

    // Hardware correction saturates one overflow class and wraps the other.
    assert(rdp_correct_interpolated_z_coverage_16_16(
        0x80000000, 8u, 0, 0, 0, 0, &z));
    assert(z == kRdpZMax);
    assert(rdp_correct_interpolated_z_coverage_16_16(
        0x40000000, 8u, 0, 0, 0, 0, &z));
    assert(z == 0x20000u);

    z = 0xdeadbeefu;
    assert(!rdp_correct_interpolated_z_coverage_16_16(
        0, 9u, 0, 0, 0, 0, &z));
    assert(z == 0xdeadbeefu);
    assert(!rdp_correct_interpolated_z_coverage_16_16(
        0, 8u, 0, 0, 0, 0, nullptr));
}

void test_rdp_depth_codec() {
    uint16_t encoded = 0xffffu;
    uint32_t decoded = 0;
    const uint32_t samples[] = {
        0x00000u, 0x007ffu, 0x1ffffu, 0x20000u,
        0x2ffffu, 0x30000u, 0x37fffu, 0x38000u,
        0x3bfffu, 0x3c000u, 0x3dfffu, 0x3e000u,
        0x3efffu, 0x3f000u, 0x3f7ffu, 0x3f800u, 0x3ffffu
    };
    for (uint32_t z : samples) {
        assert(rdp_z_encode_14(z, &encoded));
        assert(encoded <= kRdpZStoredMax);
        assert(rdp_z_decode_14(encoded, &decoded));
        assert(decoded <= z);
    }

    uint16_t previous_code = 0;
    for (uint32_t z = 0; z <= kRdpZMax; ++z) {
        assert(rdp_z_encode_14(z, &encoded));
        assert(encoded >= previous_code);
        previous_code = encoded;
        assert(rdp_z_decode_14(encoded, &decoded));
        const uint32_t exponent = (encoded >> 11u) & 7u;
        const uint32_t max_step = exponent >= 6u ? 1u : (64u >> exponent);
        assert(decoded <= z);
        assert((z - decoded) < max_step);
    }
    assert(rdp_z_encode_14(0x3ffffu, &encoded));
    assert(encoded == 0x3fffu);
    assert(rdp_z_decode_14(encoded, &decoded));
    assert(decoded == 0x3ffffu);

    encoded = 0x1234u;
    assert(!rdp_z_encode_14(0x40000u, &encoded));
    assert(encoded == 0x1234u);
    decoded = 0x123456u;
    assert(!rdp_z_decode_14(0x4000u, &decoded));
    assert(decoded == 0x123456u);
    assert(!rdp_z_encode_14(1u, nullptr));
    assert(!rdp_z_decode_14(0u, nullptr));

    assert(rdp_dz_encode_4(0u) == 0u);
    assert(rdp_dz_encode_4(1u) == 0u);
    assert(rdp_dz_encode_4(2u) == 1u);
    assert(rdp_dz_encode_4(3u) == 1u);
    assert(rdp_dz_encode_4(4u) == 2u);
    assert(rdp_dz_encode_4(0x8000u) == 15u);
    assert(rdp_dz_encode_4(0xffffu) == 15u);
    for (uint32_t value = 0; value <= 0xffffu; ++value) {
        uint8_t expected = 0;
        uint32_t remaining = value;
        while (remaining > 1u) {
            remaining >>= 1u;
            ++expected;
        }
        assert(rdp_dz_encode_4(static_cast<uint16_t>(value)) == expected);
    }
    for (uint8_t code = 0; code < 16; ++code)
        assert(rdp_dz_decode_4(code) == static_cast<uint16_t>(1u << code));
    assert(rdp_dz_decode_4(16u) == 0u);
}


void test_rdp_hidden_bits_and_z_word_layout() {
    RdpHiddenBitStore hidden;
    assert(hidden.initialize(5));
    assert(hidden.word_count() == 5);
    uint8_t bits = 0xffu;
    assert(hidden.read(0, &bits) && bits == 0u);
    assert(hidden.write(0, 1u));
    assert(hidden.write(1, 2u));
    assert(hidden.write(2, 3u));
    assert(hidden.write(3, 0u));
    assert(hidden.write(4, 2u));
    assert(hidden.read(0, &bits) && bits == 1u);
    assert(hidden.read(1, &bits) && bits == 2u);
    assert(hidden.read(2, &bits) && bits == 3u);
    assert(hidden.read(3, &bits) && bits == 0u);
    assert(hidden.read(4, &bits) && bits == 2u);
    assert(!hidden.write(5, 1u));
    assert(!hidden.write(0, 4u));
    assert(!hidden.read(5, &bits));
    assert(!hidden.read(0, nullptr));

    uint16_t word = 0;
    uint8_t sideband = 0;
    uint32_t z = 0;
    uint16_t dz = 0;
    assert(rdp_z_pack_word(0x3ffffu, 0xffffu, &word, &sideband));
    assert(word == 0xffffu);
    assert(sideband == 3u);
    assert(rdp_z_unpack_word(word, sideband, &z, &dz));
    assert(z == 0x3ffffu);
    assert(dz == 0x8000u);
    assert(rdp_z_pack_word(0x12345u, 0x0003u, &word, &sideband));
    assert((word & 3u) == 0u);
    assert(sideband == 1u);
    assert(rdp_z_unpack_word(word, sideband, &z, &dz));
    assert(dz == 2u);
    assert(!rdp_z_pack_word(0x40000u, 0u, &word, &sideband));
    assert(!rdp_z_pack_word(0u, 0u, nullptr, &sideband));
    assert(!rdp_z_unpack_word(0u, 4u, &z, &dz));
    assert(!rdp_z_unpack_word(0u, 0u, nullptr, &dz));
}



void test_rdp_depth_memory_rdram_access() {
    std::vector<uint8_t> rdram(64u, 0xa5u);
    const std::vector<uint8_t> initial = rdram;
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));

    // Write two adjacent Z words and ensure their hidden bits do not alias.
    assert(memory.write_z(4u, 0x12340u, 0x0120u));
    assert(memory.write_z(6u, 0x3ffffu, 0x8000u));
    uint32_t z = 0;
    uint16_t dz = 0;
    assert(memory.read_z(4u, &z, &dz));
    assert(z == 0x12340u);
    assert(dz == 0x0100u);
    assert(memory.read_z(6u, &z, &dz));
    assert(z == 0x3ffffu);
    assert(dz == 0x8000u);

    const size_t byte_a = rdram_host_byte_offset(4u);
    const size_t byte_b = rdram_host_byte_offset(5u);
    const size_t byte_c = rdram_host_byte_offset(6u);
    const size_t byte_d = rdram_host_byte_offset(7u);
    for (size_t i = 0; i < rdram.size(); ++i) {
        if (i == byte_a || i == byte_b || i == byte_c || i == byte_d) continue;
        assert(rdram[i] == initial[i]);
    }

    z = 0xabcdefu;
    dz = 0x4321u;
    assert(!memory.read_z(5u, &z, &dz)); // halfword alignment required
    assert(z == 0xabcdefu && dz == 0x4321u);
    assert(!memory.read_z(64u, &z, &dz));
    assert(z == 0xabcdefu && dz == 0x4321u);
    assert(!memory.read_z(4u, nullptr, &dz));
    assert(!memory.write_z(5u, 1u, 1u));
    assert(!memory.write_z(64u, 1u, 1u));
    assert(!memory.write_z(4u, 0x40000u, 1u));

    RdpDepthMemory invalid;
    assert(!invalid.initialize(nullptr, 64u));
    assert(!invalid.initialize(rdram.data(), 3u));
}



void test_rdp_depth_test_and_update_pipeline() {
    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 1000u, 8u));

    RdpZCompareInput pixel{};
    pixel.pixel_z = 900u;
    pixel.pixel_delta_z = 8u;
    pixel.mode = RdpZMode::Opaque;
    pixel.pixel_coverage = 8u;
    pixel.memory_coverage = 0u;
    pixel.compare_enable = true;

    RdpZCompareResult result{};
    assert(rdp_depth_test_and_update(&memory, 8u, pixel, false, &result));
    assert(result.passed);
    uint32_t stored_z = 0;
    uint16_t stored_dz = 0;
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z == 960u); // compressed storage quantizes downward
    assert(stored_dz == 8u);

    assert(rdp_depth_test_and_update(&memory, 8u, pixel, true, &result));
    assert(result.passed);
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z <= pixel.pixel_z && (pixel.pixel_z - stored_z) < 64u);
    assert(stored_dz == 8u);

    // A farther opaque pixel must fail and must not overwrite the stored Z.
    pixel.pixel_z = 2000u;
    assert(rdp_depth_test_and_update(&memory, 8u, pixel, true, &result));
    assert(!result.passed);
    const uint32_t after_reject = stored_z;
    assert(memory.read_z(8u, &stored_z, &stored_dz));
    assert(stored_z == after_reject);

    RdpZCompareResult untouched{};
    untouched.passed = true;
    assert(!rdp_depth_test_and_update(&memory, 9u, pixel, true, &untouched));
    assert(untouched.passed); // invalid address leaves caller output unchanged
}



void test_rdp_delta_z_normalization() {
    assert(rdp_normalize_delta_z(0u) == 1u);
    assert(rdp_normalize_delta_z(1u) == 3u);
    assert(rdp_normalize_delta_z(2u) == 4u);
    assert(rdp_normalize_delta_z(3u) == 4u);
    assert(rdp_normalize_delta_z(0x20u) == 0x40u);
    assert(rdp_normalize_delta_z(0x2000u) == 0x4000u);
    assert(rdp_normalize_delta_z(0x3fffu) == 0x4000u);
    assert(rdp_normalize_delta_z(0x4000u) == 0x8000u);
    assert(rdp_normalize_delta_z(0xffffu) == 0x8000u);
}

void test_rdp_triangle_delta_z_from_gradients() {
    uint16_t delta_z = 0xbeefu;
    assert(rdp_compute_triangle_delta_z_16_16(0, 0, &delta_z));
    assert(delta_z == 1u); // zero gradients still have the RDP minimum

    assert(rdp_compute_triangle_delta_z_16_16(0x00010000, 0, &delta_z));
    assert(delta_z == 3u); // sum == 1 special case
    assert(rdp_compute_triangle_delta_z_16_16(0x00020000, 0, &delta_z));
    assert(delta_z == 4u);
    assert(rdp_compute_triangle_delta_z_16_16(0x00010000, 0x00020000, &delta_z));
    assert(delta_z == 4u); // |dx| + |dy| == 3

    assert(rdp_compute_triangle_delta_z_16_16(-0x00010000, 0, &delta_z));
    assert(delta_z == 1u); // abs15(-1) == 0
    assert(rdp_compute_triangle_delta_z_16_16(-0x00020000, 0, &delta_z));
    assert(delta_z == 3u); // abs15(-2) == 1
    assert(rdp_compute_triangle_delta_z_16_16(0x7fff0000, 0x7fff0000, &delta_z));
    assert(delta_z == 0x8000u); // 16-bit sum wraps into saturation class

    delta_z = 0xbeefu;
    assert(!rdp_compute_triangle_delta_z_16_16(0, 0, nullptr));
    assert(delta_z == 0xbeefu);
}

void test_rdp_pixel_delta_z_source_selection() {
    uint16_t delta_z = 0xbeefu;
    // Primitive mode preserves the raw 16-bit register, including values
    // which are not powers of two and zero.
    assert(rdp_select_pixel_delta_z_source(true, 0x1235u, 0x7fff0000,
                                           0x7fff0000, &delta_z));
    assert(delta_z == 0x1235u);
    assert(rdp_select_pixel_delta_z_source(true, 0u, 0, 0, &delta_z));
    assert(delta_z == 0u);

    // Pixel mode ignores primitive Delta-Z and uses normalized gradients.
    assert(rdp_select_pixel_delta_z_source(false, 0xffffu, 0x00020000,
                                           0x00010000, &delta_z));
    assert(delta_z == 4u);

    delta_z = 0xbeefu;
    assert(!rdp_select_pixel_delta_z_source(false, 0, 0, 0, nullptr));
    assert(delta_z == 0xbeefu);
}


void test_rdp_state_driven_depth_pixel() {
    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 1000u, 8u));

    RdpState state{};
    state.depth_mode.z_mode = static_cast<uint8_t>(RdpZMode::Opaque);
    state.depth_mode.z_compare_enable = true;
    state.depth_mode.z_update_enable = true;
    state.depth_mode.z_source_primitive = true;
    state.primitive_z_15 = 100u;
    state.primitive_delta_z = 0x1235u;

    RdpZCompareResult result{};
    assert(rdp_depth_test_state_pixel(&memory, 8u, state,
                                      0x3ffffu, false, 0, 0,
                                      8u, 0u, true, false, &result));
    assert(result.passed);
    uint32_t stored_z = 0;
    uint16_t stored_delta_z = 0;
    assert(memory.read_z(8u, &stored_z, &stored_delta_z));
    assert(stored_z == 768u); // Z is quantized by the RDP's 14-bit depth codec
    assert(stored_delta_z == 0x1000u);

    state.depth_mode.z_source_primitive = false;
    state.depth_mode.z_update_enable = true;
    assert(!rdp_depth_test_state_pixel(&memory, 8u, state,
                                       700u, false, 0x00020000, 0x00010000,
                                       8u, 0u, true, false, &result));
    assert(rdp_depth_test_state_pixel(&memory, 8u, state,
                                      700u, true, 0x00020000, 0x00010000,
                                      8u, 0u, true, false, &result));
    assert(result.passed);

    result.passed = true;
    assert(!rdp_depth_test_state_pixel(&memory, 8u, state,
                                       700u, true, 0, 0, 0u, 0u,
                                       true, false, &result));
    assert(result.passed);
    state.depth_mode.z_mode = 4u;
    assert(!rdp_depth_test_state_pixel(&memory, 8u, state,
                                       700u, true, 0, 0, 8u, 0u,
                                       true, false, &result));
}

void test_rdp_z_compare_modes() {
    RdpZCompareInput input{};
    RdpZCompareResult result{};

    // Opaque: a close depth can pass without overflow, but overflow demands
    // that the new pixel be strictly in front of the stored one.
    input.pixel_z = 105u; input.memory_z = 100u;
    input.pixel_delta_z = 8u; input.memory_delta_z = 8u;
    input.mode = RdpZMode::Opaque; input.pixel_coverage = 4u;
    input.memory_coverage = 2u;
    assert(rdp_evaluate_z_compare(input, &result));
    assert(result.nearer && result.farther && !result.coverage_overflow);
    assert(result.passed);
    input.memory_coverage = 4u;
    assert(rdp_evaluate_z_compare(input, &result));
    assert(result.coverage_overflow && !result.in_front && !result.passed);

    // Transparent mode rejects even close/overlapping pixels unless they are
    // strictly in front (or the stored depth is the clear/max value).
    input.mode = RdpZMode::Transparent;
    input.pixel_z = 99u; input.memory_z = 100u;
    input.pixel_coverage = 4u; input.memory_coverage = 0u;
    assert(rdp_evaluate_z_compare(input, &result) && result.passed);
    input.pixel_z = 101u;
    assert(rdp_evaluate_z_compare(input, &result) && !result.passed);
    input.memory_z = kRdpZMax;
    assert(rdp_evaluate_z_compare(input, &result) && result.passed);

    // Decal mode requires the depth interval to cross the stored surface and
    // refuses the max-depth sentinel.
    input.mode = RdpZMode::Decal;
    input.pixel_z = 100u; input.memory_z = 100u;
    input.pixel_delta_z = 8u; input.memory_delta_z = 8u;
    assert(rdp_evaluate_z_compare(input, &result) && result.passed);
    input.pixel_z = 300u;
    assert(rdp_evaluate_z_compare(input, &result) && !result.passed);
    input.pixel_z = 100u; input.memory_z = kRdpZMax;
    assert(rdp_evaluate_z_compare(input, &result) && !result.passed);

    // Interpenetrating mode adjusts coverage only when front, far-reaching,
    // and coverage overflow all coincide.
    input.mode = RdpZMode::Interpenetrating;
    input.pixel_z = 80u; input.memory_z = 100u;
    input.pixel_delta_z = 8u; input.memory_delta_z = 1u;
    input.pixel_coverage = 8u; input.memory_coverage = 1u;
    assert(rdp_evaluate_z_compare(input, &result));
    assert(result.in_front && result.farther && result.coverage_overflow);
    assert(result.passed && result.pixel_coverage == 1u);

    // Max depth is always accepted by opaque/interpenetrating/transparent,
    // while compare-disabled mode never rejects and still reports AA blend.
    input.mode = RdpZMode::Opaque;
    input.memory_z = kRdpZMax;
    assert(rdp_evaluate_z_compare(input, &result) && result.passed);
    input.compare_enable = false;
    input.antialias_enable = true;
    input.force_blend = false;
    input.pixel_coverage = 3u; input.memory_coverage = 1u;
    assert(rdp_evaluate_z_compare(input, &result));
    assert(result.passed && !result.coverage_overflow && result.blend_enable);

    RdpZCompareInput invalid = input;
    invalid.pixel_delta_z = 0x1235u; // primitive Delta-Z may be any 16-bit value
    assert(rdp_evaluate_z_compare(invalid, &result));
    invalid = input; invalid.mode = static_cast<RdpZMode>(4u);
    assert(!rdp_evaluate_z_compare(invalid, &result));
    assert(!rdp_evaluate_z_compare(input, nullptr));
}


void test_triangle_pixel_row_combiner_and_depth_integration() {
    TriangleSubscanlineSpan spans[4]{};
    for (int row = 0; row < 4; ++row) {
        spans[row].valid = true;
        spans[row].left_subpixel = 0;
        spans[row].right_subpixel = 8;
    }

    RdpState state{};
    const uint32_t primitive[] = {0x3a000000u, 0x20406080u};
    assert(apply_state_command(CommandView{0x3a, primitive, 2}, &state) ==
           StateCommandResult::Applied);
    CombineCycleSelectors& cycle = state.combine_mode.cycle[1];
    cycle.rgb_a = 4; cycle.rgb_b = 8; cycle.rgb_c = 6; cycle.rgb_d = 7;
    cycle.alpha_a = 4; cycle.alpha_b = 7; cycle.alpha_c = 0; cycle.alpha_d = 7;

    CombineInputs pixel_inputs[1]{};
    pixel_inputs[0].shade = CombineRgba(0x20, 0x40, 0x60, 0x80);
    pixel_inputs[0].scale = CombineRgba(255, 255, 255, 0);
    pixel_inputs[0].lod_fraction = 255;

    TriangleEdgeSetup edges{};
    edges.yh = 0; edges.ym = 4; edges.yl = 8;
    TriangleDepthCoefficients depth{};
    depth.z = 0x00100000;
    depth.dzdx = 0x00040000;
    const uint8_t memory_coverage[1] = {3};

    // The alpha-to-coverage stage must run before depth comparison. Reducing
    // pixel coverage from eight to four prevents an otherwise false overflow.
    state.blender_mode.cvg_times_alpha = true;
    state.blender_mode.alpha_cvg_select = true;

    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 830u, 4u));
    state.depth_address = 8u;
    state.color_image.width = 1u;
    state.depth_mode.z_mode = static_cast<uint8_t>(RdpZMode::Opaque);
    state.depth_mode.z_source_primitive = true;
    state.depth_mode.z_compare_enable = true;
    state.depth_mode.z_update_enable = false;
    state.primitive_z_15 = 100u;
    state.primitive_delta_z = 8u;

    RdpPixelResult pixels[1]{};
    assert(evaluate_triangle_pixel_row_with_depth(
        spans, 1, edges, depth, 0, nullptr, state, false, pixel_inputs,
        &memory, 0, memory_coverage, true, false, pixels, true));
    assert(pixels[0].covered && pixels[0].coverage == 4u);
    assert(pixels[0].blender_alpha == 128u);
    assert(pixels[0].framebuffer_coverage == 7u);
    assert(pixels[0].blend_enable && !pixels[0].coverage_wrap);
    assert(pixels[0].color.r == 0x20 && pixels[0].color.g == 0x40);
    assert(pixels[0].z_address == 8u);
    assert(pixels[0].pixel_delta_z == 8u);
    assert(pixels[0].pixel_z == 800u);
    assert(pixels[0].raw_memory_delta_z_valid);
    assert(pixels[0].raw_memory_delta_z == rdp_dz_encode_4(4u));
    uint32_t updated_z = 0u;
    uint16_t updated_delta_z = 0u;
    assert(memory.read_z(8u, &updated_z, &updated_delta_z));
    assert(updated_delta_z == 4u);
    // Z is still old until the caller completes Blender/framebuffer output.
    assert(commit_rdp_triangle_z_row(state, &memory, pixels, 1u));
    assert(memory.read_z(8u, &updated_z, &updated_delta_z));
    assert(updated_delta_z == 8u);

    // A farther opaque pixel is rejected by Z and must not be emitted as covered.
    state.primitive_z_15 = 300u;
    pixels[0].covered = true;
    pixels[0].coverage = 8u;
    assert(evaluate_triangle_pixel_row_with_depth(
        spans, 1, edges, depth, 0, nullptr, state, false, pixel_inputs,
        &memory, 0, memory_coverage, true, false, pixels));
    assert(!pixels[0].covered && pixels[0].coverage == 0u);
    assert(pixels[0].framebuffer_coverage == 0u);
    assert(!pixels[0].blend_enable && !pixels[0].coverage_wrap);

    // Invalid color inputs fail before depth processing and preserve output.
    pixels[0].covered = true;
    pixels[0].coverage = 7u;
    assert(!evaluate_triangle_pixel_row_with_depth(
        spans, 1, edges, depth, 0, nullptr, state, false, nullptr,
        &memory, 0, memory_coverage, true, false, pixels));
    assert(pixels[0].covered && pixels[0].coverage == 7u);
}



void test_rdp_blender_automatic_delta_z_shifts() {
    RdpBlenderShiftInputs in{};
    RdpBlenderShiftResult out{};
    in.dzpixenc = 12u;
    in.rawdzmem = 8u;
    in.previous_rawdzmem = 15u;
    in.z_compare_enable = true;
    in.real_blender_shifters_needed = true;
    in.interpixel_blender_shifters_needed = true;
    assert(derive_rdp_blender_shifts(in, &out));
    assert(out.shift_a == 4u && out.shift_b == 0u);
    assert(out.previous_shift_a == 0u && out.previous_shift_b == 3u);
    assert(out.next_previous_rawdzmem == 8u);

    // Without Z compare the RDP assumes encoded memory Delta-Z = 0xf.
    in.z_compare_enable = false;
    in.dzpixenc = 8u;
    assert(derive_rdp_blender_shifts(in, &out));
    assert(out.shift_a == 0u && out.shift_b == 4u);
    assert(out.previous_shift_a == 0u && out.previous_shift_b == 4u);
    assert(out.next_previous_rawdzmem == 0x0fu);

    in.real_blender_shifters_needed = false;
    in.interpixel_blender_shifters_needed = false;
    in.dzpixenc = 15u;
    assert(derive_rdp_blender_shifts(in, &out));
    assert(out.shift_a == 0u && out.shift_b == 0u);

    RdpBlenderShiftResult unchanged{};
    unchanged.shift_a = 3u;
    in.dzpixenc = 16u;
    assert(!derive_rdp_blender_shifts(in, &unchanged));
    assert(unchanged.shift_a == 3u);
    assert(!derive_rdp_blender_shifts(in, nullptr));
}


void test_rdp_blender_shifts_read_z_memory() {
    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 0x1000u, 8u)); // encoded stored Delta-Z = 3

    RdpBlenderShiftResult result{};
    assert(derive_rdp_blender_shifts_for_pixel(
        &memory, 8u, 16u, true, true, true, 2u, &result));
    // Pixel Delta-Z encodes to 4; memory Delta-Z encodes to 3.
    assert(result.shift_a == 1u && result.shift_b == 0u);
    assert(result.previous_shift_a == 2u && result.previous_shift_b == 0u);
    assert(result.next_previous_rawdzmem == 3u);

    // With Z compare disabled, no memory read is required and memory is 0xf.
    assert(derive_rdp_blender_shifts_for_pixel(
        nullptr, 0xffffffffu, 16u, false, true, true, 2u, &result));
    assert(result.shift_a == 0u && result.shift_b == 4u);
    assert(result.previous_shift_a == 0u && result.previous_shift_b == 4u);
    assert(result.next_previous_rawdzmem == 0x0fu);

    result.shift_a = 3u;
    assert(!derive_rdp_blender_shifts_for_pixel(
        &memory, 63u, 16u, true, true, false, 2u, &result));
    assert(result.shift_a == 3u);
    assert(!derive_rdp_blender_shifts_for_pixel(
        nullptr, 8u, 16u, true, true, false, 2u, &result));
}

void test_rdp_blender_shift_history_sequence() {
    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 0x1000u, 8u));  // code 3
    assert(memory.write_z(16u, 0x2000u, 32u)); // code 5

    RdpBlenderShiftHistory history{};
    RdpBlenderShiftResult first{};
    assert(derive_rdp_blender_shifts_for_pixel_with_history(
        &memory, 8u, 16u, true, true, true, &history, &first));
    // The RDP history register starts at zero, then captures this pixel's Z.
    assert(first.previous_shift_a == 4u && first.previous_shift_b == 0u);
    assert(history.previous_rawdzmem == 3u);

    RdpBlenderShiftResult second{};
    assert(derive_rdp_blender_shifts_for_pixel_with_history(
        &memory, 16u, 16u, true, true, true, &history, &second));
    assert(second.previous_shift_a == 1u && second.previous_shift_b == 0u);
    assert(history.previous_rawdzmem == 5u);

    // Failed memory reads must not advance the pipeline register or output.
    second.shift_a = 7u;
    assert(!derive_rdp_blender_shifts_for_pixel_with_history(
        &memory, 63u, 16u, true, true, true, &history, &second));
    assert(history.previous_rawdzmem == 5u && second.shift_a == 7u);

    // Disabling Z compare assumes 0xf and stores that value for the next pixel.
    assert(derive_rdp_blender_shifts_for_pixel_with_history(
        nullptr, 0xffffffffu, 16u, false, true, true, &history, &second));
    assert(history.previous_rawdzmem == 0x0fu);
    history.reset();
    assert(history.previous_rawdzmem == 0u);
}

void test_rdp_blender_integer_equation() {
    RdpBlenderCycleInputs inputs{};
    inputs.p = CombineRgba(100, 80, 40, 210);
    inputs.m = CombineRgba(200, 160, 120, 90);
    inputs.a = 255;
    inputs.b = 0;

    RdpBlenderCycleResult result{};
    assert(evaluate_rdp_blender_cycle(inputs, true, false, &result));
    assert(result.weight_a == 31u && result.weight_b == 0u);
    assert(result.numerator[0] == 3300u);
    assert(result.color.r == 103);
    assert(result.color.a == 210);

    // The first-cycle feedback path uses the raw weighted numerator / 32,
    // not the divider lookup used by the final cycle.
    assert(evaluate_rdp_blender_cycle(inputs, false, true, &result));
    assert(result.color.r == 103 && result.color.g == 82 && result.color.b == 42);

    // Special memory-coverage mode shifts A down and rounds B upward.
    inputs.a = 255;
    inputs.b = 255;
    assert(evaluate_rdp_blender_cycle(inputs, true, false, &result,
                                      true, 1u, 2u));
    assert(result.weight_a == 12u);
    assert(result.weight_b == 7u);
    assert(result.color.r == ((100u * 12u + 200u * 8u) >> 5u));

    // Shifts are four-bit hardware controls; out-of-range values are rejected.
    RdpBlenderCycleResult unchanged{};
    unchanged.color.g = 55;
    assert(!evaluate_rdp_blender_cycle(inputs, false, false, &unchanged,
                                       true, 5u, 0u));
    assert(unchanged.color.g == 55);

    // With A=0 and B=255, the +1 B multiplier selects memory color exactly.
    inputs.a = 0;
    inputs.b = 255;
    assert(evaluate_rdp_blender_cycle(inputs, false, false, &result));
    assert(result.color.r == 200 && result.color.g == 160 && result.color.b == 120);

    RdpBlenderCycleResult untouched{};
    untouched.color.r = 77;
    inputs.a = 256;
    assert(!evaluate_rdp_blender_cycle(inputs, false, false, &untouched));
    assert(untouched.color.r == 77);
    inputs.a = 0;
    inputs.p.r = 256;
    assert(!evaluate_rdp_blender_cycle(inputs, false, false, &untouched));
    assert(untouched.color.r == 77);
    assert(!evaluate_rdp_blender_cycle(inputs, false, false, nullptr));
}
void test_rdp_blender_depth_shift_integration() {
    RdpBlenderCycleInputs inputs{};
    inputs.p = CombineRgba(100, 80, 40, 255);
    inputs.m = CombineRgba(200, 160, 120, 255);
    inputs.a = 255;
    inputs.b = 255;
    RdpBlenderShiftResult shifts{};
    shifts.shift_a = 1u;
    shifts.shift_b = 2u;
    shifts.previous_shift_a = 3u;
    shifts.previous_shift_b = 4u;

    RdpBlenderCycleResult current{};
    assert(evaluate_rdp_blender_cycle_with_depth_shifts(
        inputs, true, false, shifts, &current));
    assert(current.weight_a == 12u && current.weight_b == 7u);

    RdpBlenderCycleResult previous{};
    assert(evaluate_rdp_blender_cycle_with_depth_shifts(
        inputs, true, true, shifts, &previous));
    assert(previous.weight_a == 0u && previous.weight_b == 3u);

    RdpBlenderCycleResult unchanged{};
    unchanged.color.r = 91;
    shifts.previous_shift_a = 5u;
    assert(!evaluate_rdp_blender_cycle_with_depth_shifts(
        inputs, true, true, shifts, &unchanged));
    assert(unchanged.color.r == 91);
}

void test_rdp_blender_pixel_transaction() {
    std::vector<uint8_t> rdram(64u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 0x1000u, 8u));

    RdpBlenderCycleInputs inputs{};
    inputs.p = CombineRgba(100, 80, 40, 255);
    inputs.m = CombineRgba(200, 160, 120, 255);
    inputs.a = 255;
    inputs.b = 255;
    RdpBlenderShiftHistory history{};
    RdpBlenderCycleResult output{};
    output.color.r = 44;

    // A rejected blender input must not commit the candidate Delta-Z history.
    inputs.a = 256;
    assert(!evaluate_rdp_blender_cycle_for_pixel(
        inputs, &memory, 8u, 16u, true, true, true,
        &history, true, false, &output));
    assert(history.previous_rawdzmem == 0u && output.color.r == 44);

    inputs.a = 255;
    assert(evaluate_rdp_blender_cycle_for_pixel(
        inputs, &memory, 8u, 16u, true, true, true,
        &history, true, false, &output));
    assert(history.previous_rawdzmem == 3u);
    RdpBlenderShiftResult expected_shifts{};
    assert(derive_rdp_blender_shifts_for_pixel(
        &memory, 8u, 16u, true, true, true, 0u, &expected_shifts));
    RdpBlenderCycleResult expected_output{};
    assert(evaluate_rdp_blender_cycle_with_depth_shifts(
        inputs, true, false, expected_shifts, &expected_output));
    assert(output.weight_a == expected_output.weight_a);
    assert(output.weight_b == expected_output.weight_b);
    assert(output.color.r == expected_output.color.r);
}

void test_rdp_blender_row_history_transaction() {
    std::vector<uint8_t> rdram(128u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 0x1000u, 8u));
    assert(memory.write_z(10u, 0x1800u, 4u));

    RdpBlenderPixelInput pixels[2]{};
    for (auto& pixel : pixels) {
        pixel.cycle.p = CombineRgba(100, 80, 40, 255);
        pixel.cycle.m = CombineRgba(200, 160, 120, 255);
        pixel.cycle.a = 255;
        pixel.cycle.b = 255;
        pixel.pixel_delta_z = 16u;
    }
    pixels[0].z_address = 8u;
    pixels[1].z_address = 10u;

    RdpBlenderShiftHistory row_history{};
    RdpBlenderCycleResult outputs[2]{};
    assert(evaluate_rdp_blender_cycle_row_for_pixels(
        pixels, 2u, &memory, true, true, true, &row_history,
        true, false, outputs));

    RdpBlenderShiftHistory sequential_history{};
    RdpBlenderCycleResult sequential[2]{};
    assert(evaluate_rdp_blender_cycle_for_pixel(
        pixels[0].cycle, &memory, pixels[0].z_address,
        pixels[0].pixel_delta_z, true, true, true, &sequential_history,
        true, false, &sequential[0]));
    assert(evaluate_rdp_blender_cycle_for_pixel(
        pixels[1].cycle, &memory, pixels[1].z_address,
        pixels[1].pixel_delta_z, true, true, true, &sequential_history,
        true, false, &sequential[1]));
    assert(row_history.previous_rawdzmem == sequential_history.previous_rawdzmem);
    for (uint8_t i = 0; i < 2u; ++i) {
        assert(outputs[i].weight_a == sequential[i].weight_a);
        assert(outputs[i].weight_b == sequential[i].weight_b);
        assert(outputs[i].color.r == sequential[i].color.r);
    }

    // Failure on the second pixel must leave both caller outputs and history untouched.
    pixels[1].cycle.a = 256;
    RdpBlenderShiftHistory unchanged_history{};
    unchanged_history.previous_rawdzmem = 2u;
    RdpBlenderCycleResult unchanged[2]{};
    unchanged[0].color.r = 77;
    unchanged[1].color.r = 88;
    assert(!evaluate_rdp_blender_cycle_row_for_pixels(
        pixels, 2u, &memory, true, true, true, &unchanged_history,
        true, false, unchanged));
    assert(unchanged_history.previous_rawdzmem == 2u);
    assert(unchanged[0].color.r == 77 && unchanged[1].color.r == 88);
}

void test_rdp_blender_mode_decode() {
    RdpBlenderModeState mode{};
    const uint32_t high = (1u << 20u) | 0x000abcdeu;
    const uint32_t low = (2u << 30u) | (1u << 26u) | (3u << 22u) | (2u << 18u) |
        (1u << 28u) | (3u << 24u) | (2u << 20u) | (1u << 16u) |
        (3u << 10u) | (1u << 5u) | (1u << 4u) | (1u << 2u) | (1u << 14u) | (1u << 13u) | (1u << 12u) | (3u << 8u) |
        (1u << 7u) | (1u << 6u) | (1u << 3u) | (1u << 1u) | 1u;
    assert(decode_blender_mode(high, low, &mode));
    assert(mode.cycle_type == 1u);
    assert(mode.cycle[0].p == 2u && mode.cycle[0].a == 1u);
    assert(mode.cycle[0].m == 3u && mode.cycle[0].b == 2u);
    assert(mode.cycle[1].p == 1u && mode.cycle[1].a == 3u);
    assert(mode.cycle[1].m == 2u && mode.cycle[1].b == 1u);
    assert(mode.force_blend && mode.alpha_cvg_select && mode.cvg_times_alpha);
    assert(mode.cvg_dest == 3u && mode.color_on_cvg && mode.image_read_enable);
    assert(mode.antialias_enable && mode.dither_alpha_enable && mode.alpha_compare_enable);
    assert(!decode_blender_mode(high, low, nullptr));
    RdpState state{};
    const uint32_t words[] = {0x2f000000u | (high & 0x00ffffffu), low};
    assert(apply_state_command(CommandView{0x2f, words, 2}, &state) == StateCommandResult::Applied);
    assert(state.blender_mode.cycle[0].p == 2u);
    assert(state.depth_mode.z_mode == 3u);
    assert(state.depth_mode.z_update_enable && state.depth_mode.z_compare_enable);
    assert(state.depth_mode.z_source_primitive);
}

void test_combiner_result_to_blender_pixel_conversion() {
    CombineCycleResult input{};
    input.r = -12;
    input.g = 64;
    input.b = 300;
    input.a = 255;
    CombineRgba output(9, 9, 9, 9);
    assert(convert_combine_result_to_blender_pixel(input, &output));
    assert(output.r == 0 && output.g == 64);
    assert(output.b == 255 && output.a == 255);

    input.r = 12; input.g = 34; input.b = 56; input.a = -1;
    assert(convert_combine_result_to_blender_pixel(input, &output));
    assert(output.r == 12 && output.g == 34);
    assert(output.b == 56 && output.a == 0);
    output.r = 91;
    assert(!convert_combine_result_to_blender_pixel(input, nullptr));
    assert(output.r == 91);
}

void test_rdp_blender_selected_cycle_integration() {
    std::vector<uint8_t> rdram(128u, 0u);
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size()));
    assert(memory.write_z(8u, 0x1000u, 16u));

    RdpBlenderInputs inputs{};
    inputs.pixel = CombineRgba(100, 80, 40, 255);
    inputs.cycle0_blended = CombineRgba(20, 30, 40, 255);
    inputs.memory = CombineRgba(200, 160, 120, 255);
    inputs.blend_register = CombineRgba(1, 2, 3, 255);
    inputs.fog_register = CombineRgba(4, 5, 6, 255);
    inputs.shade = CombineRgba(7, 8, 9, 255);
    inputs.memory_alpha = 0;

    BlenderCycleSelectors selectors{};
    selectors.p = 0; selectors.m = 1; selectors.a = 0; selectors.b = 1;
    RdpBlenderShiftHistory history{};
    RdpBlenderCycleResult result{};
    assert(evaluate_rdp_blender_selected_cycle_for_pixel(
        selectors, 0, inputs, &memory, 8u, 16u, true, true, true,
        &history, true, false, &result));
    RdpBlenderShiftResult expected_shifts{};
    assert(derive_rdp_blender_shifts_for_pixel(
        &memory, 8u, 16u, true, true, true, 0u, &expected_shifts));
    const uint8_t expected_weight_a = static_cast<uint8_t>(
        (31u >> expected_shifts.shift_a) & 0x3cu);
    const uint8_t expected_weight_b = static_cast<uint8_t>(
        (0u >> expected_shifts.shift_b) | 3u);
    assert(result.weight_a == expected_weight_a);
    assert(result.weight_b == expected_weight_b);
    assert(result.numerator[0] == static_cast<uint16_t>(
        100u * expected_weight_a + 200u * (expected_weight_b + 1u)));
    assert(history.previous_rawdzmem == rdp_dz_encode_4(16u));

    // Invalid selector resolution must not mutate the pipeline history or output.
    selectors.p = 4;
    history.previous_rawdzmem = 2u;
    result.color.r = 77;
    assert(!evaluate_rdp_blender_selected_cycle_for_pixel(
        selectors, 0, inputs, &memory, 8u, 16u, true, true, true,
        &history, true, false, &result));
    assert(history.previous_rawdzmem == 2u && result.color.r == 77);
}


void test_framebuffer_coverage_reaches_blender_output() {
    std::vector<uint8_t> rdram(512u, 0u);
    ImageState image{};
    image.format = 0u;
    image.size = 2u;
    image.width = 2u;
    image.address = 0x40u;
    FramebufferView view{};
    assert(create_framebuffer_view(rdram.data(), rdram.size(), image, &view));

    RdpHiddenBitStore hidden_bits;
    assert(hidden_bits.initialize(rdram.size() / 2u));
    RdpDepthMemory memory;
    assert(memory.initialize(rdram.data(), rdram.size(), hidden_bits));

    // The framebuffer stores a distinct memory color and full 3-bit coverage.
    assert(write_framebuffer_pixel(view, 0u, 0u, Rgba8{200u, 160u, 120u, 255u}));
    assert(memory.write_hidden_bits(image.address, 3u));

    RdpBlenderInputs inputs{};
    inputs.pixel = CombineRgba(100, 80, 40, 255);
    inputs.memory = CombineRgba(1, 2, 3, 4);
    assert(read_framebuffer_pixel_and_coverage_into_blender_memory(
        view, 0u, 0u, &memory, true, &inputs));
    assert(inputs.memory.r == 206 && inputs.memory.g == 165 &&
           inputs.memory.b == 123);
    assert(inputs.memory_alpha == 224);

    BlenderCycleSelectors selectors{};
    selectors.p = 0u; // current combiner pixel
    selectors.m = 1u; // framebuffer memory color
    selectors.a = 0u; // current pixel alpha
    selectors.b = 1u; // framebuffer memory coverage
    RdpBlenderShiftHistory history{};
    RdpBlenderCycleResult result{};
    assert(evaluate_rdp_blender_selected_cycle_for_pixel(
        selectors, 0u, inputs, &memory, 0u, 0u, false, false, false,
        &history, true, false, &result));
    assert(result.weight_a != 0u);
    assert(result.weight_b != 0u);
    assert(result.color.r != inputs.pixel.r);

    // Final Blender RGB and the separately resolved 3-bit coverage are
    // committed together through the atomic RGBA16 framebuffer writer.
    RdpPixelResult pixel{};
    pixel.covered = true;
    pixel.framebuffer_coverage = 5u;
    assert(write_rdp_pixel_result_rgba16(
        view, 1u, 0u, pixel, result, &memory));

    Rgba8 stored_color{};
    uint8_t stored_coverage = 0u;
    assert(read_framebuffer_pixel(view, 1u, 0u, &stored_color));
    assert(read_framebuffer_coverage_rgba16(
        view, 1u, 0u, &memory, true, &stored_coverage));
    const auto expand5 = [](uint8_t channel) -> uint8_t {
        const uint8_t five = static_cast<uint8_t>(channel >> 3u);
        return static_cast<uint8_t>((five << 3u) | (five >> 2u));
    };
    assert(stored_color.r == expand5(static_cast<uint8_t>(result.color.r)));
    assert(stored_color.g == expand5(static_cast<uint8_t>(result.color.g)));
    assert(stored_color.b == expand5(static_cast<uint8_t>(result.color.b)));
    assert(stored_coverage == 5u);

    // Invalid pixel state or coverage is rejected before any framebuffer write.
    pixel.framebuffer_coverage = 8u;
    assert(!write_rdp_pixel_result_rgba16(
        view, 0u, 0u, pixel, result, &memory));
    pixel.framebuffer_coverage = 5u;
    pixel.covered = false;
    assert(!write_rdp_pixel_result_rgba16(
        view, 0u, 0u, pixel, result, &memory));

    // Final-cycle helper connects mux resolution, coverage bypass and the
    // atomic framebuffer write in one transactional call.
    pixel.covered = true;
    pixel.framebuffer_coverage = 5u;
    pixel.blend_enable = true;
    pixel.coverage_wrap = false;
    RdpBlenderCycleResult final_output{};
    assert(blend_and_write_rdp_pixel_rgba16(
        view, 0u, 1u, pixel, selectors, 0u, inputs,
        false, true, &memory, &final_output));
    Rgba8 final_color{};
    uint8_t final_coverage = 0u;
    assert(read_framebuffer_pixel(view, 0u, 1u, &final_color));
    assert(read_framebuffer_coverage_rgba16(
        view, 0u, 1u, &memory, true, &final_coverage));
    assert(final_color.r == 206u && final_color.g == 165u &&
           final_color.b == 123u && final_coverage == 5u);

    // Decoded two-cycle mode runs both Blender stages and writes cycle 1.
    RdpBlenderModeState two_cycle_mode{};
    two_cycle_mode.cycle_type = 1u;
    two_cycle_mode.cycle[0] = selectors;
    two_cycle_mode.cycle[1] = selectors;
    two_cycle_mode.color_on_cvg = true;
    RdpBlenderShiftResult no_shifts{};
    RdpBlenderPipelineResult pipeline_output{};
    RdpPixelResult two_cycle_pixel = pixel;
    two_cycle_pixel.covered = true;
    two_cycle_pixel.framebuffer_coverage = 4u;
    assert(blend_and_write_rdp_pixel_rgba16(
        view, 1u, 1u, two_cycle_pixel, two_cycle_mode, inputs,
        no_shifts, &memory, &pipeline_output));
    assert(pipeline_output.cycle_count == 2u);
    Rgba8 two_cycle_color{};
    uint8_t two_cycle_coverage = 0u;
    assert(read_framebuffer_pixel(view, 1u, 1u, &two_cycle_color));
    assert(read_framebuffer_coverage_rgba16(
        view, 1u, 1u, &memory, true, &two_cycle_coverage));
    assert(two_cycle_color.r == 206u && two_cycle_color.g == 165u &&
           two_cycle_color.b == 123u && two_cycle_coverage == 4u);

    // An invalid final pixel leaves the existing framebuffer value untouched.
    pixel.covered = false;
    final_output.color.r = 77;
    Rgba8 before_invalid{};
    assert(read_framebuffer_pixel(view, 1u, 1u, &before_invalid));
    assert(!blend_and_write_rdp_pixel_rgba16(
        view, 1u, 1u, pixel, selectors, 0u, inputs,
        false, false, &memory, &final_output));
    assert(final_output.color.r == 77);
    Rgba8 after_invalid{};
    assert(read_framebuffer_pixel(view, 1u, 1u, &after_invalid));
    assert(after_invalid.r == before_invalid.r &&
           after_invalid.g == before_invalid.g &&
           after_invalid.b == before_invalid.b &&
           after_invalid.a == before_invalid.a);
}

int main() {
    test_framebuffer_coverage_reaches_blender_output();
    test_rdp_blender_selected_cycle_integration();
    test_combiner_result_to_blender_pixel_conversion();
    test_rdp_blender_shifts_read_z_memory();
    test_rdp_blender_shift_history_sequence();
    test_rdp_blender_automatic_delta_z_shifts();
    test_rdp_blender_integer_equation();
    test_rdp_blender_depth_shift_integration();
    test_rdp_blender_pixel_transaction();
    test_rdp_blender_row_history_transaction();
    test_rdp_blender_mode_decode();
    test_rdp_primitive_z_conversion();
    test_rdp_pixel_z_source_selection();
    test_rdp_interpolated_z_coverage_correction();
    test_rdp_depth_codec();
    test_rdp_hidden_bits_and_z_word_layout();
    test_rdp_depth_memory_rdram_access();
    test_rdp_depth_test_and_update_pipeline();
    test_rdp_delta_z_normalization();
    test_rdp_triangle_delta_z_from_gradients();
    test_rdp_pixel_delta_z_source_selection();
    test_rdp_state_driven_depth_pixel();
    test_rdp_z_compare_modes();
    test_rdp_depth_state_commands();
    test_load_tile_rgba16_into_tmem();
    test_fetch_tile_texel_rgba16_from_tmem();
    test_rdp_fill_rectangle_rasterization();
    test_rdp_fill_rectangle_scissor_and_bounds();
    test_framebuffer_fill_color_rgba16_alternates_halves();
    test_framebuffer_fill_color_uses_framebuffer_base_parity();
    test_framebuffer_fill_color_rgba32_direct_word();
    test_framebuffer_rgba16_roundtrip();
    test_framebuffer_rgba32_stride_and_bounds();
    test_framebuffer_read_into_blender_memory_preserves_coverage();
    test_framebuffer_rgba16_color_and_coverage_write();
    test_framebuffer_rgba16_coverage_reads_shared_hidden_bits();
    test_framebuffer_view_rejects_unsupported_images();
    test_framebuffer_blender_row_transaction();
    test_rdp_triangle_to_blender_framebuffer_row();
    test_rdp_triangle_scanline_end_to_end();
    test_framebuffer_blender_memory_row_load();
    test_rdp_blender_framebuffer_row_pipeline();
    test_combine_mode_decode();
    test_combine_equation();
    test_combine_input_resolution();
    test_rdp_pixel_evaluation();
    test_combine_state_evaluation();
    test_combine_cycle_pipeline();
    test_combine_state_color_inputs();
    test_rdp_state_decoder();
    test_blender_cycle_resolves_final_combiner_pixel();
    test_rdp_blender_uses_resolved_pixel_alpha();
    test_rdp_blender_coverage_rules();
    test_rdp_blender_pixel_pipeline();
    test_rdp_blender_two_cycle_pipeline();
    test_rdp_blender_mode_dispatch();
    test_rdp_blender_mode_row_history();
    test_rdp_blender_mode_row_input_preparation();
    test_rdp_blender_selector_resolution();
    test_rdp_coverage_destination_modes();
    test_rdp_coverage_and_alpha_resolution();
    test_rdp_blender_memory_coverage_expansion();
    test_rdp_state_registers();
    test_triangle_packet_sections();
    test_triangle_attribute_interpolation_16_16();
    test_triangle_shade_interpolation_16_16();
    test_triangle_shade_xy_interpolation_16_16();
    test_triangle_shade_subpixel_interpolation_16_16();
    test_triangle_shade_sample_major_edge_interpolation_16_16();
    test_triangle_shade_xh_yh_anchor_evaluation();
    test_triangle_shade_inputs_per_pixel_row();
    test_triangle_shade_to_combiner_row_integration();
    test_triangle_shade_to_rgba8_conversion();
    test_triangle_shade_coefficient_decode();
    test_triangle_depth_sample_interpolation_16_16();
    test_triangle_depth_samples_per_pixel_row();
    test_triangle_corrected_z_row_integration();
    test_triangle_depth_test_row_integration();
    test_triangle_pixel_row_combiner_and_depth_integration();
    test_triangle_depth_coefficient_decode();
    test_triangle_texture_depth_decode_rejections();
    test_triangle_texture_sample_interpolation();
    test_triangle_texture_perspective_divide();
    test_triangle_texture_tile_coordinate_processing();
    test_triangle_edge_setup();
    test_triangle_edge_evaluation();
    test_triangle_scissor_clipping();
    test_triangle_pixel_span_quantization();
    test_triangle_pixel_span_framebuffer_width();
    test_triangle_pixel_span_preparation();
    test_triangle_scanline_span_preparation();
    test_triangle_subpixel_mask_for_pixel();
    test_triangle_coverage_row_rasterization();
    test_triangle_pixel_row_combiner_integration();
    test_triangle_pixel_row_per_pixel_inputs();
    test_triangle_coverage_row_scissor_and_framebuffer();
    test_triangle_coverage_scanline_integration();
    test_triangle_subpixel_coverage_value();
    test_triangle_pixel_coverage_derivatives();
    test_triangle_four_subscanline_setup();
    test_command_decoder();
    test_split_command_accumulation();
    test_multiple_commands_and_callback_stop();
    test_accumulator_capacity();
    test_dma_reader();
    test_xbus_wrap();
    test_dma_to_accumulator_pipeline();
    test_dma_command_pipeline();
    test_dma_rejections();
    return 0;
}
