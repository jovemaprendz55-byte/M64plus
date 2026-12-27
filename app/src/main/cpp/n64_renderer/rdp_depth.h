#pragma once

#include <cstdint>

namespace n64vk { namespace rdp {

// N64 RDP internal Z is an unsigned 18-bit 0.15.3 value.
// The Z image stores a 14-bit inverted floating-point code.
constexpr uint32_t kRdpZMax = 0x3ffffu;
constexpr uint16_t kRdpZStoredMax = 0x3fffu;

bool rdp_z_encode_14(uint32_t z_0_15_3, uint16_t* encoded);
bool rdp_z_decode_14(uint16_t encoded, uint32_t* z_0_15_3);

// Delta-Z memory code is the index of the most-significant set bit.
// Zero follows the RDP reference behavior and maps to code zero.
uint8_t rdp_dz_encode_4(uint16_t delta_z);
uint16_t rdp_dz_decode_4(uint8_t encoded);

} } // namespace n64vk::rdp
