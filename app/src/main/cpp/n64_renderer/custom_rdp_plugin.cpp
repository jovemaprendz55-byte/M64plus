#include "mupen64plus-next_common.h"
#include "n64_renderer/rdp_dma_pipeline.h"
#include "n64_renderer/rdp_framebuffer.h"
#include "n64_renderer/rdp_state.h"
#include "n64_renderer/rdp_triangle.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
constexpr size_t kDmaCapacityWords = 8192;
constexpr size_t kPendingCapacityWords = 8192;
uint32_t dma_scratch[kDmaCapacityWords];
uint32_t pending_words[kPendingCapacityWords];
n64vk::rdp::RdpState rdp_state{};
n64vk::rdp::DmaCommandPipeline pipeline(
    dma_scratch, kDmaCapacityWords, pending_words, kPendingCapacityWords);
GFX_INFO gfx_info{};
bool initialized = false;
uint64_t total_commands = 0;
uint64_t total_triangles = 0;
uint64_t total_batches = 0;

bool draw_textured_triangle_rgba16(
    const n64vk::rdp::TriangleCommandView& triangle,
    const n64vk::rdp::TriangleEdgeSetup& edge) {
    using namespace n64vk::rdp;
    // Deliberately narrow integration: one-cycle, RGBA16, textured,
    // optional interpolated shade, and no Z. Other modes remain on reference.
    if (!triangle.texture || triangle.depth ||
        ((rdp_state.other_modes_low >> 20u) & 0x3u) != 0u ||
        !gfx_info.RDRAM || !gfx_info.RDRAM_SIZE)
        return false;

    TriangleTextureCoefficients texture{};
    if (!decode_triangle_texture_coefficients(triangle, &texture)) return false;
    TriangleShadeCoefficients shade{};
    if (triangle.shade && !decode_triangle_shade_coefficients(triangle, &shade))
        return false;
    const uint8_t tile_index = edge.tile;
    if (tile_index >= 8u || rdp_state.tiles[tile_index].format != 0u ||
        rdp_state.tiles[tile_index].size != 2u ||
        rdp_state.tiles[tile_index].line_words == 0u)
        return false;
    const TileBounds& bounds = rdp_state.tile_bounds[tile_index];
    if (bounds.sh < bounds.sl || bounds.th < bounds.tl) return false;

    FramebufferView framebuffer{};
    const size_t rdram_size = static_cast<size_t>(*gfx_info.RDRAM_SIZE);
    if (!create_framebuffer_view(reinterpret_cast<uint8_t*>(gfx_info.RDRAM),
                                 rdram_size, rdp_state.color_image, &framebuffer))
        return false;

    const int32_t first_row = (static_cast<int32_t>(edge.yh) + 3) / 4;
    const int32_t last_row = static_cast<int32_t>(edge.yl) / 4;
    const int32_t scissor_top = (static_cast<int32_t>(rdp_state.scissor.yh) + 3) / 4;
    const int32_t scissor_bottom = static_cast<int32_t>(rdp_state.scissor.yl) / 4;
    const uint32_t bytes_per_pixel = framebuffer.size == 2u ? 2u : 4u;
    const uint64_t available = rdram_size > framebuffer.address
        ? static_cast<uint64_t>(rdram_size - framebuffer.address) : 0u;
    const uint64_t row_bytes = static_cast<uint64_t>(framebuffer.width) * bytes_per_pixel;
    const uint32_t max_rows = row_bytes
        ? static_cast<uint32_t>(available / row_bytes) : 0u;
    const int32_t top = first_row > scissor_top ? first_row : scissor_top;
    int32_t bottom = last_row < scissor_bottom ? last_row : scissor_bottom;
    if (max_rows == 0u) return false;
    if (bottom >= static_cast<int32_t>(max_rows))
        bottom = static_cast<int32_t>(max_rows) - 1;
    if (top < 0 || bottom < top || bottom > (INT16_MAX - 2) / 4) return false;

    const size_t pixel_count = static_cast<size_t>(framebuffer.width) *
                               static_cast<size_t>(bottom - top + 1);
    std::vector<Rgba8> staged(pixel_count);
    std::vector<uint8_t> covered(pixel_count, 0u);
    for (int32_t y = top; y <= bottom; ++y) {
        TriangleSubscanlineSpan spans[4]{};
        if (!prepare_triangle_coverage_row(edge, static_cast<int16_t>(y),
                rdp_state.scissor, framebuffer.width, spans))
            return false;
        const int16_t sample_y = static_cast<int16_t>(y * 4 + 2);
        for (uint32_t x = 0; x < framebuffer.width; ++x) {
            const uint8_t coverage = triangle_pixel_coverage_value(
                spans, static_cast<int32_t>(x));
            if (coverage == 0u) continue;

            const int64_t sample_x64 = static_cast<int64_t>(x) * 65536 + 32768;
            if (sample_x64 > INT32_MAX) return false;
            TriangleTextureSample raw{};
            if (!evaluate_triangle_texture_at_sample_16_16(
                    edge, texture, static_cast<int32_t>(sample_x64),
                    sample_y, &raw))
                return false;
            int32_t perspective_s = 0, perspective_t = 0;
            if (!perspective_divide_triangle_texture_sample_16_16(
                    raw, &perspective_s, &perspective_t))
                return false;
            int32_t tile_s = 0, tile_t = 0;
            if (!process_triangle_texture_coordinates_for_tile_16_16(
                    perspective_s, perspective_t, tile_index, rdp_state,
                    &tile_s, &tile_t))
                return false;
            CombineInputs inputs{};
            if (!fetch_tile_texel_rgba16(rdp_state, tile_index,
                    tile_s, tile_t, &inputs.texel0))
                return false;
            if (triangle.shade) {
                int32_t shade_16_16[4]{};
                uint8_t shade_rgba8[4]{};
                if (!evaluate_triangle_shade_at_sample_16_16(
                        edge, shade, static_cast<int32_t>(sample_x64),
                        sample_y, shade_16_16) ||
                    !convert_triangle_shade_to_rgba8(shade_16_16, shade_rgba8))
                    return false;
                inputs.shade = CombineRgba(shade_rgba8[0], shade_rgba8[1],
                                           shade_rgba8[2], shade_rgba8[3]);
            }

            RdpPixelResult pixel{};
            if (!evaluate_rdp_pixel(rdp_state, false, coverage, inputs, &pixel))
                return false;
            const auto clamp_channel = [](int32_t value) -> uint8_t {
                return value <= 0 ? 0u : (value >= 255 ? 255u
                    : static_cast<uint8_t>(value));
            };
            const size_t index = static_cast<size_t>(y - top) *
                                 framebuffer.width + x;
            staged[index] = Rgba8{
                clamp_channel(pixel.color.r), clamp_channel(pixel.color.g),
                clamp_channel(pixel.color.b), clamp_channel(pixel.color.a)};
            covered[index] = 1u;
        }
    }

    // Commit only after the complete triangle has passed validation, so an
    // unsupported coordinate or TMEM fetch cannot leave a half-drawn result.
    for (int32_t y = top; y <= bottom; ++y) {
        for (uint32_t x = 0; x < framebuffer.width; ++x) {
            const size_t index = static_cast<size_t>(y - top) *
                                 framebuffer.width + x;
            if (covered[index] &&
                !write_framebuffer_pixel(framebuffer, x,
                    static_cast<uint32_t>(y), staged[index]))
                return false;
        }
    }
    return true;
}

