#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace n64vk { namespace rdp {

struct RdpState;

// N64 RDP internal Z is an unsigned 18-bit 0.15.3 value.
// The Z image stores a 14-bit inverted floating-point code.
constexpr uint32_t kRdpZMax = 0x3ffffu;
constexpr uint16_t kRdpZStoredMax = 0x3fffu;

// Primitive Z is a 15-bit integer in the command register. The blender
// consumes 15.3 fixed-point Z, with the three fractional bits set to zero.
bool rdp_primitive_z_to_internal_0_15_3(uint16_t primitive_z_15,
                                        uint32_t* z_0_15_3);

// Select the command's pixel-Z source. Triangle Z is accepted only when the
// caller has already converted it to the internal unsigned 0.15.3 format.
// Raw signed 16.16 interpolation samples must never be passed as valid here.
bool rdp_select_pixel_z_source(bool primitive_source, uint16_t primitive_z_15,
                               uint32_t interpolated_z_0_15_3,
                               bool interpolated_z_valid,
                               uint32_t* selected_z_0_15_3);

// Converts the RDP's signed 16.16 triangle Z accumulator to its 22-bit
// pre-correction sample, then applies the coverage-dependent subpixel
// correction and 18-bit saturation/wrap behavior used by the RDP span path.
// dzdx/dzdy are signed 16.16 derivatives; offset_x/y are coverage offsets.
bool rdp_correct_interpolated_z_coverage_16_16(
        int32_t z_16_16, uint8_t coverage, int32_t offset_x, int32_t offset_y,
        int32_t dzdx_16_16, int32_t dzdy_16_16, uint32_t* z_0_15_3);

bool rdp_z_encode_14(uint32_t z_0_15_3, uint16_t* encoded);
bool rdp_z_decode_14(uint16_t encoded, uint32_t* z_0_15_3);

// Delta-Z memory code is the index of the most-significant set bit.
// Zero follows the RDP reference behavior and maps to code zero.
uint8_t rdp_dz_encode_4(uint16_t delta_z);
uint16_t rdp_dz_decode_4(uint8_t encoded);


// RDRAM hidden bits: two sideband bits for every 16-bit memory word.
// These bits are deliberately kept outside the ordinary byte-addressable RAM.
class RdpHiddenBitStore {
public:
    bool initialize(size_t word_count) {
        if (word_count > (std::numeric_limits<size_t>::max() - 7u) / 2u)
            return false;
        const size_t bit_count = word_count * 2u;
        const size_t byte_count = (bit_count + 7u) / 8u;
        try {
            bits_.assign(byte_count, 0u);
        } catch (...) {
            return false;
        }
        word_count_ = word_count;
        return true;
    }

    size_t word_count() const { return word_count_; }

    bool read(size_t word_index, uint8_t* value) const {
        if (!value || word_index >= word_count_) return false;
        const size_t bit_index = word_index * 2u;
        const size_t byte_index = bit_index >> 3u;
        const uint32_t shift = static_cast<uint32_t>(bit_index & 7u);
        *value = static_cast<uint8_t>((bits_[byte_index] >> shift) & 3u);
        return true;
    }

    bool write(size_t word_index, uint8_t value) {
        if (word_index >= word_count_ || value > 3u) return false;
        const size_t bit_index = word_index * 2u;
        const size_t byte_index = bit_index >> 3u;
        const uint32_t shift = static_cast<uint32_t>(bit_index & 7u);
        const uint8_t mask = static_cast<uint8_t>(3u << shift);
        bits_[byte_index] = static_cast<uint8_t>(
            (bits_[byte_index] & static_cast<uint8_t>(~mask)) |
            static_cast<uint8_t>(value << shift));
        return true;
    }

private:
    std::vector<uint8_t> bits_;
    size_t word_count_ = 0;
};

// The visible halfword stores Z[13:0] in bits 15:2 and Delta-Z[3:2]
// in bits 1:0. Delta-Z[1:0] live in the RDRAM hidden-bit sideband.
bool rdp_z_pack_word(uint32_t z_0_15_3, uint16_t delta_z,
                     uint16_t* visible_word, uint8_t* hidden_bits);
bool rdp_z_unpack_word(uint16_t visible_word, uint8_t hidden_bits,
                       uint32_t* z_0_15_3, uint16_t* delta_z);


