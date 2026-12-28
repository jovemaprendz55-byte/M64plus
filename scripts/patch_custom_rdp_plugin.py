#!/usr/bin/env python3
import pathlib
import sys

core = pathlib.Path(sys.argv[1])
plugin = core / "mupen64plus-core/src/plugin/plugin.c"
header = core / "custom/mupen64plus-next_common.h"

src = plugin.read_text()
hdr = header.read_text()

def once(text, old, new, label):
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"{label}: expected one match, found {count}")
    return text.replace(old, new, 1)

src = once(src,
    "DEFINE_GFX(gln64);",
    "DEFINE_GFX(gln64);\nDEFINE_GFX(custom);",
    "custom GFX declarations")
src = once(src,
    "enum rdp_plugin_type current_rdp_type = RDP_PLUGIN_NONE;\nenum rsp_plugin_type current_rsp_type = RSP_PLUGIN_NONE;",
    "enum rdp_plugin_type current_rdp_type = RDP_PLUGIN_NONE;\nenum rsp_plugin_type current_rsp_type = RSP_PLUGIN_NONE;\nstatic int custom_rdp_enabled = 0;\n\nvoid plugin_set_custom_rdp_enabled(int enabled)\n{\n   custom_rdp_enabled = enabled != 0;\n   if (custom_rdp_enabled) current_rdp_type = RDP_PLUGIN_CUSTOM;\n}",
    "custom RDP selector")
src = once(src,
    "void plugin_connect_rdp_api(enum rdp_plugin_type type)\n{\n   switch (type)",
    "void plugin_connect_rdp_api(enum rdp_plugin_type type)\n{\n   if (custom_rdp_enabled) { current_rdp_type = RDP_PLUGIN_CUSTOM; return; }\n   switch (type)",
    "custom RDP override")
src = once(src,
    "       case RDP_PLUGIN_PARALLEL:\n#ifdef HAVE_PARALLEL_RDP\n          gfx = gfx_parallel;\n#endif\n          break;",
    "       case RDP_PLUGIN_PARALLEL:\n#ifdef HAVE_PARALLEL_RDP\n          gfx = gfx_parallel;\n#endif\n          break;\n       case RDP_PLUGIN_CUSTOM:\n          gfx = gfx_custom;\n          break;",
    "custom RDP dispatch")
hdr = once(hdr,
    "   RDP_PLUGIN_PARALLEL,\n   RDP_PLUGIN_MAX",
    "   RDP_PLUGIN_PARALLEL,\n   RDP_PLUGIN_CUSTOM,\n   RDP_PLUGIN_MAX",
    "custom RDP enum")
hdr = once(hdr,
    "void plugin_connect_rdp_api(enum rdp_plugin_type type);",
    "void plugin_connect_rdp_api(enum rdp_plugin_type type);\nvoid plugin_set_custom_rdp_enabled(int enabled);",
    "custom RDP setter declaration")
plugin.write_text(src)
header.write_text(hdr)
print("Patched fixed upstream Mupen64Plus revision with isolated custom RDP plugin dispatch.")
