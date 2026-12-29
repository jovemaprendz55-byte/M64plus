# N64 RDP Z-buffer: verified hardware model

Status: research note for the custom RDP renderer. This document records the hardware representation that must be implemented before enabling Z compare/write. It does not claim that the renderer currently implements Z buffering.

## Hardware representation

The Nintendo 64 Programming Manual, Chapter 15, sections 15.5.8 and 15.5.9, specifies:

- The blender performs depth calculations with an 18-bit fixed-point Z value in 0.15.3 format.
- Delta Z is a 16-bit quantity (described as an s15 value in the manual).
- The linear 18-bit Z value is compressed to a 14-bit floating-point-like representation for storage: 11 mantissa bits and 3 exponent bits.
- The stored exponent/mantissa uses the inverted leading-bit representation shown in Figure 15-12. Decode uses these shift/add pairs:

| Exponent | Shift | Add |
|---:|---:|---:|
| 0 | 6 | 0x00000 |
| 1 | 5 | 0x20000 |
| 2 | 4 | 0x30000 |
| 3 | 3 | 0x38000 |
| 4 | 2 | 0x3c000 |
| 5 | 1 | 0x3e000 |
| 6 | 0 | 0x3f000 |
| 7 | 0 | 0x3f800 |

  Decoded Z is (mantissa << shift) + add.
- Delta Z is compressed to a 4-bit priority code representing the most-significant set-bit position. Zero handling must follow the reference implementation.
- The 16-bit stored halfword contains the 14-bit compressed Z in bits 15:2 and the high two bits of compressed Delta Z in bits 1:0. The low two Delta Z bits are stored in RDRAM hidden bits.
- RDRAM hidden bits are accessed by the RDP memory interface and are logically the low bits associated with each 16-bit word. A normal byte array alone cannot represent this behavior faithfully.

## Compare model

The manual specifies:
- DeltaZpix = |dZdx| + |dZdy|.
- DeltaZmax = MAX(DeltaZpix, DeltaZmem).
- MaxZ = (MemZ == MAXZ).
- Farther = (PixZ + DeltaZmax) >= MemZ.
- Nearer = (PixZ - DeltaZmax) <= MemZ.
- InFront = PixZ < MemZ.

These predicates feed the mode-specific Z/coverage/blender behavior; they are not a complete substitute for the four Z modes (opaque, interpenetrating, transparent, decal).

## Current custom-renderer audit

At the audited branch revision:
- Set Z Image opcode 0x3e is recognized only to latch depth_address.
- Set Other Modes (0x2f) is retained as raw high/low words; Z source, Z compare enable, Z update enable, and Z mode are not yet decoded into typed state.
- Set Primitive Depth (0x2e) now latches its 15-bit integer Z and 16-bit Delta Z fields; conversion to internal 0.15.3 is still a later pipeline step.
- Triangle depth coefficients are decoded and a bounded mathematical interpolation helper exists, but its signed 16.16 arithmetic is not the hardware 0.15.3 compare representation.
- The standalone 18-bit-to-14-bit Z codec and 16-bit-to-4-bit Delta-Z priority codec are implemented in rdp_depth.cpp; the 14-bit decode table follows the manual's shift/add representation.
- Set Other Modes now decodes Z mode, Z update enable, Z compare enable, and primitive-depth source selection.
- There is still no Z memory read/write path or RDRAM hidden-bit backing store in the custom renderer.

## Implementation sequence (do not skip)

1. Add a typed, independently tested 18-bit 0.15.3 Z representation and exact encode/decode helpers for the 14-bit stored Z.
2. Add Delta Z compression/decompression, including zero, minimum, maximum, and saturation test vectors.
3. Extend the RDRAM abstraction with hidden-bit read/write for each 16-bit word. Do not fake these bits in ordinary color RAM bytes.
4. Add bounded Z-word load/store helpers that preserve neighboring memory and hidden bits.
5. Decode Set Z Image, Set Primitive Depth, and the relevant Set Other Modes fields.
6. Implement the documented compare predicates and then the four mode-specific decisions, using coverage and blender reference behavior.
7. Keep the custom renderer disabled for normal game loading until conformance tests pass.

## Primary references

