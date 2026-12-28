#!/usr/bin/env python3
"""Add fail-fast EGL/OpenGL diagnostics to the pinned M64Plus AE bridge."""
import sys
from pathlib import Path
root = Path(sys.argv[1])
p = root / "ae-bridge/src/ae_bridge.cpp"
s = p.read_text()
old = """\t\tEGLLoader::loadEGLFunctions();

\t\tconst char * strVersion = reinterpret_cast<const char*>(g_glGetString(GL_VERSION));
\t\tisGLES2 = strstr(strVersion, "OpenGL ES 2") != nullptr;
"""
new = """\t\tEGLLoader::loadEGLFunctions();

\t\t// Fail safely instead of allowing Glide64 RomOpen to call null GL pointers.
\t\tconst char * strVersion = g_glGetString
\t\t        ? reinterpret_cast<const char*>(g_glGetString(GL_VERSION)) : nullptr;
\t\tLOGI("Glide64 EGL: display=%p context=%p surface=%p version=%s",
\t\t     display, context, surface, strVersion ? strVersion : "<null>");
\t\tLOGI("Glide64 GL entrypoints: GetString=%p GetIntegerv=%p Clear=%p Viewport=%p "
\t\t     "BindTexture=%p GenTextures=%p TexImage2D=%p DrawArrays=%p Enable=%p Disable=%p",
\t\t     reinterpret_cast<void*>(g_glGetString),
\t\t     reinterpret_cast<void*>(g_glGetIntegerv),
\t\t     reinterpret_cast<void*>(g_glClear),
\t\t     reinterpret_cast<void*>(g_glViewport),
\t\t     reinterpret_cast<void*>(g_glBindTexture),
\t\t     reinterpret_cast<void*>(g_glGenTextures),
\t\t     reinterpret_cast<void*>(g_glTexImage2D),
\t\t     reinterpret_cast<void*>(g_glDrawArrays),
\t\t     reinterpret_cast<void*>(g_glEnable),
\t\t     reinterpret_cast<void*>(g_glDisable));
\t\tif (strVersion == nullptr || g_glGetIntegerv == nullptr ||
\t\t    g_glClear == nullptr || g_glViewport == nullptr ||
\t\t    g_glBindTexture == nullptr || g_glGenTextures == nullptr ||
\t\t    g_glTexImage2D == nullptr || g_glDrawArrays == nullptr ||
\t\t    g_glEnable == nullptr || g_glDisable == nullptr) {
\t\t    LOGE("Glide64 EGL: required OpenGL function missing; aborting video mode");
\t\t    return M64ERR_INVALID_STATE;
\t\t}
\t\tisGLES2 = strstr(strVersion, "OpenGL ES 2") != nullptr;
"""
if old not in s:
    raise SystemExit("Expected EGLLoader block not found; refusing unsafe patch")
p.write_text(s.replace(old, new, 1))
