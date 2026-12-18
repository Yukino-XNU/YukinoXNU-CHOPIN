#!/usr/bin/env python3
"""Invalidate LK objects when command-line settings change, without rebuilding
unchanged configurations. Only the selected output directory receives files.
"""
import json
import os
from pathlib import Path
import sys

path = Path(sys.argv[1])
values = {k.removeprefix("LK_CFG_"): v for k, v in os.environ.items() if k.startswith("LK_CFG_")}
data = json.dumps(values, sort_keys=True, indent=2) + "\n"
if not path.is_file() or path.read_text() != data:
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + f".{os.getpid()}.part")
    part.write_text(data)
    part.replace(path)
