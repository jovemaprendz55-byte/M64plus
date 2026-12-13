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
    ("  debugging = FALSE;\n", "  debugging = FALSE;\n  if (evoodoo) {\n    __android_log_print(ANDROID_LOG_WARN, \"Glide64-InitGfx\", \"Android EVOODOO: hardware framebuffer extension will be skipped\");\n  }\n"),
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
    ("  // Select the window\n\n  if (fb_hwfbe_enabled)\n", "  // Select the window\n\n  if (fb_hwfbe_enabled && !evoodoo)\n"),

]);

for old, new in replacements:
    if old not in text:
        raise SystemExit("Expected Glide64 source fragment not found: " + old[:100].replace("\n", "\\n"))
    text = text.replace(old, new, 1)

source.write_text(text)
print("Patched Glide64 RomOpen extension diagnostics:", source)


# Trace the Android wrapper's first window-open calls.  The EGL context is
# created successfully, so guard optional callbacks and identify the first
# Glide/OpenGL operation reached after VidExtFuncSetMode.
wrapper = root / "mupen64plus-video-glide64mk2/OGLglitchmainEGL.cpp"
wtext = wrapper.read_text()
if "#include <android/log.h>" not in wtext:
    wtext = '#include <android/log.h>\n' + wtext
wreplacements = [
    ("  CoreVideo_Init();",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before CoreVideo_Init ptr=%p", (void*)CoreVideo_Init);\n'
     '  if (!CoreVideo_Init) { __android_log_print(ANDROID_LOG_ERROR, "Glide64-Window", "CoreVideo_Init is null"); return false; }\n'
     '  CoreVideo_Init();\n'
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "after CoreVideo_Init");'),
    ("  CoreVideo_GL_SetAttribute(M64P_GL_CONTEXT_PROFILE_MASK, M64P_GL_CONTEXT_PROFILE_CORE);",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "GL_SetAttribute ptr=%p SetVideoMode=%p SetCaption=%p", (void*)CoreVideo_GL_SetAttribute, (void*)CoreVideo_SetVideoMode, (void*)CoreVideo_SetCaption);\n'
     '  if (!CoreVideo_GL_SetAttribute || !CoreVideo_SetVideoMode) { __android_log_print(ANDROID_LOG_ERROR, "Glide64-Window", "required video callback is null"); return false; }\n'
     '  CoreVideo_GL_SetAttribute(M64P_GL_CONTEXT_PROFILE_MASK, M64P_GL_CONTEXT_PROFILE_CORE);'),
    ("  if(CoreVideo_SetVideoMode(width, height, 0, fullscreen ? M64VIDEO_FULLSCREEN : M64VIDEO_WINDOWED, (m64p_video_flags) 0) != M64ERR_SUCCESS)",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before CoreVideo_SetVideoMode %dx%d", width, height);\n'
     '  if(CoreVideo_SetVideoMode(width, height, 0, fullscreen ? M64VIDEO_FULLSCREEN : M64VIDEO_WINDOWED, (m64p_video_flags) 0) != M64ERR_SUCCESS)'),
    ("  char caption[500];",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "after CoreVideo_SetVideoMode");\n'
     '  char caption[500];'),
    ("  CoreVideo_SetCaption(caption);",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before CoreVideo_SetCaption ptr=%p", (void*)CoreVideo_SetCaption);\n'
     '  if (CoreVideo_SetCaption) CoreVideo_SetCaption(caption);\n'
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "after CoreVideo_SetCaption");'),
    ("\tEGLLoader::loadEGLFunctions();",
     '\t__android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before second EGLLoader load");\n'
     '\tEGLLoader::loadEGLFunctions();\n'
     '\t__android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "after second EGLLoader load");'),
    ("  glViewport(0, viewport_offset, width, height);",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before glViewport");\n'
     '  glViewport(0, viewport_offset, width, height);\n'
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "after glViewport");'),
    ("  glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &nbTextureUnits);",
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "before glGetIntegerv MAX_TEXTURE_UNITS");\n'
     '  glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &nbTextureUnits);\n'
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "legacy MAX_TEXTURE_UNITS=%d", nbTextureUnits);\n'
     '  if (nbTextureUnits <= 0) { GLint fragmentUnits = 0; GLint combinedUnits = 0; glGetIntegerv(0x8872, &fragmentUnits); glGetIntegerv(0x8B4D, &combinedUnits); nbTextureUnits = fragmentUnits > 0 ? fragmentUnits : combinedUnits; __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "GLES texture units fragment=%d combined=%d selected=%d", fragmentUnits, combinedUnits, nbTextureUnits); }'),
    ("  glGetIntegerv(GL_AUX_BUFFERS, &nbAuxBuffers);",
     '  nbAuxBuffers = 0;\n'
     '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "GLES has no auxiliary buffers; using 0");'),
]
for old, new in wreplacements:
    if old not in wtext:
        raise SystemExit("Expected Glide64 wrapper fragment not found: " + old[:100].replace("\n", "\\\n"))
    wtext = wtext.replace(old, new, 1)
# Trace every extension query: this is the next uninstrumented operation
# after GLES texture-unit and auxiliary-buffer setup in grSstWinOpen.
old_probe = "  extensions = glGetString(GL_EXTENSIONS);\\n\\n  start = extensions;"
new_probe = (
    '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "isExtensionSupported(%s): before glGetString", extension);\\n'
    '  extensions = glGetString(GL_EXTENSIONS);\\n'
    '  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "isExtensionSupported(%s): extensions=%p", extension, extensions);\\n'
    '  if (!extensions) { __android_log_print(ANDROID_LOG_ERROR, "Glide64-Window", "GL_EXTENSIONS is null"); return 0; }\\n\\n'
    '  start = extensions;'
)
if old_probe not in wtext:
    raise SystemExit("Expected extension probe fragment not found")
wtext = wtext.replace(old_probe, new_probe, 1)
old_entry = "int isExtensionSupported(const char *extension)\\n{"
new_entry = 'int isExtensionSupported(const char *extension)\\n{\\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-Window", "enter isExtensionSupported(%s)", extension);'
if old_entry not in wtext:
    raise SystemExit("Expected isExtensionSupported entry not found")
wtext = wtext.replace(old_entry, new_entry, 1)
wrapper.write_text(wtext)
print("Patched Glide64 Android window-open diagnostics:", wrapper)