- Nintendo 64 Programming Manual, Chapter 15, section 15.5.8 “Z Calculation” and section 15.5.9 “Z Image Format”: https://jrra.zone/n64/doc/pro-man/pro15/15-05.htm
- Nintendo 64 SDK gDPSetPrimDepth: https://jrra.zone/n64/doc/n64man/gdp/gDPSetPrimDepth.htm
- Nintendo 64 SDK gDPSetDepthSource: https://jrra.zone/n64/doc/n64man/gdp/gDPSetDepthSource.htm
- Angrylion RDP comments, “Z Comparison”: https://emudev.org/2021/09/21/Angrylion_RDP_Comments

This is a hardware-research note, not a claim of complete cycle-accurate emulation. Verify edge cases against an established RDP implementation and test ROMs before treating the behavior as conformant.
## Implementation progress (2026-12-27)

- Added rdp_depth.h/.cpp with bounded Z encode/decode and Delta-Z encode/decode helpers.
- Added exhaustive tests across all 262,144 internal Z values and all 65,536 Delta-Z inputs. The tests verify monotonic encoding, quantization direction, per-exponent precision step, and priority-code behavior.
- Added typed state for Set Primitive Depth and the Z-related Set Other Modes fields.
- CI now compiles the codec in the independent RDP test executable and includes the new source in the custom renderer build.
- This is still a codec/state milestone only: depth interpolation units, hidden-bit memory, Z compare modes, and actual framebuffer/Z-buffer commit are not complete.

## Hidden-bit storage and Z-word layout

The custom renderer now has an isolated sideband store with two hidden bits per 16-bit RDRAM word. The store is bounds-checked and does not place hidden bits into ordinary RDRAM bytes. Z-word pack/unpack helpers encode the 14-bit Z value into visible bits 15:2, place Delta-Z bits 3:2 into visible bits 1:0, and keep Delta-Z bits 1:0 in the sideband. Unit tests cover neighboring hidden-bit entries, invalid indexes/values, maximum Z, and packed Delta-Z reconstruction. This is still a codec/storage primitive: it is not yet connected to the live RDP Z-image read/write path or triangle depth compare/commit.


## RDRAM access and comparison model (2026-12-27)

- Delta-Z normalization now has its own helper. It rounds the derivative sum to the RDP's normalized power-of-two representation, including the special zero and one cases, before 4-bit storage encoding.
- `RdpDepthMemory` wraps the core's word-swizzled RDRAM byte view. It reads/writes aligned 16-bit Z words, preserves unrelated RDRAM bytes, and stores the two hidden bits in an independent sideband entry for each halfword. All address, alignment, and sideband bounds are checked before a write.
- `rdp_evaluate_z_compare` now models the opaque, interpenetrating, transparent, and decal decisions, including stored-Z precision adjustment, the Delta-Z comparison interval, coverage overflow, interpenetrating coverage adjustment, and compare-disabled blending flags.
- CI tests exercise the memory path and each comparison mode. The helper remains isolated: the custom triangle rasterizer does not yet feed its interpolated depth and coverage through this comparator, and the frame-buffer/blender commit sequence is not integrated. No game is routed through this path.

The remaining work is to connect triangle Z/Delta-Z interpolation to this memory/comparator API, port the full blender-related Delta-Z shifters and coverage/framebuffer read-modify-write behavior, then compare rendered output against established RDP references and test ROMs. Only after that validation should the custom path be considered for normal game loading.


## Pixel-Z source selection (2026-12-28)

- Added an explicit source-selection helper for the `Z source` bit decoded from Set Other Modes.
- Primitive mode converts the 15-bit primitive register to unsigned 0.15.3 and does not depend on the triangle candidate.
- Pixel mode accepts only a value explicitly marked valid and within the 18-bit 0.15.3 range. This is an intentional guard: the current triangle interpolation helper still outputs signed 16.16 raw samples, so those samples cannot be silently treated as blender Z.
- The helper does not normalize primitive Delta-Z or connect the comparator to coverage. Primitive Delta-Z remains a separate 16-bit input requiring its own verified pipeline treatment.
- Tests cover both source branches, invalid/unconverted triangle data, out-of-range values, invalid primitive input, null output, and unchanged output on rejection.


## Coverage-dependent interpolated-Z correction (2026-12-28)