// Bounded Z-image access over the core's word-swizzled RDRAM byte view.
// Hidden bits remain sideband state and never overwrite ordinary RDRAM bytes.
class RdpDepthMemory {
public:
    bool initialize(uint8_t* rdram, size_t rdram_size);
    // Bind to the RDRAM-wide sideband store shared by color and depth views.
    bool initialize(uint8_t* rdram, size_t rdram_size,
                    RdpHiddenBitStore& shared_hidden_bits);
    bool read_z(uint32_t n64_byte_address, uint32_t* z_0_15_3,
                uint16_t* delta_z) const;
    bool write_z(uint32_t n64_byte_address, uint32_t z_0_15_3,
                 uint16_t delta_z);
    // Shared RDRAM sideband access: color and Z images use the same hidden
    // two-bit store, indexed by the aligned N64 16-bit word address.
    bool read_hidden_bits(uint32_t n64_byte_address, uint8_t* value) const;
    bool write_hidden_bits(uint32_t n64_byte_address, uint8_t value);
    // Confirms that this depth/sideband view targets the framebuffer's exact RDRAM.
    bool is_bound_to_rdram(const uint8_t* rdram, size_t rdram_size) const {
        return rdram_ == rdram && rdram_size_ == rdram_size;
    }

private:
    RdpHiddenBitStore& hidden_store() {
        return shared_hidden_bits_ ? *shared_hidden_bits_ : hidden_bits_;
    }
    const RdpHiddenBitStore& hidden_store() const {
        return shared_hidden_bits_ ? *shared_hidden_bits_ : hidden_bits_;
    }
    bool valid_word_address(uint32_t n64_byte_address) const;
    bool read_visible_word(uint32_t n64_byte_address,
                           uint16_t* visible_word) const;

    uint8_t* rdram_ = nullptr;
    size_t rdram_size_ = 0;
    RdpHiddenBitStore hidden_bits_;
    RdpHiddenBitStore* shared_hidden_bits_ = nullptr;
};


enum class RdpZMode : uint8_t {
    Opaque = 0,
    Interpenetrating = 1,
    Transparent = 2,
    Decal = 3,
};

struct RdpZCompareInput {
    uint32_t pixel_z = 0;
    uint16_t pixel_delta_z = 1; // raw RDP Delta-Z; primitive mode may be non-power-of-two
    uint32_t memory_z = 0;
    uint16_t memory_delta_z = 1; // decompressed 1 << stored exponent
    RdpZMode mode = RdpZMode::Opaque;
    uint8_t pixel_coverage = 8;
    uint8_t memory_coverage = 0;
    bool compare_enable = true;
    bool antialias_enable = true;
    bool force_blend = false;
};

struct RdpZCompareResult {
    bool passed = false;
    bool farther = false;
    bool nearer = false;
    bool in_front = false;
    bool coverage_overflow = false;
    bool blend_enable = false;
    bool prewrap = false;
    bool force_coplanar = false;
    uint8_t pixel_coverage = 0;
    uint32_t delta_z_compare = 0;
    // The Z-memory location and raw per-pixel Delta-Z consumed by the Blender.
    uint32_t z_address = 0u;
    uint16_t pixel_delta_z = 0u;
    uint32_t pixel_z = 0u;
    // Encoded memory Delta-Z captured before this pixel can update Z memory.
    uint8_t raw_memory_delta_z = 0x0fu;
};

// Convert the interpolated derivative sum into the normalized power-of-two
// Delta-Z representation consumed by the RDP comparator.
uint16_t rdp_normalize_delta_z(uint16_t derivative_sum);

// Selects the RDP's raw per-pixel Delta-Z source. Pixel mode uses the
// normalized triangle-gradient result; primitive mode preserves the full
// 16-bit SetPrimDepth Delta-Z register value without normalizing it.
bool rdp_select_pixel_delta_z_source(bool primitive_source,
                                     uint16_t primitive_delta_z,
                                     int32_t dzdx_16_16,
                                     int32_t dzdy_16_16,
                                     uint16_t* pixel_delta_z);

// Reproduces the RDP span setup for pixel Delta-Z from signed 16.16
// triangle gradients. The result is normalized to the hardware power-of-two
// representation and is suitable for comparison and 4-bit Z-memory encoding.
bool rdp_compute_triangle_delta_z_16_16(int32_t dzdx_16_16,
                                        int32_t dzdy_16_16,
                                        uint16_t* normalized_delta_z);

// Mathematical Z/coverage decision model for the four RDP modes. Blender
// shifts, cycle timing and full memory-interface arbitration remain separate.
bool rdp_evaluate_z_compare(const RdpZCompareInput& input,
                            RdpZCompareResult* output);

// Reads the stored Z/Delta-Z, evaluates one pixel, and conditionally commits
// the new depth only when both the comparison and Z-update enable permit it.
// Pixel Z and Delta-Z must already be in the RDP's normalized internal units.
bool rdp_depth_test_and_update(RdpDepthMemory* memory, uint32_t n64_byte_address,
                               const RdpZCompareInput& pixel,
                               bool z_update_enable,
                               RdpZCompareResult* output);

bool rdp_depth_test_state_pixel(RdpDepthMemory* memory,
                                uint32_t n64_byte_address,
                                const RdpState& state,
                                uint32_t interpolated_z_0_15_3,
                                bool interpolated_z_valid,
                                int32_t dzdx_16_16,
                                int32_t dzdy_16_16,
                                uint8_t pixel_coverage,
                                uint8_t memory_coverage,
                                bool antialias_enable,
                                bool force_blend,
                                RdpZCompareResult* output);

} } // namespace n64vk::rdp
