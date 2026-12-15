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
if old not in source:
    raise SystemExit("Could not find complete_frame insertion point")
path.write_text(source.replace(old, new, 1))
print("Applied ParaLLEl-RDP sync-index guard")
