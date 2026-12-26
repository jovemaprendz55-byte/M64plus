#include "mupen64plus-next_common.h"
#include "n64_renderer/rdp_dma_pipeline.h"
#include "n64_renderer/rdp_framebuffer.h"
#include "n64_renderer/rdp_state.h"
#include "n64_renderer/rdp_triangle.h"

#include <cstdint>
#include <cstdio>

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

bool accept_command(const n64vk::rdp::CommandView& command, void*) {
    // Triangle packets use variable-length payloads and must be validated by
    // the dedicated decoder before the DMA pipeline can consume them.
    if (command.opcode >= 0x08u && command.opcode <= 0x0fu) {
        n64vk::rdp::TriangleCommandView triangle{};
        n64vk::rdp::TriangleEdgeSetup edge{};
        if (!n64vk::rdp::decode_triangle_command(command, &triangle) ||
            !n64vk::rdp::decode_triangle_edge_setup(triangle, &edge)) return false;
        // Edge setup is decoded into signed fixed-point coordinates. The
        // first conservative execution path is deliberately restricted to
        // flat, untextured, non-depth triangles. Shaded/textured/depth triangles
        // are accepted by the decoder but not drawn until their pixel pipeline
        // stages are implemented.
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

    if (command.opcode == 0x34u) {
        if (!n64vk::rdp::load_tile_rgba16(
                command, reinterpret_cast<const uint8_t*>(gfx_info.RDRAM),
                static_cast<size_t>(*gfx_info.RDRAM_SIZE), &rdp_state)) {
            // Unsupported texture formats remain on the reference renderer;
            // the custom prototype never corrupts TMEM on a rejected upload.
        }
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
