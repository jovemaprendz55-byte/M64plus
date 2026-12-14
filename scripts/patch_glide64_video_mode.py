#!/usr/bin/env python3
"""Force Glide64's Android video output and render dimensions to 1600x720."""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
main = root / "mupen64plus-video-glide64mk2/upstream/src/Glide64/Main.cpp"
wrapper = root / "mupen64plus-video-glide64mk2/OGLglitchmainEGL.cpp"

s = main.read_text()
pattern = re.compile(
    r'(?m)^\s*settings\.scr_res_x\s*=\s*settings\.res_x\s*=\s*Config_ReadScreenInt\("ScreenWidth"\);\s*\n'
    r'\s*settings\.scr_res_y\s*=\s*settings\.res_y\s*=\s*Config_ReadScreenInt\("ScreenHeight"\);'
)
replacement = (
    '  // M64plus Android landscape target: render at 1600x720.\n'
    '  settings.scr_res_x = settings.res_x = 1600;\n'
    '  settings.scr_res_y = settings.res_y = 720;'
)
s, count = pattern.subn(replacement, s, count=1)
if count != 1:
    raise SystemExit("Could not locate the two ScreenWidth/ScreenHeight assignments in Main.cpp")
main.write_text(s)

s = wrapper.read_text()
pattern = re.compile(
    r'(?m)^\s*packedScreenResolution\.resolution\s*=\s*screen_resolution;\s*\n'
    r'\s*screen_width\s*=\s*width\s*=\s*packedScreenResolution\.width;\s*\n'
    r'\s*screen_height\s*=\s*height\s*=\s*packedScreenResolution\.height;'
)
replacement = (
    '  packedScreenResolution.resolution = screen_resolution;\n'
    '  // Force Android landscape render target to match the 1600x720 display.\n'
    '  packedScreenResolution.width = 1600;\n'
    '  packedScreenResolution.height = 720;\n'
    '  screen_width = width = 1600;\n'
    '  screen_height = height = 720;\n'
    '  printf("(II) M64plus forced Glide64 video mode: %dx%d\\n", width, height);'
)
s, count = pattern.subn(replacement, s, count=1)
if count != 1:
    raise SystemExit("Could not locate Glide64 packed screen resolution block")
wrapper.write_text(s)
print("Glide64 Android video mode forced to 1600x720")
