#include "rdp_depth.h"
#include "rdp_state.h"

namespace n64vk { namespace rdp {

bool rdp_primitive_z_to_internal_0_15_3(uint16_t primitive_z_15,
                                        uint32_t* z_0_15_3) {
    if (!z_0_15_3 || primitive_z_15 > 0x7fffu) return false;
    *z_0_15_3 = static_cast<uint32_t>(primitive_z_15) << 3u;
    return true;
}

bool rdp_select_pixel_z_source(bool primitive_source, uint16_t primitive_z_15,
                               uint32_t interpolated_z_0_15_3,
                               bool interpolated_z_valid,
                               uint32_t* selected_z_0_15_3) {
    if (!selected_z_0_15_3) return false;

    uint32_t selected = 0;
    if (primitive_source) {
        if (!rdp_primitive_z_to_internal_0_15_3(primitive_z_15, &selected))
            return false;
    } else {
        // The triangle interpolation helper currently emits signed 16.16 raw
        // samples. The caller must explicitly certify a converted 0.15.3 value.
        if (!interpolated_z_valid || interpolated_z_0_15_3 > kRdpZMax)
            return false;
        selected = interpolated_z_0_15_3;
    }

    *selected_z_0_15_3 = selected;
    return true;
}

bool rdp_correct_interpolated_z_coverage_16_16(
        int32_t z_16_16, uint8_t coverage, int32_t offset_x, int32_t offset_y,
        int32_t dzdx_16_16, int32_t dzdy_16_16, uint32_t* z_0_15_3) {
    if (!z_0_15_3 || coverage > 8u || offset_x < -8 || offset_x > 8 ||
        offset_y < -8 || offset_y > 8)
        return false;

    // The RDP rasterizer first forms sz = (z >> 10) & 0x3fffff.
    // Spell out floor division so negative accumulators have arithmetic-shift
    // behavior independent of the host compiler's signed-shift convention.
    int64_t z_scaled = static_cast<int64_t>(z_16_16);
    int64_t raw = z_scaled >= 0 ? z_scaled / 1024 :
                  -(((-z_scaled) + 1023) / 1024);
    uint32_t sz = static_cast<uint32_t>(raw) & 0x3fffffu;

    if (coverage == 8u) {
        sz >>= 3u;
    } else {
        const int64_t dzdx = static_cast<int64_t>(dzdx_16_16) >= 0
            ? static_cast<int64_t>(dzdx_16_16) / 1024
            : -((-(static_cast<int64_t>(dzdx_16_16)) + 1023) / 1024);
        const int64_t dzdy = static_cast<int64_t>(dzdy_16_16) >= 0
            ? static_cast<int64_t>(dzdy_16_16) / 1024
            : -((-(static_cast<int64_t>(dzdy_16_16)) + 1023) / 1024);
        const int64_t numerator = static_cast<int64_t>(sz) * 4 +
            static_cast<int64_t>(offset_x) * dzdx +
            static_cast<int64_t>(offset_y) * dzdy;
        const int64_t corrected = numerator >= 0 ? numerator / 32 :
            -(((-numerator) + 31) / 32);
        sz = static_cast<uint32_t>(corrected);
    }

    const uint32_t z_class = (sz & 0x60000u) >> 17u;
    uint32_t result = 0;
    if (z_class <= 1u) result = sz & kRdpZMax;
    else if (z_class == 2u) result = kRdpZMax;
    else result = 0u;

    *z_0_15_3 = result;
    return true;
}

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
    shared_hidden_bits_ = nullptr;
    return true;
}

bool RdpDepthMemory::initialize(uint8_t* rdram, size_t rdram_size,
                                RdpHiddenBitStore& shared_hidden_bits) {
    if (!rdram || rdram_size < 4u ||
        shared_hidden_bits.word_count() < rdram_size / 2u)
        return false;
    rdram_ = rdram;
    rdram_size_ = rdram_size;
    shared_hidden_bits_ = &shared_hidden_bits;
    return true;
}

bool RdpDepthMemory::valid_word_address(uint32_t address) const {
    if (!rdram_ || (address & 1u) != 0u) return false;
    const uint64_t last_n64_byte = static_cast<uint64_t>(address) + 1u;
    if (last_n64_byte >= rdram_size_) return false;
    const size_t high_offset = depth_host_byte_offset(address);
    const size_t low_offset = depth_host_byte_offset(address + 1u);
    return high_offset < rdram_size_ && low_offset < rdram_size_ &&
           static_cast<size_t>(address >> 1u) < hidden_store().word_count();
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
        !hidden_store().read(static_cast<size_t>(address >> 1u), &hidden))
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
    if (!hidden_store().write(word_index, hidden)) return false;
    rdram_[high_offset] = static_cast<uint8_t>(visible_word >> 8u);
    rdram_[low_offset] = static_cast<uint8_t>(visible_word & 0xffu);
    return true;
}