- Added a standalone correction helper based on the Angrylion RDP span path: first form the 22-bit sample from the signed 16.16 accumulator (`(z >> 10) & 0x3fffff`), then apply the coverage-dependent correction.
- Full coverage uses `sz >> 3`. Partial coverage uses `((sz << 2) + offx * (dzdx >> 10) + offy * (dzdy >> 10)) >> 5`.
- The corrected value then follows the two-bit overflow class: classes 0/1 retain the low 18 bits, class 2 clamps to `0x3ffff`, and class 3 wraps to zero.
- Signed fixed-point shifts are implemented with explicit floor division to avoid relying on host signed-right-shift behavior. Output is committed only after validation.
- This helper is not yet connected to triangle row generation because the current coverage rasterizer does not yet expose the RDP's exact `offx/offy` derivatives for each sample. It also does not calculate Delta-Z or perform Z compare/write.
- Reference implementation inspected: Angrylion RDP `rasterizer.c` (`z_correct` and per-pixel `sz` formation): https://github.com/libretro/mupen64plus-libretro-nx/blob/8623e490a8773fcb6c10f424cebbdb0ac44e88ea/mupen64plus-video-angrylion/n64video/rdp/rasterizer.c

## Triangle-gradient Delta-Z (2026-12-28)

- Added `rdp_compute_triangle_delta_z_16_16`, which reproduces Angrylion's span-setup calculation from the signed 16.16 `dzdx` and `dzdy` gradients.
- Each gradient is reduced to its upper 16 bits. The RDP's `abs15` operation is reproduced exactly: if bit 15 is set, use `(~value) & 0x7fff`; otherwise use the value unchanged.
- The two components are added, truncated to 16 bits, then passed through the existing `normalize_dzpix` behavior (including zero -> 1, one -> 3, and saturation -> 0x8000).
- This produces the normalized per-triangle Delta-Z consumed by the comparator and the 4-bit Z-memory encoder. Primitive-Z mode remains separate and must use the 16-bit primitive Delta-Z register instead of these gradients.
- Unit tests cover zero, positive and negative gradients, both axes, the one-value special case, saturation, and invalid output pointers.
- Reference: Angrylion's `edgewalker_for_prims` gradient setup and `normalize_dzpix` in `rasterizer.c`: https://github.com/libretro/mupen64plus-libretro-nx/blob/8623e490a8773fcb6c10f424cebbdb0ac44e88ea/mupen64plus-video-angrylion/n64video/rdp/rasterizer.c

## Primitive and pixel Delta-Z source selection (2026-12-28)

- Added `rdp_select_pixel_delta_z_source` to keep the two RDP sources distinct.
- Pixel-Z mode derives Delta-Z from the triangle gradients and uses the normalized `spans_dzpix` value.
- Primitive-Z mode preserves the complete 16-bit `SetPrimDepth` Delta-Z register. It must not be rounded to a power of two before the comparator.
- Corrected the comparator input contract: pixel Delta-Z is raw RDP data, while memory Delta-Z is the decompressed power-of-two value from the Z image. The comparator selects the leading-one bit from the bitwise OR of these values, matching Angrylion's `deltaz_comparator_lut[dzpix | dzmem]`.
- Updated tests to cover non-power-of-two and zero primitive Delta-Z values, as well as source selection and comparator acceptance.
- Reference: Angrylion RDP `zbuffer.c`, particularly `z_compare`, `dz_compress`, and the Delta-Z comparator LUT initialization: https://github.com/libretro/mupen64plus-libretro-nx/blob/8623e490a8773fcb6c10f424cebbdb0ac44e88ea/mupen64plus-video-angrylion/n64video/rdp/zbuffer.c


## Triangle-row depth-test integration (2026-12-29)

- Added a row-level depth stage connecting triangle coverage, per-pixel corrected Z, primitive/pixel Z-source selection, Delta-Z selection, depth compare, and optional Z-image writes.
- The Z-image halfword address is derived from the RDP depth-image base plus the row/pixel index multiplied by two bytes. All covered addresses and comparisons are preflighted before depth updates are committed.
- Existing memory coverage is an explicit per-pixel input. This stage does not guess it from framebuffer alpha or pretend that coverage storage is already modeled.
- Primitive-Z mode bypasses triangle interpolation and uses SetPrimDepth Z/Delta-Z. Pixel-Z mode evaluates the signed 16.16 triangle accumulator, obtains coverage derivative offsets, and applies RDP correction before compare.
- This remains an isolated software RDP pipeline stage. It is not connected to normal game loading, the display path, or a Vulkan GPU backend.


### Depth-image row stride correction

The row depth stage now uses `RdpState::color_image.width` (the active SetColorImage width) as the Z-image row stride, rather than the number of pixels processed by the current row. It rejects a zero color-image width or a row wider than that image. This avoids incorrectly packing successive scanlines when processing a clipped/partial row.
