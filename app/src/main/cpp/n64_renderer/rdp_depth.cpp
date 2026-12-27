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
    // Four-stage priority encoder. Each stage discards lower groups so
    // multiple set bits cannot incorrectly accumulate into the result.
    uint8_t code = 0;
    if (value & 0xff00u) { code |= 8u; value >>= 8u; }
    if (value & 0x00f0u) { code |= 4u; value >>= 4u; }
    if (value & 0x000cu) { code |= 2u; value >>= 2u; }
    if (value & 0x0002u) { code |= 1u; }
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


namespace {
size_t depth_host_byte_offset(uint32_t n64_byte_address) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return static_cast<size_t>(n64_byte_address);
#else
    return static_cast<size_t>(n64_byte_address ^ 3u);
#endif
}
} // namespace

bool RdpDepthMemory::initialize(uint8_t* rdram, size_t rdram_size) {
    if (!rdram || rdram_size < 4u) return false;
    RdpHiddenBitStore hidden;
    if (!hidden.initialize(rdram_size / 2u)) return false;
    rdram_ = rdram;
    rdram_size_ = rdram_size;
    hidden_bits_ = static_cast<RdpHiddenBitStore&&>(hidden);
    return true;
}

bool RdpDepthMemory::valid_word_address(uint32_t address) const {
    if (!rdram_ || (address & 1u) != 0u) return false;
    const uint64_t last_n64_byte = static_cast<uint64_t>(address) + 1u;
    if (last_n64_byte >= rdram_size_) return false;
    const size_t high_offset = depth_host_byte_offset(address);
    const size_t low_offset = depth_host_byte_offset(address + 1u);
    return high_offset < rdram_size_ && low_offset < rdram_size_ &&
           static_cast<size_t>(address >> 1u) < hidden_bits_.word_count();
}

bool RdpDepthMemory::read_visible_word(uint32_t address,
                                       uint16_t* visible_word) const {
    if (!visible_word || !valid_word_address(address)) return false;
    const size_t high_offset = depth_host_byte_offset(address);
    const size_t low_offset = depth_host_byte_offset(address + 1u);
    const uint16_t value = static_cast<uint16_t>(
        (static_cast<uint16_t>(rdram_[high_offset]) << 8u) |
        static_cast<uint16_t>(rdram_[low_offset]));
    *visible_word = value;
    return true;
}

bool RdpDepthMemory::read_z(uint32_t address, uint32_t* z,
                            uint16_t* delta_z) const {
    if (!z || !delta_z || !valid_word_address(address)) return false;
    uint16_t visible_word = 0;
    uint8_t hidden = 0;
    if (!read_visible_word(address, &visible_word) ||
        !hidden_bits_.read(static_cast<size_t>(address >> 1u), &hidden))
        return false;
    return rdp_z_unpack_word(visible_word, hidden, z, delta_z);
}

bool RdpDepthMemory::write_z(uint32_t address, uint32_t z,
                             uint16_t delta_z) {
    if (!valid_word_address(address)) return false;
    uint16_t visible_word = 0;
    uint8_t hidden = 0;
    if (!rdp_z_pack_word(z, delta_z, &visible_word, &hidden)) return false;

    const size_t high_offset = depth_host_byte_offset(address);
    const size_t low_offset = depth_host_byte_offset(address + 1u);
    const size_t word_index = static_cast<size_t>(address >> 1u);
    // All bounds and encoding checks are complete before modifying either store.
    if (!hidden_bits_.write(word_index, hidden)) return false;
    rdram_[high_offset] = static_cast<uint8_t>(visible_word >> 8u);
    rdram_[low_offset] = static_cast<uint8_t>(visible_word & 0xffu);
    return true;
}

} } // namespace n64vk::rdp