bool RdpDepthMemory::read_hidden_bits(uint32_t address, uint8_t* value) const {
    if (!value || !valid_word_address(address)) return false;
    return hidden_store().read(static_cast<size_t>(address >> 1u), value);
}

bool RdpDepthMemory::write_hidden_bits(uint32_t address, uint8_t value) {
    if (!valid_word_address(address)) return false;
    return hidden_store().write(static_cast<size_t>(address >> 1u), value);
}


namespace {
uint32_t highest_power_of_two(uint32_t value) {
    if (value == 0u) return 0u;
    uint32_t result = 1u;
    while (value >>= 1u) result <<= 1u;
    return result;
}

bool valid_normalized_delta_z(uint16_t value) {
    return value == 1u || value == 3u ||
        (value >= 4u && (value & static_cast<uint16_t>(value - 1u)) == 0u &&
         value <= 0x8000u);
}
} // namespace

uint16_t rdp_normalize_delta_z(uint16_t sum) {
    if ((sum & 0xc000u) != 0u) return 0x8000u;
    if (sum == 0u) return 1u;
    if (sum == 1u) return 3u;
    for (uint32_t bit = 0x2000u; bit != 0u; bit >>= 1u) {
        if ((sum & bit) != 0u)
            return static_cast<uint16_t>(bit << 1u);
    }
    return 0u;
}

bool rdp_compute_triangle_delta_z_16_16(int32_t dzdx_16_16,
                                        int32_t dzdy_16_16,
                                        uint16_t* normalized_delta_z) {
    if (!normalized_delta_z) return false;

    // Angrylion forms each component from the signed 16.16 gradient's
    // upper 16 bits, then applies abs15: negative values use one's
    // complement of the low 15 bits, not two's-complement absolute value.
    const auto gradient_component = [](int32_t gradient) -> uint16_t {
        const int64_t value = static_cast<int64_t>(gradient);
        const int64_t shifted = value >= 0 ? value / 65536 :
            -(((-value) + 65535) / 65536);
        return static_cast<uint16_t>(static_cast<uint64_t>(shifted) & 0xffffu);
    };
    const auto abs15 = [](uint16_t value) -> uint32_t {
        return (value & 0x8000u) != 0u
            ? static_cast<uint32_t>((~value) & 0x7fffu)
            : static_cast<uint32_t>(value);
    };

    const uint16_t dx = gradient_component(dzdx_16_16);
    const uint16_t dy = gradient_component(dzdy_16_16);
    const uint16_t sum = static_cast<uint16_t>((abs15(dx) + abs15(dy)) & 0xffffu);
    const uint16_t result = rdp_normalize_delta_z(sum);
    if (!valid_normalized_delta_z(result)) return false;
    *normalized_delta_z = result;
    return true;
}

bool rdp_select_pixel_delta_z_source(bool primitive_source,
                                     uint16_t primitive_delta_z,
                                     int32_t dzdx_16_16,
                                     int32_t dzdy_16_16,
                                     uint16_t* pixel_delta_z) {
    if (!pixel_delta_z) return false;

    uint16_t selected = primitive_delta_z;
    if (!primitive_source &&
        !rdp_compute_triangle_delta_z_16_16(
            dzdx_16_16, dzdy_16_16, &selected))
        return false;

    *pixel_delta_z = selected;
    return true;
}

