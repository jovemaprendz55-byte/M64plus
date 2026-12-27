#include "rdp_depth.h"

namespace n64vk { namespace rdp {

bool rdp_z_encode_14(uint32_t z, uint16_t* encoded) {
    if (!encoded || z > kRdpZMax) return false;

    const uint32_t segment = (z >> 11u) & 0x7fu;
    uint32_t exponent = 0;
    uint32_t mantissa = 0;

    if (segment < 0x40u) {
        exponent = 0;
        mantissa = (z >> 6u) & 0x7ffu;
    } else if (segment < 0x60u) {
        exponent = 1;
        mantissa = (z >> 5u) & 0x7ffu;
    } else if (segment < 0x70u) {
        exponent = 2;
        mantissa = (z >> 4u) & 0x7ffu;
    } else if (segment < 0x78u) {
        exponent = 3;
        mantissa = (z >> 3u) & 0x7ffu;
    } else if (segment < 0x7cu) {
        exponent = 4;
        mantissa = (z >> 2u) & 0x7ffu;
    } else if (segment < 0x7eu) {
        exponent = 5;
        mantissa = (z >> 1u) & 0x7ffu;
    } else if (segment == 0x7eu) {
        exponent = 6;
        mantissa = z & 0x7ffu;
    } else {
        exponent = 7;
        mantissa = z & 0x7ffu;
    }

    *encoded = static_cast<uint16_t>((exponent << 11u) | mantissa);
    return true;
}

bool rdp_z_decode_14(uint16_t encoded, uint32_t* z) {
    if (!z || encoded > kRdpZStoredMax) return false;
    static constexpr uint8_t shifts[8] = {6, 5, 4, 3, 2, 1, 0, 0};
    static constexpr uint32_t adds[8] = {
        0x00000u, 0x20000u, 0x30000u, 0x38000u,
        0x3c000u, 0x3e000u, 0x3f000u, 0x3f800u
    };
    const uint32_t exponent = (encoded >> 11u) & 7u;
    const uint32_t mantissa = encoded & 0x7ffu;
    *z = (mantissa << shifts[exponent]) + adds[exponent];
    return true;
}

uint8_t rdp_dz_encode_4(uint16_t value) {
    uint8_t code = 0;
    if (value & 0xff00u) code |= 8u;
    if (value & 0xf0f0u) code |= 4u;
    if (value & 0xccccu) code |= 2u;
    if (value & 0xaaaau) code |= 1u;
    return code;
}

uint16_t rdp_dz_decode_4(uint8_t encoded) {
    if (encoded > 15u) return 0;
    return static_cast<uint16_t>(1u << encoded);
}


bool rdp_z_pack_word(uint32_t z, uint16_t delta_z,
                     uint16_t* visible_word, uint8_t* hidden_bits) {
    if (!visible_word || !hidden_bits) return false;
    uint16_t z_code = 0;
    if (!rdp_z_encode_14(z, &z_code)) return false;
    const uint8_t dz_code = rdp_dz_encode_4(delta_z);
    *visible_word = static_cast<uint16_t>(
        (static_cast<uint16_t>(z_code << 2u)) | (dz_code >> 2u));
    *hidden_bits = static_cast<uint8_t>(dz_code & 3u);
    return true;
}

bool rdp_z_unpack_word(uint16_t visible_word, uint8_t hidden_bits,
                       uint32_t* z, uint16_t* delta_z) {
    if (!z || !delta_z || hidden_bits > 3u) return false;
    const uint16_t z_code = static_cast<uint16_t>(visible_word >> 2u);
    const uint8_t dz_code = static_cast<uint8_t>(
        ((visible_word & 3u) << 2u) | hidden_bits);
    uint32_t decoded_z = 0;
    if (!rdp_z_decode_14(z_code, &decoded_z)) return false;
    const uint16_t decoded_dz = rdp_dz_decode_4(dz_code);
    if (decoded_dz == 0u) return false;
    *z = decoded_z;
    *delta_z = decoded_dz;
    return true;
}

} } // namespace n64vk::rdp
