#pragma once

#include "rdp_command_stream.h"

namespace n64vk { namespace rdp {

class RdpDepthMemory;
struct RdpBlenderInputs;

struct ImageState {
    uint8_t format = 0;
    uint8_t size = 0;
    uint16_t width = 0;
    uint32_t address = 0;
};

struct ScissorState {
    uint16_t xh = 0, yh = 0, xl = 0, yl = 0;
    bool field_enable = false;
    bool odd_line = false;
};

struct TileState {
    uint8_t format = 0, size = 0, tile = 0, palette = 0;
    uint16_t line_words = 0, tmem_words = 0;
    bool clamp_t = false, mirror_t = false, clamp_s = false, mirror_s = false;
    uint8_t mask_t = 0, shift_t = 0, mask_s = 0, shift_s = 0;
};

struct TileBounds {
    uint8_t tile = 0;
    uint16_t sl = 0, tl = 0, sh = 0, th = 0;
};

// Raw N64 RDP color-combiner mux selectors, decoded per cycle.
// These are selector indices only; evaluation of the selected inputs is a later stage.
struct CombineCycleSelectors {
    uint8_t rgb_a = 0, rgb_b = 0, rgb_c = 0, rgb_d = 0;
    uint8_t alpha_a = 0, alpha_b = 0, alpha_c = 0, alpha_d = 0;
};

struct CombineModeState {
    CombineCycleSelectors cycle[2];
};

struct RdpDepthModeState {
    uint8_t z_mode = 0;
    bool z_update_enable = false;
    bool z_compare_enable = false;
    bool z_source_primitive = false;
};

// Blender mux selectors decoded from SetOtherModes. Each selector is two bits.
struct BlenderCycleSelectors { uint8_t p = 0, a = 0, m = 0, b = 0; };
struct RdpBlenderModeState {
    uint8_t cycle_type = 0;
    BlenderCycleSelectors cycle[2];
    bool force_blend = false, alpha_cvg_select = false, cvg_times_alpha = false;
    uint8_t cvg_dest = 0;
    bool color_on_cvg = false, image_read_enable = false, antialias_enable = false;
    bool dither_alpha_enable = false, alpha_compare_enable = false;
};
bool decode_blender_mode(uint32_t high, uint32_t low, RdpBlenderModeState* output);
// Resolves SetOtherModes.cvg_dest: clamp, wrap, zap, or save.
// Coverage values are 3-bit quantities; output is unchanged on invalid input.
bool resolve_rdp_coverage_destination(uint8_t cvg_dest,
                                      uint8_t memory_coverage,
                                      uint8_t pixel_coverage,
                                      bool blend_enable,
                                      uint8_t* output);
// Applies the RDP cvg_times_alpha and alpha_cvg_select stage.
// pixel_coverage is the rasterizer's 0..8 coverage count. combiner_alpha is
// the pre-coverage 0..256 alpha value; 256 represents full-scale alpha.
// Alpha dithering and chroma-key substitution are separate later/adjacent stages.
bool resolve_rdp_coverage_and_alpha(uint8_t pixel_coverage,
                                    uint16_t combiner_alpha,
                                    bool cvg_times_alpha,
                                    bool alpha_cvg_select,
                                    uint8_t* output_coverage,
                                    uint8_t* output_alpha);
 // Applies the 9-bit combiner-alpha clamp table before coverage processing.
 // The raw combiner result is interpreted through its low nine hardware bits.
 bool resolve_rdp_coverage_and_alpha_from_combiner(
     uint8_t pixel_coverage, int32_t combiner_alpha_9bit,
     bool cvg_times_alpha, bool alpha_cvg_select,
     uint8_t* output_coverage, uint8_t* output_alpha);
// Loads the framebuffer's stored 3-bit coverage into the Blender's 8-bit
// memory-alpha representation. With image_read_enable disabled, RDP memory
// coverage defaults to full (7). Input is hidden-bit coverage, not RGBA alpha.
bool set_rdp_blender_memory_coverage(uint8_t stored_coverage,
                                     bool image_read_enable,
                                     RdpBlenderInputs* inputs);

// Inputs used by the RDP's special memory-coverage blender shifters.
// rawdzmem and previous_rawdzmem are the 4-bit encoded values read from Z memory.
struct RdpBlenderShiftInputs {
    uint8_t dzpixenc = 0;
    uint8_t rawdzmem = 0x0f;
    uint8_t previous_rawdzmem = 0x0f;
    bool z_compare_enable = false;
    bool real_blender_shifters_needed = false;
    bool interpixel_blender_shifters_needed = false;
};
struct RdpBlenderShiftResult {
    uint8_t shift_a = 0, shift_b = 0;
    uint8_t previous_shift_a = 0, previous_shift_b = 0;
    uint8_t next_previous_rawdzmem = 0x0f;
};
// Mirrors the RDP depth-comparison shifter rules; caller carries
// next_previous_rawdzmem from pixel to pixel for the pipelined path.
bool derive_rdp_blender_shifts(const RdpBlenderShiftInputs& inputs,
                               RdpBlenderShiftResult* output);

// Reads the current pixel's stored Delta-Z from Z memory and derives the
// special Blender shifters. previous_rawdzmem is carried by the caller across
// adjacent pixels for the RDP's pipelined two-cycle feedback path.
bool derive_rdp_blender_shifts_for_pixel(
    const RdpDepthMemory* memory, uint32_t z_address,
    uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    uint8_t previous_rawdzmem, RdpBlenderShiftResult* output);

// Carries the RDP's pipelined previous-pixel Delta-Z code. Angrylion
// initializes this register to zero and keeps it across span/scanline calls;
// do not reset it at each row or primitive. Reset only with RDP initialization.
struct RdpBlenderShiftHistory {
    uint8_t previous_rawdzmem = 0u;
    void reset() { previous_rawdzmem = 0u; }
};
bool derive_rdp_blender_shifts_for_pixel_with_history(
    const RdpDepthMemory* memory, uint32_t z_address,
    uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, RdpBlenderShiftResult* output);



struct RectangleState {
    uint16_t xh = 0, yh = 0, xl = 0, yl = 0;
};

struct RdpState {
    // 4 KiB RDP texture memory; byte layout follows the renderer's TMEM loader.
    uint8_t tmem[4096] = {};
    CombineModeState combine_mode;
    ImageState color_image;
    ImageState texture_image;
    uint32_t depth_address = 0;
    uint16_t primitive_z_15 = 0;
    uint16_t primitive_delta_z = 0;
    RdpDepthModeState depth_mode;
    RdpBlenderModeState blender_mode;
    ScissorState scissor;
    TileState tiles[8] = {};
    TileBounds tile_bounds[8] = {};
    uint32_t fill_color = 0, fog_color = 0, blend_color = 0;
    uint32_t primitive_color = 0, environment_color = 0;
    uint32_t other_modes_high = 0, other_modes_low = 0;
    uint32_t combine_high = 0, combine_low = 0;
    RectangleState last_rectangle;
    uint32_t commands_applied = 0;
};

enum class StateCommandResult : uint8_t {
    Applied,
    Unsupported,
    InvalidCommand
};

// Applies state-setting commands using the original 64-bit RDP word layout.
// Coordinates remain in unsigned 10.2 fixed-point units; conversion belongs
// to the rasterizer so no precision is lost here.
// Decodes the two-cycle SetCombine mux fields without evaluating colors.
bool decode_combine_mode(uint32_t high, uint32_t low, CombineModeState* output);

// Evaluates one RDP combiner channel using the asymmetric 9-bit A/B/D
// expansion, signed 9-bit C multiplier, rounding, and unscaled D add. The
// result remains unclamped so cycle 0 can feed cycle 1.
bool evaluate_combine_equation(int32_t a, int32_t b, int32_t c,
                               int32_t d, int32_t* output);

struct CombineRgba {
    int32_t r, g, b, a;
    CombineRgba() : r(0), g(0), b(0), a(0) {}
    CombineRgba(int32_t red, int32_t green, int32_t blue, int32_t alpha)
        : r(red), g(green), b(blue), a(alpha) {}
};

// Fetches one nearest-neighbour RGBA16 texel from the selected tile's TMEM.
// Coordinates must already have passed through tile shift/clamp/mask processing.
bool fetch_tile_texel_rgba16(const RdpState& state, uint8_t tile_index,
                             int32_t s_16_16, int32_t t_16_16,
                             CombineRgba* output);

// Inputs to the RDP blender selector stage. Components are 8-bit values
// represented as int32_t; memory_alpha carries the framebuffer alpha/coverage
// value separately because RGBA framebuffer alpha is not always coverage.
struct RdpBlenderInputs {
    CombineRgba pixel;
    CombineRgba cycle0_blended;
    CombineRgba memory;
    CombineRgba blend_register;
    CombineRgba fog_register;
    CombineRgba shade;
    int32_t memory_alpha = 0;
};
struct RdpBlenderCycleInputs {
    CombineRgba p;
    CombineRgba m;
    int32_t a = 0;
    int32_t b = 0;
};
struct RdpBlenderCycleResult {
    CombineRgba color;
    uint16_t numerator[3] = {};
    uint8_t weight_a = 0;
    uint8_t weight_b = 0;
};
struct RdpBlenderTwoCycleResult {
    RdpBlenderCycleResult cycle0;
    RdpBlenderCycleResult cycle1;
};
struct RdpBlenderPipelineResult {
    RdpBlenderCycleResult cycle[2];
    uint8_t cycle_count = 0;
};
// Evaluates the integer RDP blender datapath after mux resolution.
// intermediate_cycle selects the first-cycle feedback path used by 2-cycle mode;
// special coverage/Delta-Z alpha shifts are deliberately handled in a later stage.
bool evaluate_rdp_blender_cycle(const RdpBlenderCycleInputs& inputs,
                               bool force_blend, bool intermediate_cycle,
                               RdpBlenderCycleResult* output,
                               bool special_memory_coverage = false,
                               uint8_t shift_a = 0, uint8_t shift_b = 0);
 // Applies the final-cycle coverage rules around the normal Blender equation.
 // Intermediate cycles always execute the ordinary Blender equation.
 bool evaluate_rdp_blender_cycle_with_coverage_rules(
     const RdpBlenderCycleInputs& inputs, bool force_blend,
     bool intermediate_cycle, bool blend_enable,
     bool color_on_coverage, bool coverage_wrap,
     RdpBlenderCycleResult* output,
     bool special_memory_coverage = false,
     uint8_t shift_a = 0, uint8_t shift_b = 0);
bool evaluate_rdp_blender_cycle_with_depth_shifts(
    const RdpBlenderCycleInputs& inputs, bool force_blend,
    bool intermediate_cycle, const RdpBlenderShiftResult& shifts,
    RdpBlenderCycleResult* output);
bool evaluate_rdp_blender_cycle_for_pixel(
    const RdpBlenderCycleInputs& inputs, const RdpDepthMemory* memory,
    uint32_t z_address, uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, bool force_blend,
    bool intermediate_cycle, RdpBlenderCycleResult* output);

// Evaluates a contiguous pixel run in raster order. History is carried from
// one pixel to the next and committed only if the entire run succeeds.
// Callers keep the same history object across scanlines and primitive spans.
struct RdpBlenderPixelInput {
    RdpBlenderCycleInputs cycle;
    uint32_t z_address = 0u;
    uint16_t pixel_delta_z = 0u;
};
bool evaluate_rdp_blender_cycle_row_for_pixels(
    const RdpBlenderPixelInput* pixels, uint16_t pixel_count,
    const RdpDepthMemory* memory, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, bool force_blend,
    bool intermediate_cycle, RdpBlenderCycleResult* output);
// Resolves one decoded Blender mux set and evaluates it with the pixel's
// Z/Delta-Z shifters. Selector resolution and history updates are atomic.
bool evaluate_rdp_blender_selected_cycle_for_pixel(
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const RdpBlenderInputs& blender_inputs, const RdpDepthMemory* memory,
    uint32_t z_address, uint16_t pixel_delta_z, bool z_compare_enable,
    bool real_blender_shifters_needed,
    bool interpixel_blender_shifters_needed,
    RdpBlenderShiftHistory* history, bool force_blend,
    bool intermediate_cycle, RdpBlenderCycleResult* output);

bool resolve_rdp_blender_cycle_inputs(const BlenderCycleSelectors& selectors,
                                      uint8_t cycle_index,
                                      const RdpBlenderInputs& inputs,
                                      RdpBlenderCycleInputs* output);

struct CombineInputs {
    CombineRgba combined;
    CombineRgba texel0;
    CombineRgba texel1;
    CombineRgba primitive;
    CombineRgba shade;
    CombineRgba environment;
    CombineRgba center;
    CombineRgba scale;
    int32_t k4 = 0, k5 = 0;
    int32_t noise = 0, lod_fraction = 0, primitive_lod_fraction = 0;
};

// Resolves one selector into a channel value. RGB channels are 0=R, 1=G,
// 2=B; alpha is selected independently. Values use the RDP 9-bit domain.
enum class CombineRgbCoefficient : uint8_t { A, B, C, D };
bool resolve_combine_rgb_input(CombineRgbCoefficient coefficient, uint8_t mux,
                               uint8_t channel, int32_t* output,
                               const CombineInputs& inputs);
bool resolve_combine_alpha_input(uint8_t mux, bool coefficient_c,
                                 int32_t* output, const CombineInputs& inputs);

// Copies RDP primitive/environment registers into the corresponding combiner inputs.
// Dynamic inputs (texels, shade, combined, LOD and noise) are left untouched.
bool load_combine_state_colors(const RdpState& state, CombineInputs* inputs);

struct CombineCycleResult {
    int32_t r, g, b, a;
};
bool evaluate_combine_cycle(const CombineCycleSelectors& selectors,
                            const CombineInputs& inputs,
                            CombineCycleResult* output);
bool evaluate_combine_pipeline(const CombineModeState& mode, bool two_cycle,
                               const CombineInputs& inputs,
                               CombineCycleResult* output);

// Loads primitive/environment registers and evaluates the state's decoded combiner.
// Caller supplies per-pixel/dynamic inputs and the already-decoded cycle count.
bool evaluate_combine_state(const RdpState& state, bool two_cycle,
                            const CombineInputs& dynamic_inputs,
                            CombineCycleResult* output);

// Result of evaluating one covered RDP pixel. Color remains in the combiner's
// signed intermediate domain; final blender/framebuffer conversion is separate.
struct RdpPixelResult {
    CombineCycleResult color;
    // Coverage after alpha-to-coverage and depth compare, before cvg_dest.
    uint8_t coverage;
    uint8_t blender_alpha;
    // Three-bit value that will be stored in the framebuffer.
    uint8_t framebuffer_coverage;
    bool covered;
    bool blend_enable;
    bool coverage_wrap;
    // Set by the triangle Z stage for the per-pixel Blender shifters.
    uint32_t z_address = 0u;
    uint16_t pixel_delta_z = 0u;
    uint32_t pixel_z = 0u;
    uint8_t raw_memory_delta_z = 0x0fu;
    bool raw_memory_delta_z_valid = false;
};
struct RdpBlenderModePixelInput {
    RdpPixelResult pixel;
    RdpBlenderInputs blender_inputs;
    uint32_t z_address = 0u;
    uint16_t pixel_delta_z = 0u;
};
// Builds Blender-row inputs from the triangle's depth-tested pixels and
// corresponding non-memory Blender sources. Copies address/Delta-Z metadata.
bool prepare_rdp_blender_mode_pixel_row(
    const RdpPixelResult* pixel_results,
    const RdpBlenderInputs* blender_inputs, uint16_t pixel_count,
    RdpBlenderModePixelInput* output);
bool evaluate_rdp_pixel(const RdpState& state, bool two_cycle,
                        uint8_t coverage, const CombineInputs& dynamic_inputs,
                        RdpPixelResult* output);
// Converts the final signed combiner result through the RDP's 9-bit clamp
// into the 8-bit pixel domain used by the Blender. Intermediate values remain
// unmodified until this explicit boundary.
bool convert_combine_result_to_blender_pixel(
    const CombineCycleResult& input, CombineRgba* output);
// Resolves a Blender cycle using the final combiner pixel while preserving
// all other Blender sources supplied by the caller.
bool resolve_rdp_blender_cycle_from_combiner(
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const CombineCycleResult& combiner_result,
    const RdpBlenderInputs& other_inputs, RdpBlenderCycleInputs* output);
bool resolve_rdp_blender_cycle_from_pixel(
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const RdpPixelResult& pixel_result,
    const RdpBlenderInputs& other_inputs, RdpBlenderCycleInputs* output);
// Resolves one RDP pixel into Blender mux inputs and applies final-cycle
// blend_enable, color_on_cvg and coverage-wrap behavior as one stage.
bool evaluate_rdp_blender_pixel(
    const BlenderCycleSelectors& selectors, uint8_t cycle_index,
    const RdpPixelResult& pixel_result,
    const RdpBlenderInputs& other_inputs,
    bool force_blend, bool intermediate_cycle, bool color_on_coverage,
    RdpBlenderCycleResult* output,
    uint8_t shift_a = 0, uint8_t shift_b = 0);
// Executes cycle 0 as an intermediate blend, feeds its RGB result back as
// cycle 1's pixel source, then applies final-cycle coverage rules.
bool evaluate_rdp_blender_two_cycle_pixel(
    const BlenderCycleSelectors selectors[2],
    const RdpPixelResult& pixel_result,
    const RdpBlenderInputs& other_inputs,
    bool force_blend, bool color_on_coverage,
    const RdpBlenderShiftResult& shifts,
    RdpBlenderTwoCycleResult* output);
// Selects one- or two-cycle Blender execution from SetOtherModes.cycle_type.
// Copy and fill cycle types are rejected here and remain separate pipelines.
bool evaluate_rdp_blender_mode_pixel(
    const RdpBlenderModeState& mode,
    const RdpPixelResult& pixel_result,
    const RdpBlenderInputs& other_inputs,
    const RdpBlenderShiftResult& shifts,
    RdpBlenderPipelineResult* output);
// Executes a complete row while carrying the RDP's pipelined previous-pixel
// Delta-Z register. Outputs and history are committed only if every pixel succeeds.
bool evaluate_rdp_blender_mode_row_for_pixels(
    const RdpBlenderModePixelInput* pixels, uint16_t pixel_count,
    const RdpBlenderModeState& mode, const RdpDepthMemory* depth_memory,
    bool z_compare_enable, RdpBlenderShiftHistory* history,
    RdpBlenderPipelineResult* output);


// Loads an RGBA16 LoadTile packet into the selected tile's TMEM region.
// Returns false for unsupported formats, invalid coordinates, or out-of-range memory.
bool load_tile_rgba16(const CommandView& command, const uint8_t* rdram,
                      size_t rdram_size, RdpState* state);

StateCommandResult apply_state_command(const CommandView& command, RdpState* state);

} } // namespace n64vk::rdp
