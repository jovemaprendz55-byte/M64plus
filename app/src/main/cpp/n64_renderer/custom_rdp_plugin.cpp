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
        // Edge setup is now decoded into signed fixed-point coordinates and
        // slopes. Rasterization and attribute interpolation are later stages.
        ++total_triangles;
        ++total_commands;
        return true;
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
