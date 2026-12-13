#!/usr/bin/env python3
"""Add narrow RomOpen diagnostics and guard optional Glide extension strings."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
source = root / "mupen64plus-video-glide64mk2/upstream/src/Glide64/Main.cpp"
text = source.read_text()

replacements = [
    ("  rdp_reset ();\n", "  rdp_reset ();\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: rdp_reset complete\\n\");\n"),
    ("  switch (gfx.HEADER[BYTEADDR(0x3E)])\n", "  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: header=%p\\n\", gfx.HEADER);\n  if (gfx.HEADER == NULL) { WriteLog (M64MSG_WARNING, \"Glide64 RomOpen ERROR: ROM header pointer is null\\n\"); return false; }\n  switch (gfx.HEADER[BYTEADDR(0x3E)])\n"),
    ("  ReadSpecialSettings (name);\n\n  // get the name of the ROM", "  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: reading default settings\\n\");\n  ReadSpecialSettings (name);\n\n  // get the name of the ROM"),
    ("  name[20] = 0;\n\n  // remove all trailing spaces", "  name[20] = 0;\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: ROM title copied\\n\");\n\n  // remove all trailing spaces"),
    ("  strncpy(rdp.RomName, name, sizeof(rdp.RomName));\n  ReadSpecialSettings (name);\n  ClearCache ();\n\n  CheckDRAMSize();", "  strncpy(rdp.RomName, name, sizeof(rdp.RomName));\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: ROM title='%s'\\n\", name);\n  ReadSpecialSettings (name);\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: special settings loaded\\n\");\n  ClearCache ();\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: cache cleared\\n\");\n\n  CheckDRAMSize();\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: DRAM checked\\n\");"),
    ("    grGlideInit ();\n    grSstSelect (0);", "    WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: before grGlideInit\\n\");\n    grGlideInit ();\n    WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: after grGlideInit\\n\");\n    grSstSelect (0);\n    WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: after grSstSelect\\n\");"),
    ("  const char *extensions = grGetString (GR_EXTENSION);", "  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: before grGetString\\n\");\n  const char *extensions = grGetString (GR_EXTENSION);\n  WriteLog (M64MSG_WARNING, \"Glide64 RomOpen stage: extensions=%p\\n\", extensions);\n  if (extensions == NULL) { WriteLog (M64MSG_WARNING, \"Glide64 RomOpen warning: extension string is null; using empty string\\n\"); extensions = \"\"; }"),
    ("    grSetRomName (name);", "    if (grSetRomName != NULL) grSetRomName (name);\n    else WriteLog (M64MSG_WARNING, \"Glide64 RomOpen warning: grSetRomName address is null\\n\");"),
]
for old, new in replacements:
    if old not in text:
        raise SystemExit("Expected Glide64 source fragment not found: " + old[:100].replace("\n", "\\n"))
    text = text.replace(old, new, 1)

source.write_text(text)
print("Patched Glide64 RomOpen diagnostics:", source)