bool accept_command(const n64vk::rdp::CommandView& command, void*) {
    // Triangle packets use variable-length payloads and must be validated by
    // the dedicated decoder before the DMA pipeline can consume them.
    if (command.opcode >= 0x08u && command.opcode <= 0x0fu) {
        n64vk::rdp::TriangleCommandView triangle{};
        n64vk::rdp::TriangleEdgeSetup edge{};
        if (!n64vk::rdp::decode_triangle_command(command, &triangle) ||
            !n64vk::rdp::decode_triangle_edge_setup(triangle, &edge)) return false;
        // Edge setup is decoded into signed fixed-point coordinates. The
        // custom path below is still restricted to a narrow RGBA16 texture
        // pipeline; unsupported formats/modes are left for the reference RDP.
        if (triangle.texture && !triangle.depth) {
            // This narrow RGBA16/one-cycle path uses the original renderer's
            // texture-coordinate, TMEM-fetch and combiner stages. A rejected
            // state is skipped; gameplay remains routed through the reference
            // renderer until the complete custom RDP is validated.
            (void)draw_textured_triangle_rgba16(triangle, edge);
        }
        if (!triangle.shade && !triangle.texture && !triangle.depth &&
            gfx_info.RDRAM && gfx_info.RDRAM_SIZE) {
            n64vk::rdp::FramebufferView framebuffer{};
            const size_t rdram_size = static_cast<size_t>(*gfx_info.RDRAM_SIZE);
            if (n64vk::rdp::create_framebuffer_view(
                    reinterpret_cast<uint8_t*>(gfx_info.RDRAM), rdram_size,
                    rdp_state.color_image, &framebuffer)) {
                const int32_t first_row = (static_cast<int32_t>(edge.yh) + 3) / 4;
                const int32_t last_row = static_cast<int32_t>(edge.yl) / 4;
                const int32_t scissor_top =
                    (static_cast<int32_t>(rdp_state.scissor.yh) + 3) / 4;
                const int32_t scissor_bottom =
                    static_cast<int32_t>(rdp_state.scissor.yl) / 4;
                const uint32_t bytes_per_pixel =
                    framebuffer.size == 2u ? 2u : 4u;
                const uint64_t available =
                    rdram_size > framebuffer.address
                        ? static_cast<uint64_t>(rdram_size - framebuffer.address) : 0u;
                const uint64_t row_bytes =
                    static_cast<uint64_t>(framebuffer.width) * bytes_per_pixel;
                const uint32_t max_rows = row_bytes
                    ? static_cast<uint32_t>(available / row_bytes) : 0u;
                const int32_t top = first_row > scissor_top ? first_row : scissor_top;
                int32_t bottom = last_row < scissor_bottom ? last_row : scissor_bottom;
                if (max_rows == 0u) bottom = -1;
                else if (bottom >= static_cast<int32_t>(max_rows))
                    bottom = static_cast<int32_t>(max_rows) - 1;

                const uint32_t packed = rdp_state.primitive_color;
                const n64vk::rdp::Rgba8 flat_color{
                    static_cast<uint8_t>(packed >> 24u),
                    static_cast<uint8_t>(packed >> 16u),
                    static_cast<uint8_t>(packed >> 8u),
                    static_cast<uint8_t>(packed)};
                for (int32_t y = top; y <= bottom; ++y) {
                    n64vk::rdp::TriangleSubscanlineSpan spans[4]{};
                    if (!n64vk::rdp::prepare_triangle_coverage_row(
                            edge, static_cast<int16_t>(y), rdp_state.scissor,
                            framebuffer.width, spans))
                        return false;
                    for (uint32_t x = 0; x < framebuffer.width; ++x) {
                        if (n64vk::rdp::triangle_pixel_coverage_value(
                                spans, static_cast<int32_t>(x)) != 0u &&
                            !n64vk::rdp::write_framebuffer_pixel(
                                framebuffer, x, static_cast<uint32_t>(y), flat_color))
                            return false;
                    }
                }
            }
        }
        ++total_triangles;
        ++total_commands;
        return true;
    }

    if (command.opcode == 0x34u && gfx_info.RDRAM && gfx_info.RDRAM_SIZE) {
        // A missing RDRAM pointer/size must not be dereferenced. Unsupported
        // texture formats remain on the reference renderer; the custom
        // prototype never corrupts TMEM on a rejected upload.
        (void)n64vk::rdp::load_tile_rgba16(
            command, reinterpret_cast<const uint8_t*>(gfx_info.RDRAM),
            static_cast<size_t>(*gfx_info.RDRAM_SIZE), &rdp_state);
    }

    const auto state_result = n64vk::rdp::apply_state_command(command, &rdp_state);
    if (state_result == n64vk::rdp::StateCommandResult::InvalidCommand) return false;

    // First executable drawing path: fill-cycle rectangles. Other RDP modes
    // remain deliberately unsupported until their combiner/blender stages are
    // complete; they are not sent through this fill-color writer.
    if (command.opcode == 0x36u &&
        ((rdp_state.other_modes_low >> 20u) & 0x3u) == 3u) {
        n64vk::rdp::FramebufferView framebuffer{};
        const size_t rdram_size = gfx_info.RDRAM_SIZE
            ? static_cast<size_t>(*gfx_info.RDRAM_SIZE) : 0u;
        if (n64vk::rdp::create_framebuffer_view(
                reinterpret_cast<uint8_t*>(gfx_info.RDRAM), rdram_size,
                rdp_state.color_image, &framebuffer)) {
            if (!n64vk::rdp::rasterize_fill_rectangle(
                    framebuffer, rdp_state.last_rectangle,
                    rdp_state.scissor, rdp_state.fill_color)) {
                std::printf("M64PLUS_CUSTOM_RDP fill rectangle rejected: bounds or state invalid.\n");
            }
        } else {
            std::printf("M64PLUS_CUSTOM_RDP fill rectangle skipped: unsupported color image.\n");
        }
    }

    ++total_commands;
    return true;
}
}

