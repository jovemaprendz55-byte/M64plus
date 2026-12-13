#!/usr/bin/env python3
"""Add direct Android Logcat diagnostics and defensive checks to Glide64 RomOpen."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
source = root / "mupen64plus-video-glide64mk2/upstream/src/Glide64/Main.cpp"
text = source.read_text()

if "#include <android/log.h>" not in text:
    text = '#include <android/log.h>\n' + text

replacements = [
    ("  rdp_reset ();\n", "  rdp_reset ();\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: rdp_reset complete\");\n"),
    ("  switch (gfx.HEADER[BYTEADDR(0x3E)])\n", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: header=%p\", gfx.HEADER);\n  if (gfx.HEADER == NULL) { __android_log_print(ANDROID_LOG_ERROR, \"Glide64-RomOpen\", \"ROM header pointer is null\"); return false; }\n  switch (gfx.HEADER[BYTEADDR(0x3E)])\n"),
    ("  ReadSpecialSettings (name);\n\n  // get the name of the ROM", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: reading default settings\");\n  ReadSpecialSettings (name);\n\n  // get the name of the ROM"),
    ("  name[20] = 0;\n\n  // remove all trailing spaces", "  name[20] = 0;\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: ROM title copied\");\n\n  // remove all trailing spaces"),
    ("  while (name[strlen(name)-1] == ' ')\n    name[strlen(name)-1] = 0;", "  while (name[0] != 0 && name[strlen(name)-1] == ' ')\n    name[strlen(name)-1] = 0;\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: ROM title='%s'\", name);"),
    ("  strncpy(rdp.RomName, name, sizeof(rdp.RomName));\n  ReadSpecialSettings (name);\n  ClearCache ();\n\n  CheckDRAMSize();", "  strncpy(rdp.RomName, name, sizeof(rdp.RomName));\n  ReadSpecialSettings (name);\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: special settings loaded\");\n  ClearCache ();\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: cache cleared\");\n\n  CheckDRAMSize();\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: DRAM checked\");"),
    ("    grGlideInit ();\n    grSstSelect (0);", "    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: before grGlideInit\");\n    grGlideInit ();\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: after grGlideInit\");\n    grSstSelect (0);\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: after grSstSelect\");"),
    ("  const char *extensions = grGetString (GR_EXTENSION);", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: before grGetString\");\n  const char *extensions = grGetString (GR_EXTENSION);\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: extensions ptr=%p value='%s'\", extensions, extensions ? extensions : \"(null)\");\n  if (extensions == NULL) { __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"extension string is null; using empty string\"); extensions = \"\"; }"),
    ("    grGlideShutdown ();\n\n    if (strstr (extensions, \"EVOODOO\"))", "    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: before grGlideShutdown\");\n    grGlideShutdown ();\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: after grGlideShutdown\");\n\n    if (strstr (extensions, \"EVOODOO\"))"),\n    ("    if (strstr (extensions, \"EVOODOO\"))", "    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: checking EVOODOO extension\");\n    if (strstr (extensions, \"EVOODOO\"))"),
    ("  if (strstr (extensions, \"ROMNAME\"))\n  {", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: checking ROMNAME extension\");\n  if (strstr (extensions, \"ROMNAME\"))\n  {\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"ROMNAME extension advertised; resolving grSetRomName\");"),
    ("    grSetRomName = (void (FX_CALL *)(char*))grGetProcAddress (strSetRomName);\n    grSetRomName (name);", "    grSetRomName = (void (FX_CALL *)(char*))grGetProcAddress (strSetRomName);\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"grSetRomName resolved to %p\", (void*)grSetRomName);\n    if (grSetRomName != NULL) grSetRomName (name);\n    else __android_log_print(ANDROID_LOG_ERROR, \"Glide64-RomOpen\", \"grGetProcAddress returned null for grSetRomName\");"),
    ("  // **\n  return true;", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: RomOpen completed\");\n  // **\n  return true;"),
]
for old, new in replacements:
    if old not in text:
        raise SystemExit("Expected Glide64 source fragment not found: " + old[:100].replace("\n", "\\n"))
    text = text.replace(old, new, 1)

source.write_text(text)
print("Patched Glide64 RomOpen extension diagnostics:", source)
