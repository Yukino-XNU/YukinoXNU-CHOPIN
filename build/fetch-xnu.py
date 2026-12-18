#!/usr/bin/env python3
"""Fetch the pinned, unmodified XNU source on macOS or Linux. Never build it here."""
import json
from pathlib import Path
import subprocess


def main():
    root = Path(__file__).resolve().parent.parent
    source = json.loads((root / "xnu/source.json").read_text())
    destination = root / source["directory"]

    def git(*args):
        return subprocess.check_output(["git", "-C", str(destination), *args], text=True).strip()

    if destination.exists():
        if not (destination / ".git").is_dir():
            raise ValueError("existing destination is not an XNU checkout; refusing to overwrite")
        if git("rev-parse", "HEAD") != source["commit"] or git("status", "--porcelain"):
            raise ValueError("existing XNU checkout differs from pin; refusing to reset source")
        if git("remote", "get-url", "origin") != source["repository"]:
            raise ValueError("existing XNU origin differs from manifest")
    else:
        destination.mkdir(parents=True)
        git("init", "--quiet")
        git("remote", "add", "origin", source["repository"])
        git("fetch", "--quiet", "--depth=1", "origin", "refs/tags/" + source["tag"])
        if git("rev-parse", "FETCH_HEAD^{commit}") != source["commit"]:
            raise ValueError("upstream tag no longer matches pin; refusing checkout")
        git("-c", "advice.detachedHead=false", "checkout", "--quiet", "--detach", source["commit"])
    report = root / "out/xnu/source.json"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps({**source, "path": str(destination), "clean": True,
                                  "compiled": False}, indent=2) + "\n")
    print(f"Unmodified XNU {source['tag']}: {destination}")
    print("Source fetch only; kernel build dependencies and the MT6985 port are separate.")


if __name__ == "__main__":
    main()