bool rdp_evaluate_z_compare(const RdpZCompareInput& input,
                            RdpZCompareResult* output) {
    if (!output || input.pixel_z > kRdpZMax || input.memory_z > kRdpZMax ||
        input.memory_delta_z == 0u || input.memory_delta_z > 0x8000u ||
        (input.memory_delta_z & static_cast<uint16_t>(input.memory_delta_z - 1u)) != 0u ||
        static_cast<uint8_t>(input.mode) > 3u ||
        input.pixel_coverage > 8u || input.memory_coverage > 8u)
        return false;

    RdpZCompareResult result{};
    result.pixel_coverage = input.pixel_coverage;
    result.coverage_overflow =
        ((static_cast<uint32_t>(input.pixel_coverage) + input.memory_coverage) & 8u) != 0u;
    result.prewrap = result.coverage_overflow;

    if (!input.compare_enable) {
        result.passed = true;
        result.blend_enable = input.force_blend ||
            (!result.coverage_overflow && input.antialias_enable);
        *output = result;
        return true;
    }

    uint16_t memory_z_code = 0;
    if (!rdp_z_encode_14(input.memory_z, &memory_z_code)) return false;
    uint32_t memory_delta_z = input.memory_delta_z;
    const uint32_t precision_factor = (memory_z_code >> 11u) & 7u;
    if (precision_factor < 3u) {
        if (memory_delta_z != 0x8000u) {
            memory_delta_z <<= 1u;
            const uint32_t minimum_delta_z = 16u >> precision_factor;
            if (memory_delta_z < minimum_delta_z)
                memory_delta_z = minimum_delta_z;
        } else {
            result.force_coplanar = true;
            memory_delta_z = 0xffffu;
        }
    }

    // Hardware's comparator LUT selects the leading-one bit from the bitwise
    // OR of raw pixel Delta-Z and decompressed memory Delta-Z. Primitive
    // Delta-Z is not necessarily a power of two, so do not replace this with max().
    result.delta_z_compare = highest_power_of_two(
        static_cast<uint32_t>(input.pixel_delta_z) | memory_delta_z);
    const uint64_t delta_z_fixed =
        static_cast<uint64_t>(result.delta_z_compare) << 3u;
    result.farther = result.force_coplanar ||
        (static_cast<uint64_t>(input.pixel_z) + delta_z_fixed >= input.memory_z);
    result.nearer = result.force_coplanar ||
        (static_cast<int64_t>(input.pixel_z) -
         static_cast<int64_t>(delta_z_fixed) <= input.memory_z);
    result.in_front = input.pixel_z < input.memory_z;
    result.blend_enable = input.force_blend ||
        (!result.coverage_overflow && input.antialias_enable && result.farther);

    const bool memory_at_max_z = input.memory_z == kRdpZMax;
    const bool opaque_pass = memory_at_max_z ||
        (result.coverage_overflow ? result.in_front : result.nearer);
    switch (input.mode) {
    case RdpZMode::Opaque:
        result.passed = opaque_pass;
        break;
    case RdpZMode::Interpenetrating:
        if (result.in_front && result.farther && result.coverage_overflow) {
            const uint8_t delta_z_exponent = rdp_dz_encode_4(
                static_cast<uint16_t>(result.delta_z_compare & 0xffffu));
            const uint32_t coverage_coefficient =
                ((input.memory_z >> delta_z_exponent) -
                 (input.pixel_z >> delta_z_exponent)) & 0x0fu;
            result.pixel_coverage = static_cast<uint8_t>(
                ((coverage_coefficient * input.pixel_coverage) >> 3u) & 0x0fu);
            result.passed = true;
        } else {
            result.passed = opaque_pass;
        }
        break;
    case RdpZMode::Transparent:
        result.passed = result.in_front || memory_at_max_z;
        break;
    case RdpZMode::Decal:
        result.passed = result.farther && result.nearer && !memory_at_max_z;
        break;
    }

    *output = result;
    return true;
}


bool rdp_depth_test_and_update(RdpDepthMemory* memory, uint32_t address,
                               const RdpZCompareInput& pixel,
                               bool z_update_enable,
                               RdpZCompareResult* output) {
    if (!memory || !output) return false;

    uint32_t memory_z = 0;
    uint16_t memory_delta_z = 0;
    if (!memory->read_z(address, &memory_z, &memory_delta_z)) return false;

    RdpZCompareInput input = pixel;
    input.memory_z = memory_z;
    input.memory_delta_z = memory_delta_z;
    RdpZCompareResult result{};
    if (!rdp_evaluate_z_compare(input, &result)) return false;

    // Keep the stored depth unchanged on a failed comparison or when the
    // command stream has Z updates disabled. Commit only after all validation.
    if (result.passed && z_update_enable &&
        !memory->write_z(address, pixel.pixel_z, pixel.pixel_delta_z))
        return false;

    *output = result;
    return true;
}


bool rdp_depth_test_state_pixel(RdpDepthMemory* memory,
                                uint32_t address,
                                const RdpState& state,
                                uint32_t interpolated_z,
                                bool interpolated_z_valid,
                                int32_t dzdx_16_16,
                                int32_t dzdy_16_16,
                                uint8_t pixel_coverage,
                                uint8_t memory_coverage,
                                bool antialias_enable,
                                bool force_blend,
                                RdpZCompareResult* output) {
    if (!memory || !output || pixel_coverage == 0u ||
        pixel_coverage > 8u || memory_coverage > 8u ||
        state.depth_mode.z_mode > 3u)
        return false;

    RdpZCompareInput pixel{};
    if (!rdp_select_pixel_z_source(state.depth_mode.z_source_primitive,
                                   state.primitive_z_15,
                                   interpolated_z,
                                   interpolated_z_valid,
                                   &pixel.pixel_z) ||
        !rdp_select_pixel_delta_z_source(state.depth_mode.z_source_primitive,
                                         state.primitive_delta_z,
                                         dzdx_16_16, dzdy_16_16,
                                         &pixel.pixel_delta_z))
        return false;

    pixel.mode = static_cast<RdpZMode>(state.depth_mode.z_mode);
    pixel.pixel_coverage = pixel_coverage;
    pixel.memory_coverage = memory_coverage;
    pixel.compare_enable = state.depth_mode.z_compare_enable;
    pixel.antialias_enable = antialias_enable;
    pixel.force_blend = force_blend;

    return rdp_depth_test_and_update(memory, address, pixel,
                                     state.depth_mode.z_update_enable,
                                     output);
}


} } // namespace n64vk::rdp
