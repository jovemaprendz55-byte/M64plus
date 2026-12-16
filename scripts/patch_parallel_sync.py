#!/usr/bin/env python3
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
source = path.read_text()

# Experimental Vulkan-only test: avoid blocking the CPU at RDP SyncFull.
# The normal frame/swapchain synchronization remains enabled in begin_frame().
old_sync = "bool synchronous = true, divot_filter = true, gamma_dither = true;"
new_sync = "bool synchronous = false, divot_filter = true, gamma_dither = true;"
if source.count(old_sync) != 1:
    raise SystemExit("Could not find unique ParaLLEl-RDP synchronous flag")
source = source.replace(old_sync, new_sync, 1)
print("Applied experimental ParaLLEl-RDP non-blocking SyncFull test")

# Vulkan-only performance test: avoid blending the previous VI frame during
# scanout. The N64 frame is still scanned out normally; this only disables the
# extra previous-frame blend/deinterlace path on mobile GPUs.
old_interlace = "bool interlacing = true, super_sampled_read_back = false, super_sampled_dither = true;"
new_interlace = "bool interlacing = false, super_sampled_read_back = false, super_sampled_dither = true;"
if source.count(old_interlace) != 1:
    raise SystemExit("Could not find unique ParaLLEl-RDP interlacing flag")
source = source.replace(old_interlace, new_interlace, 1)
print("Applied Vulkan-only scanout optimization: previous-frame blending disabled")

old = """\tunsigned index = vulkan->get_sync_index(vulkan->handle);

\tif (!image)
"""
new = """\tunsigned index = vulkan->get_sync_index(vulkan->handle);

\t// Refresh the per-sync-index arrays after a SurfaceView/swapchain resize.
\tunsigned mask = vulkan->get_sync_index_mask(vulkan->handle);
\tunsigned required_slots = 0;
\tfor (unsigned i = 0; i < 32; i++)
\t\tif (mask & (1u << i))
\t\t\trequired_slots = i + 1;
\tif (required_slots > retro_images.size())
\t{
\t\tretro_images.resize(required_slots);
\t\tretro_image_handles.resize(required_slots);
\t\tlog_cb(RETRO_LOG_INFO, "ParaLLEl-RDP: resized sync image slots to %u.\\n", required_slots);
\t}
\tif (index >= retro_images.size())
\t{
\t\tlog_cb(RETRO_LOG_ERROR, "ParaLLEl-RDP: sync index %u exceeds image slots %u (mask=0x%08x).\\n",
\t\t\tindex, unsigned(retro_images.size()), mask);
\t\treturn;
\t}

\tif (!image)
"""
if source.count(old) != 1:
    raise SystemExit("Could not find unique complete_frame insertion point")
path.write_text(source.replace(old, new, 1))
print("Applied ParaLLEl-RDP sync-index guard")

# ARM64 optimization: vectorize the masked RDRAM merge using NEON.
# Preserve the scalar implementation's exact rule: any non-zero mask byte
# selects the corresponding source byte (not merely the high bit).
core_file = path.parent / "parallel-rdp" / "parallel-rdp" / "rdp_device.cpp"
core = core_file.read_text()

old_include = """#ifdef __SSE2__
#include <emmintrin.h>
#endif
"""
new_include = """#ifdef __SSE2__
#include <emmintrin.h>
#endif

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#endif
"""
if core.count(old_include) != 1:
    raise SystemExit("Could not find unique SIMD include block in rdp_device.cpp")
core = core.replace(old_include, new_include, 1)

old_branch = """\t}
#else
\tauto * __restrict data32 = reinterpret_cast<const uint32_t *>(data_src);
"""
new_branch = """\t}
#elif defined(__aarch64__) || defined(__ARM_NEON)
\tsize_t i = 0;
\tconst uint8x16_t zero = vdupq_n_u8(0);
\tfor (; i + 16 <= size; i += 16)
\t{
\t\tuint8x16_t data = vld1q_u8(data_src + i);
\t\tuint8x16_t mask = vld1q_u8(masked_src + i);
\t\tuint8x16_t old = vld1q_u8(dst + i);
\t\tuint8x16_t select = vmvnq_u8(vceqq_u8(mask, zero));
\t\tvst1q_u8(dst + i, vbslq_u8(select, data, old));
\t}

\t// Keep the original word/byte behavior for any tail shorter than 16 bytes.
\tauto * __restrict data32 = reinterpret_cast<const uint32_t *>(data_src);
\tauto * __restrict mask32 = reinterpret_cast<const uint32_t *>(masked_src);
\tauto * __restrict dst32 = reinterpret_cast<uint32_t *>(dst);
\tfor (size_t word = i >> 2; word < (size >> 2); word++)
\t{
\t\tauto mask = mask32[word];
\t\tif (mask == ~0u)
\t\t\tdst32[word] = data32[word];
\t\telse if (mask)
\t\t{
\t\t\tfor (unsigned j = 0; j < 4; j++)
\t\t\t\tif (masked_src[4 * word + j])
\t\t\t\t\tdst[4 * word + j] = data_src[4 * word + j];
\t\t}
\t}
#else
\tauto * __restrict data32 = reinterpret_cast<const uint32_t *>(data_src);
"""
if core.count(old_branch) != 1:
    raise SystemExit("Could not find unique masked_memcpy SIMD branch in rdp_device.cpp")
core_file.write_text(core.replace(old_branch, new_branch, 1))
print("Applied ARM64 NEON masked RDRAM merge")

# ARM64 fallback optimization: coalesce adjacent dirty 1 KiB pages before memcpy.
# Keep the exact list of page indices consumed by the resolve compute shader.
renderer_file = path.parent / "parallel-rdp" / "parallel-rdp" / "rdp_renderer.cpp"
renderer = renderer_file.read_text()
old_pages = """\t\t\tUtil::for_each_bit(indirect, [&](unsigned index) {
\t\t\t\tindex += base_index;
\t\t\t\tmasked_page_copies.push_back(index);
\t\t\t\tmemcpy(mapped_staging + ImplementationConstants::IncoherentPageSize * index,
\t\t\t\t       incoherent.host_rdram + ImplementationConstants::IncoherentPageSize * index,
\t\t\t\t       ImplementationConstants::IncoherentPageSize);
\t\t\t});"""
new_pages = """\t\t\tUtil::for_each_bit_range(indirect, [&](unsigned index, unsigned count) {
\t\t\t\tindex += base_index;
\t\t\t\tfor (unsigned i = 0; i < count; i++)
\t\t\t\t\tmasked_page_copies.push_back(index + i);
\t\t\t\tmemcpy(mapped_staging + ImplementationConstants::IncoherentPageSize * index,
\t\t\t\t       incoherent.host_rdram + ImplementationConstants::IncoherentPageSize * index,
\t\t\t\t       ImplementationConstants::IncoherentPageSize * count);
\t\t\t});"""
if renderer.count(old_pages) != 1:
    raise SystemExit("Could not find unique masked dirty-page copy block in rdp_renderer.cpp")
renderer_file.write_text(renderer.replace(old_pages, new_pages, 1))
print("Applied batched ARM64 dirty-page staging copies")

