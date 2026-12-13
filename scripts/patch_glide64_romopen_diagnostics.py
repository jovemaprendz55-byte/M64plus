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
    ("    grGlideShutdown ();\n\n    if (strstr (extensions, \"EVOODOO\"))", "    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: before grGlideShutdown\");\n    grGlideShutdown ();\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: after grGlideShutdown\");\n\n    if (strstr (extensions, \"EVOODOO\"))"),
    ("    if (strstr (extensions, \"EVOODOO\"))", "    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: checking EVOODOO extension\");\n    if (strstr (extensions, \"EVOODOO\"))"),
    ("  if (strstr (extensions, \"ROMNAME\"))\n  {", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: checking ROMNAME extension\");\n  if (strstr (extensions, \"ROMNAME\"))\n  {\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"ROMNAME extension advertised; resolving grSetRomName\");"),
    ("    grSetRomName = (void (FX_CALL *)(char*))grGetProcAddress (strSetRomName);\n    grSetRomName (name);", "    grSetRomName = (void (FX_CALL *)(char*))grGetProcAddress (strSetRomName);\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"grSetRomName resolved to %p\", (void*)grSetRomName);\n    if (grSetRomName != NULL) grSetRomName (name);\n    else __android_log_print(ANDROID_LOG_ERROR, \"Glide64-RomOpen\", \"grGetProcAddress returned null for grSetRomName\");"),
    ("  // **\n  return true;", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-RomOpen\", \"stage: RomOpen completed\");\n  // **\n  return true;"),
]
replacements.extend([
    ("  grGlideInit ();\n\n  // Select the Glide device", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before grGlideInit\");\n  grGlideInit ();\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"after grGlideInit\");\n\n  // Select the Glide device"),
    ("  grSstSelect (settings.card_id);\n\n  // Is mirroring allowed?", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before grSstSelect card=%d\", settings.card_id);\n  grSstSelect (settings.card_id);\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"after grSstSelect\");\n\n  // Is mirroring allowed?"),
    ("  const char *extensions = grGetString (GR_EXTENSION);", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before grGetString EXTENSION\");\n  const char *extensions = grGetString (GR_EXTENSION);\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"extensions=%p '%s'\", extensions, extensions ? extensions : \"(null)\");\n  if (!extensions) return FALSE;"),
    ("  const char *hardware = grGetString(GR_HARDWARE);", "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before grGetString HARDWARE\");\n  const char *hardware = grGetString(GR_HARDWARE);\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"hardware=%p '%s'\", hardware, hardware ? hardware : \"(null)\");\n  if (!hardware) return FALSE;"),
    ("  if (!gfx_context)\n    gfx_context = grSstWinOpen ((uintptr_t)NULL,", "  if (!gfx_context) {\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before grSstWinOpen res_data=0x%x\", res_data);\n    gfx_context = grSstWinOpen ((uintptr_t)NULL,"),
    ("    1);   // 1 auxillary buffer\n\n  if (!gfx_context)", "    1);   // 1 auxillary buffer\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"after grSstWinOpen context=%p\", gfx_context);\n  }\n\n  if (!gfx_context)"),
]);

replacements.extend([
    ("  unsigned int SST_type = GR_SSTTYPE_VOODOO;\n  if (strstr(hardware, \"Rush\")) {",
     "  unsigned int SST_type = GR_SSTTYPE_VOODOO;\n  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before hardware classification\");\n  if (strstr(hardware, \"Rush\")) {"),
    ("  // 2Mb Texture boundary\n  voodoo.has_2mb_tex_boundary",
     "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"hardware classification complete SST_type=%u evoodoo=%d\", SST_type, evoodoo);\n  // 2Mb Texture boundary\n  voodoo.has_2mb_tex_boundary"),
    ("  if (strstr(extensions, \" TEXUMA \")) {",
     "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before TEXUMA extension check\");\n  if (strstr(extensions, \" TEXUMA \")) {"),
    ("  wxUint32 res_data = settings.res_data;",
     "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"after TEXUMA check ev_fullscreen=%d evoodoo=%d\", ev_fullscreen, evoodoo);\n  wxUint32 res_data = settings.res_data;"),
    ("  else if (evoodoo)\n  {\n      GRWRAPPERFULLSCREENRESOLUTIONEXT grWrapperFullScreenResolutionExt =",
     "  else if (evoodoo)\n  {\n      __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before wrapper proc lookup\");\n      GRWRAPPERFULLSCREENRESOLUTIONEXT grWrapperFullScreenResolutionExt ="),
    ("      if (grWrapperFullScreenResolutionExt != NULL)\n      {",
     "      __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"wrapper proc=%p\", (void*)grWrapperFullScreenResolutionExt);\n      if (grWrapperFullScreenResolutionExt != NULL)\n      {"),
    ("      res_data = settings.res_data | 0x80000000;",
     "      res_data = settings.res_data | 0x80000000;\n      __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"EVOODOO res_data=0x%x\", res_data);"),
    ("  gfx_context = 0;\n\n  // Select the window",
     "  __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"before window selection fb_hwfbe_enabled=%d\", fb_hwfbe_enabled);\n  gfx_context = 0;\n\n  // Select the window"),
    ("  if (!gfx_context)\n    gfx_context = grSstWinOpen (",
     "  if (!gfx_context) {\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"calling grSstWinOpen res_data=0x%x\", res_data);\n    gfx_context = grSstWinOpen ("),
    ("    1);   // 1 auxillary buffer\n\n  if (!gfx_context)",
     "    1);   // 1 auxillary buffer\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"grSstWinOpen returned context=%p\", gfx_context);\n  }\n\n  if (!gfx_context)"),
]);

for old, new in replacements:
    if old not in text:
        raise SystemExit("Expected Glide64 source fragment not found: " + old[:100].replace("\n", "\\n"))
    text = text.replace(old, new, 1)

source.write_text(text)
print("Patched Glide64 RomOpen extension diagnostics:", source)
