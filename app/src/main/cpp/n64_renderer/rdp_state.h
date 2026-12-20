#pragma once

#include "rdp_command_stream.h"

namespace n64vk { namespace rdp {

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

struct RectangleState {
    uint16_t xh = 0, yh = 0, xl = 0, yl = 0;
};

struct RdpState {
    ImageState color_image;
    ImageState texture_image;
    uint32_t depth_address = 0;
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
StateCommandResult apply_state_command(const CommandView& command, RdpState* state);

} } // namespace n64vk::rdp
