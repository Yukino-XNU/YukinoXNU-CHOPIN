#!/usr/bin/env python3
"""Decode YXS1 debug pstore copies; never edit or silently replace the raw log."""
import argparse
import json
from pathlib import Path
from pstore_log import decode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, help="write a new verified text file; refuses overwrite")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    try:
        result = decode(args.capture.read_bytes())
        if args.output:
            with args.output.open("x") as file:
                file.write(result["text"])
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    if args.json:
        print(json.dumps(result, indent=2))
    elif not args.output:
        print(result["text"], end="")
    else:
        print(f"{result['integrity']}; recovered={result['recovered']}; {args.output}")


if __name__ == "__main__":
    main()
