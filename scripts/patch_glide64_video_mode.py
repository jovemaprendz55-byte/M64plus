#!/usr/bin/env python3
"""Force Glide64's Android video output and internal render target to 1600x720."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
main = root / "mupen64plus-video-glide64mk2/upstream/src/Glide64/Main.cpp"
wrapper = root / "mupen64plus-video-glide64mk2/OGLglitchmainEGL.cpp"

s = main.read_text()
old = '  settings.scr_res_x = settings.res_x = Config_ReadScreenInt("ScreenWidth");\n  settings.scr_res_y = settings.res_y = Config_ReadScreenInt("ScreenHeight");'
new = '''  // M64plus Android landscape target: render at the full 1600x720 surface size.
  settings.scr_res_x = settings.res_x = 1600;
  settings.scr_res_y = settings.res_y = 720;'''
if old not in s:
    raise SystemExit("Main.cpp screen-size settings block not found; refusing partial patch")
main.write_text(s.replace(old, new, 1))

s = wrapper.read_text()
old = '''  packedScreenResolution.resolution = screen_resolution;
  screen_width = width = packedScreenResolution.width;
  screen_height = height = packedScreenResolution.height;'''
new = '''  packedScreenResolution.resolution = screen_resolution;
  // Force the Android landscape render target requested by M64plus.
  packedScreenResolution.width = 1600;
  packedScreenResolution.height = 720;
  screen_width = width = 1600;
  screen_height = height = 720;
  printf("(II) M64plus forced Glide64 video mode: %dx%d\\n", width, height);'''
if old not in s:
    raise SystemExit("OGLglitchmainEGL.cpp resolution block not found; refusing partial patch")
wrapper.write_text(s.replace(old, new, 1))
