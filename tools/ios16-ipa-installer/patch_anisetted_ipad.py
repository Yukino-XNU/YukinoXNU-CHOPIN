#!/usr/bin/env python3
import os, re

src = "/root/yx/store16_stage/src/redwood_anisetted.mm"
txt = open(src, "r", encoding="utf-8", errors="ignore").read()
bak = src + ".bak_pre_ipad"
if not os.path.exists(bak):
    open(bak, "w", encoding="utf-8").write(txt)

if "yukino_ipad_server.h" not in txt:
    # Include right before int main(
    m = re.search(r'\nint\s+main\s*\(', txt)
    assert m, "main() not found in redwood_anisetted.mm"
    txt = txt[:m.start()] + '\n#include "yukino_ipad_server.h"\n' + txt[m.start():]

    # Call yukino_start_ipad_thread() right after main( opens
    m2 = re.search(r'\nint\s+main\s*\([^\)]*\)\s*\{', txt)
    assert m2, "main() body not found"
    txt = txt[:m2.end()] + "\n\tyukino_start_ipad_thread();\n" + txt[m2.end():]
    open(src, "w", encoding="utf-8").write(txt)
    print("PATCHED_ANISETTED_IPAD_OK")
else:
    print("ANISETTED_ALREADY_PATCHED")
