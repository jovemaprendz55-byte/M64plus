#!/usr/bin/env python3
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
source = path.read_text()
old = "bool ubershader = false;"
new = "bool ubershader = true;"
if source.count(old) != 1:
    raise SystemExit("Could not find unique ParaLLEl-RDP ubershader default")
path.write_text(source.replace(old, new, 1))
print("Applied experimental ParaLLEl-RDP ubershader path")
