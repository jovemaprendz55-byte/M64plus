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

# Force the encoded resolution passed to grSstWinOpen in the EVOODOO path.
# The packed value is: fullscreen bit 31, height bits 16..30, width bits 0..15.
main_anchor = "res_data = settings.res_data | 0x80000000;"
main_marker = "// M64plus: force encoded 1600x720 before grSstWinOpen."
if main_marker not in s:
    if main_anchor not in s:
        raise SystemExit("Glide64 EVOODOO res_data assignment not found in Main.cpp")
    s = s.replace(main_anchor, main_anchor + """
      """ + main_marker + """
      res_data = 0x80000000u | (720u << 16) | 1600u;
      settings.res_data = res_data & 0x7fffffffu;
      settings.scr_res_x = settings.res_x = 1600;
      settings.scr_res_y = settings.res_y = 720;
      LOG("M64plus encoded Glide64 res_data=0x%08x (%ux%u)\\n", res_data, 1600u, 720u);""", 1)
    main.write_text(s)
    print("Glide64 grSstWinOpen encoded resolution forced to 1600x720")
else:
    print("Glide64 grSstWinOpen encoded resolution already forced to 1600x720")

# Force Glide64's aspect mode to stretch (mode 2) instead of preserving 4:3.
# ChangeSize() uses aspectmode 0 for 4:3, 1 for 16:9, 2 for stretch, 3 original.
aspect_anchor = 'settings.special_aspect = Config_ReadInt("aspect", "Aspect ratio: -1=Game default, 0=Force 4:3, 1=Force 16:9, 2=Stretch, 3=Original", -1, TRUE, FALSE);'
aspect_marker = "// M64plus: stretch the N64 image across the full 1600x720 display."
if aspect_marker not in s:
    if aspect_anchor not in s:
        raise SystemExit("Glide64 aspect setting anchor not found in Main.cpp")
    s = s.replace(aspect_anchor, aspect_anchor + """
  """ + aspect_marker + """
  settings.special_aspect = 2;
  settings.aspectmode = 2;
  LOG("M64plus Glide64 aspect mode forced to stretch (2)\\n");""", 1)
    main.write_text(s)
    print("Glide64 aspect mode forced to stretch")
else:
    print("Glide64 aspect mode already forced to stretch")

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
