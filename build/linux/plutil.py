#!/usr/bin/env python3
"""The two plist operations needed by XNU, using Python's plist parser."""
import argparse
from pathlib import Path
import plistlib


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("-lint", action="store_true")
    action.add_argument("-convert", choices=("binary1", "xml1"))
    parser.add_argument("-s", action="store_true")
    parser.add_argument("files", type=Path, nargs="+")
    args = parser.parse_args()
    for path in args.files:
        data = plistlib.loads(path.read_bytes())
        if args.convert:
            fmt = plistlib.FMT_BINARY if args.convert == "binary1" else plistlib.FMT_XML
            encoded = plistlib.dumps(data, fmt=fmt, sort_keys=False)
            temporary = path.with_name(path.name + ".new")
            temporary.write_bytes(encoded)
            temporary.replace(path)


if __name__ == "__main__":
    main()
