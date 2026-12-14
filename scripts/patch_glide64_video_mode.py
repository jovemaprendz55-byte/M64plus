#!/usr/bin/env python3
"""Force the Android Glide64 EGL video mode to 1600x720."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
wrapper = root / "mupen64plus-video-glide64mk2/OGLglitchmainEGL.cpp"
s = wrapper.read_text()
old = "packedScreenResolution.resolution = screen_resolution;"
if old not in s:
    raise SystemExit("Glide64 EGL screen-resolution assignment not found")
if "M64plus forced Glide64 video mode" in s:
    print("Glide64 EGL video mode already forced to 1600x720")
    raise SystemExit(0)
new = """packedScreenResolution.resolution = screen_resolution;
  // Force the Android EGL render target to the device's landscape resolution.
  packedScreenResolution.width = 1600;
  packedScreenResolution.height = 720;
  screen_width = width = 1600;
  screen_height = height = 720;
  printf("(II) M64plus forced Glide64 video mode: %dx%d\\n", width, height);"""
s = s.replace(old, new, 1)
wrapper.write_text(s)
print("Glide64 Android EGL video mode forced to 1600x720")