extern "C" {
m64p_error CALL customPluginGetVersion(m64p_plugin_type* type, int* plugin_version,
    int* api_version, const char** name, int* capabilities) {
    if (type) *type = M64PLUGIN_GFX;
    if (plugin_version) *plugin_version = 0x020000;
    if (api_version) *api_version = 0x020000;
    if (name) *name = "M64plus Original RDP (fill-cycle prototype)";
    if (capabilities) *capabilities = 0;
    return M64ERR_SUCCESS;
}
void CALL customChangeWindow(void) {}
int CALL customInitiateGFX(GFX_INFO info) {
    gfx_info = info;
    pipeline.reset();
    rdp_state = n64vk::rdp::RdpState{};
    total_commands = total_triangles = total_batches = 0;
    initialized = info.RDRAM && info.DMEM && info.DPC_CURRENT_REG &&
        info.DPC_END_REG && info.DPC_STATUS_REG && info.RDRAM_SIZE;
    return initialized ? 1 : 0;
}
void CALL customMoveScreen(int, int) {}
void CALL customProcessDList(void) {}
void CALL customProcessRDPList(void) {
    if (!initialized) return;
    const uint32_t current = *gfx_info.DPC_CURRENT_REG;
    const uint32_t end = *gfx_info.DPC_END_REG;
    const bool xbus_dma = ((*gfx_info.DPC_STATUS_REG & 0x0001u) != 0);
    const size_t dram_bytes = static_cast<size_t>(*gfx_info.RDRAM_SIZE);
    const n64vk::rdp::DmaMemoryView memory{
        reinterpret_cast<const uint32_t*>(gfx_info.RDRAM),
        dram_bytes / sizeof(uint32_t),
        reinterpret_cast<const uint32_t*>(gfx_info.DMEM),
        4096u / sizeof(uint32_t)
    };
    const auto result = pipeline.process(
        current, end, xbus_dma, memory, accept_command, nullptr);
    if (result.status == n64vk::rdp::DmaPipelineStatus::Processed ||
        result.status == n64vk::rdp::DmaPipelineStatus::Empty) {
        *gfx_info.DPC_CURRENT_REG = end;
        ++total_batches;
    } else {
        std::printf("M64PLUS_CUSTOM_RDP dma/decode error status=%u dma=%u decode=%u current=%08x end=%08x\n",
            static_cast<unsigned>(result.status),
            static_cast<unsigned>(result.dma_status),
            static_cast<unsigned>(result.decode_status), current, end);
    }
}
void CALL customRomClosed(void) {
    initialized = false;
    pipeline.reset();
    rdp_state = n64vk::rdp::RdpState{};
}
int CALL customRomOpen(void) { return initialized ? 1 : 0; }
void CALL customShowCFB(void) {}
void CALL customUpdateScreen(void) {}
void CALL customViStatusChanged(void) {}
void CALL customViWidthChanged(void) {}
void CALL customReadScreen2(void*, int* width, int* height, int) {
    if (width) *width = 0;
    if (height) *height = 0;
}
void CALL customSetRenderingCallback(void (*)(int)) {}
void CALL customFBRead(unsigned int) {}
void CALL customFBWrite(unsigned int, unsigned int) {}
void CALL customFBGetFrameBufferInfo(void*) {}
}
