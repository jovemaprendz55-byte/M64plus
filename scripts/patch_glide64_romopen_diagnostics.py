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

# The extension helper lives in the Android EGL wrapper, not Main.cpp.
signature = "int isExtensionSupported(const char *extension)\n{"
if signature not in wtext:
    raise SystemExit("Glide64 EGL extension helper not found")
if "Glide64-Extensions" not in wtext:
    wtext = wtext.replace(
        signature,
        signature + '\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-Extensions", "checking extension %s", extension ? extension : "(null)");\n  if (extension == NULL || *extension == 0) return 0;',
        1
    )
old_query = "  extensions = glGetString(GL_EXTENSIONS);"
if old_query not in wtext:
    raise SystemExit("Glide64 EGL extension query not found")
wtext = wtext.replace(
    old_query,
    '  extensions = glGetString(GL_EXTENSIONS);\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-Extensions", "GL_EXTENSIONS=%p", extensions);\n  if (extensions == NULL) return 0;',
    1
)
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
wrapper.write_text(wtext)
print("Patched Glide64 Android window-open diagnostics:", wrapper)


# The APK loads the "-egl" plugin inside an OpenGL ES context.  The upstream
# Android makefile previously built that target from the desktop OGL renderer,
# whose fixed-function entry points do not exist in GLES 3.x.  Reuse the
# dedicated OGLES renderer for this ABI while preserving the library name
# expected by the app and the AE CoreVideo/EGL bridge.
mk = root / "mupen64plus-video-glide64mk2/mupen64plus-video-glide64mk2.mk"
mktext = mk.read_text()
egl_marker = "LOCAL_MODULE := mupen64plus-video-glide64mk2-egl"
egl_start = mktext.index(egl_marker)
egl_end_marker = "include $(BUILD_SHARED_LIBRARY)"
egl_end = mktext.index(egl_end_marker, egl_start) + len(egl_end_marker)
egl_block = mktext[egl_start:egl_end]
expected = [
    "LOCAL_STATIC_LIBRARIES := $(MY_LOCAL_STATIC_LIBRARIES) EGLLoader",
    "$(SRCDIR)/Glitch64/OGLcombiner.cpp",
    "$(SRCDIR)/Glitch64/OGLgeometry.cpp",
    "$(SRCDIR)/../../OGLglitchmainEGL.cpp",
    "$(SRCDIR)/Glitch64/OGLtextures.cpp",
    "LOCAL_CFLAGS := $(MY_LOCAL_CFLAGS) -DEGL -DSDL_VIDEO_OPENGL -D_SDL_opengl_h",
    "LOCAL_CPPFLAGS := $(MY_LOCAL_CPPFLAGS) -include $(SRCDIR)/../../../ndkLibs/GL/GL/EGLLoader.h",
    "LOCAL_LDLIBS :=  $(MY_LOCAL_LDLIBS) -lEGL",
]
for fragment in expected:
    if fragment not in egl_block:
        raise SystemExit("Expected EGL target fragment not found; refusing renderer switch: " + fragment)
egl_block = egl_block.replace(
    "LOCAL_STATIC_LIBRARIES := $(MY_LOCAL_STATIC_LIBRARIES) EGLLoader",
    "LOCAL_STATIC_LIBRARIES := $(MY_LOCAL_STATIC_LIBRARIES)", 1)
egl_block = egl_block.replace("$(SRCDIR)/Glitch64/OGLcombiner.cpp", "$(SRCDIR)/Glitch64/OGLEScombiner.cpp", 1)
egl_block = egl_block.replace("$(SRCDIR)/Glitch64/OGLgeometry.cpp", "$(SRCDIR)/Glitch64/OGLESgeometry.cpp", 1)
egl_block = egl_block.replace("$(SRCDIR)/../../OGLglitchmainEGL.cpp", "$(SRCDIR)/Glitch64/OGLESglitchmain.cpp", 1)
egl_block = egl_block.replace("$(SRCDIR)/Glitch64/OGLtextures.cpp", "$(SRCDIR)/Glitch64/OGLEStextures.cpp", 1)
egl_block = egl_block.replace(
    "LOCAL_CFLAGS := $(MY_LOCAL_CFLAGS) -DEGL -DSDL_VIDEO_OPENGL -D_SDL_opengl_h",
    "LOCAL_CFLAGS := $(MY_LOCAL_CFLAGS) -DUSE_GLES", 1)
egl_block = egl_block.replace(
    "LOCAL_CPPFLAGS := $(MY_LOCAL_CPPFLAGS) -include $(SRCDIR)/../../../ndkLibs/GL/GL/EGLLoader.h",
    "LOCAL_CPPFLAGS := $(MY_LOCAL_CPPFLAGS)", 1)
egl_block = egl_block.replace(
    "LOCAL_LDLIBS :=  $(MY_LOCAL_LDLIBS) -lEGL",
    "LOCAL_LDLIBS :=  $(MY_LOCAL_LDLIBS) -lGLESv2", 1)
mktext = mktext[:egl_start] + egl_block + mktext[egl_end:]
mk.write_text(mktext)
print("Configured Glide64 EGL library to use the native OGLES renderer:", mk)

# Keep equivalent diagnostics on the GLES renderer actually compiled above.
ogles = root / "mupen64plus-video-glide64mk2/upstream/src/Glitch64/OGLESglitchmain.cpp"
otext = ogles.read_text()
if "#include <android/log.h>" not in otext:
    otext = '#include <android/log.h>\\n' + otext
ogles_signature = "int isExtensionSupported(const char *extension)\\n{"
if ogles_signature in otext and "Glide64-GLES-Extensions" not in otext:
    otext = otext.replace(
        ogles_signature,
        ogles_signature + '\\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Extensions", "checking %s", extension ? extension : "(null)");\\n  if (extension == NULL || *extension == 0) return 0;',
        1)
ogles_query = "  extensions = glGetString(GL_EXTENSIONS);"
if ogles_query in otext and "Glide64-GLES-Extensions" in otext and "GL_EXTENSIONS=%p" not in otext:
    otext = otext.replace(
        ogles_query,
        '  extensions = glGetString(GL_EXTENSIONS);\\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Extensions", "GL_EXTENSIONS=%p", extensions);\\n  if (extensions == NULL) return 0;',
        1)
if "Glide64-GLES-Window" not in otext:
    otext = otext.replace(
        "  CoreVideo_Init();",
        '  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Window", "before CoreVideo_Init");\\n  CoreVideo_Init();\\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Window", "after CoreVideo_Init");',
        1)
    otext = otext.replace(
        "  if(CoreVideo_SetVideoMode(width, height, 0, fullscreen ? M64VIDEO_FULLSCREEN : M64VIDEO_WINDOWED, (m64p_video_flags) 0) != M64ERR_SUCCESS)",
        '  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Window", "before CoreVideo_SetVideoMode %dx%d", width, height);\\n  if(CoreVideo_SetVideoMode(width, height, 0, fullscreen ? M64VIDEO_FULLSCREEN : M64VIDEO_WINDOWED, (m64p_video_flags) 0) != M64ERR_SUCCESS)',
        1)
    otext = otext.replace(
        "  char caption[500];",
        '  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Window", "after CoreVideo_SetVideoMode");\\n  char caption[500];',
        1)
    otext = otext.replace(
        "  CoreVideo_SetCaption(caption);",
        '  CoreVideo_SetCaption(caption);\\n  __android_log_print(ANDROID_LOG_WARN, "Glide64-GLES-Window", "after CoreVideo_SetCaption");',
        1)
ogles.write_text(otext)
print("Added GLES renderer diagnostics:", ogles)
