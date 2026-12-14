#!/usr/bin/env python3
"""Force Glide64's configured render dimensions and Android EGL mode to 1600x720."""
import sys
from pathlib import Path

root = Path(sys.argv[1])

# Set the dimensions at the source: Main.cpp copies these into Glide64's
# screen/render settings before calling grSstWinOpen.
main = root / "mupen64plus-video-glide64mk2/upstream/src/Glide64/Main.cpp"
s = main.read_text()
anchor = "PackedScreenResolution tmpRes = Config_ReadScreenSettings();"
marker = "// M64plus: use the full 1600x720 landscape render area."
if marker not in s:
    if anchor not in s:
        raise SystemExit("Glide64 Config_ReadScreenSettings anchor not found in Main.cpp")
    s = s.replace(anchor, anchor + """
  """ + marker + """
  tmpRes.width = 1600;
  tmpRes.height = 720;""", 1)
    main.write_text(s)
    print("Glide64 core render settings forced to 1600x720")
else:
    print("Glide64 core render settings already forced to 1600x720")

# Keep the EGL wrapper's window and viewport dimensions consistent.
wrapper = root / "mupen64plus-video-glide64mk2/OGLglitchmainEGL.cpp"
s = wrapper.read_text()
anchor = "packedScreenResolution.resolution = screen_resolution;"
marker = "M64plus forced Glide64 video mode"
if marker not in s:
    if anchor not in s:
        raise SystemExit("Glide64 EGL screen-resolution assignment not found")
    replacement = """packedScreenResolution.resolution = screen_resolution;
  // M64plus: keep the Android EGL target aligned with the core render area.
  packedScreenResolution.width = 1600;
  packedScreenResolution.height = 720;
  screen_width = width = 1600;
  screen_height = height = 720;
  printf("(II) M64plus forced Glide64 video mode: %dx%d\\n", width, height);"""
    s = s.replace(anchor, replacement, 1)
    wrapper.write_text(s)
    print("Glide64 Android EGL mode forced to 1600x720")
else:
    print("Glide64 Android EGL mode already forced to 1600x720")
