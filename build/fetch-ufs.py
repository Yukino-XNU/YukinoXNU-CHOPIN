#!/usr/bin/env python3
"""Fetch the complete pinned MT6985 UFS source and its platform headers."""
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent


def main():
    pin = json.loads((ROOT / "platform/mediatek/MT6985/ufs-source.json").read_text())
    destination = ROOT / pin["directory"]
    if not destination.resolve().is_relative_to((ROOT / "build/tools").resolve()):
        raise ValueError("source destination must be under build/tools")
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0"}

    def git(*args):
        return subprocess.check_output(["git", "-c", "credential.helper=", "-C", str(destination),
                                        *args], text=True, env=env).strip()

    if destination.exists():
        if not (destination / ".git").is_dir():
            raise ValueError("source destination is not a checkout; refusing overwrite")
        if git("remote", "get-url", "origin") != pin["repository"]:
            raise ValueError("source origin differs from pin")
        if git("rev-parse", "HEAD") != pin["commit"] or git("status", "--porcelain"):
            raise ValueError("source checkout differs from pin; refusing reset")
    else:
        destination.mkdir(parents=True)
        git("init", "--quiet")
        git("remote", "add", "origin", pin["repository"])
        git("config", "remote.origin.promisor", "true")
        git("config", "remote.origin.partialclonefilter", "blob:none")
        git("sparse-checkout", "init", "--cone")
        git("sparse-checkout", "set", *pin["paths"])
        git("fetch", "--quiet", "--filter=blob:none", "--depth=1", "origin", pin["commit"])
        if git("rev-parse", "FETCH_HEAD^{commit}") != pin["commit"]:
            raise ValueError("fetched source does not match pin")
        git("-c", "advice.detachedHead=false", "checkout", "--quiet", "--detach", pin["commit"])
    for required in ("drivers/scsi/ufs/ufshcd.c", "drivers/scsi/ufs/ufs-mediatek.c",
                     "drivers/scsi/ufs/ufs-mediatek-mcq.c", "drivers/phy/mediatek/phy-mtk-ufs.c"):
        if not (destination / required).is_file():
            raise ValueError("incomplete UFS source checkout: " + required)
    report = ROOT / "out/platform/mt6985/ufs-source.json"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps({**pin, "clean": True, "source_only": True,
                                  "linux_driver_linked_into_xnu": False}, indent=2) + "\n")
    print(f"Pinned MT6985 UFS source: {destination}")


if __name__ == "__main__":
    main()
