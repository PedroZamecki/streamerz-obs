#!/usr/bin/env python3
"""Writes dist/component.json: what this release is, what it needs and its files.

Streamerz reads it to pick the newest release that fits, after checking that SHA256SUMS, which lists
it, is signed. The format is shared by every part Streamerz installs (docs/COMPONENTS.md there).
"""
import hashlib
import json
from pathlib import Path
import sys

# The vendor requests this release answers, and the oldest Streamerz that knows them.
PROTOCOL = {"min": 2, "max": 2}
DESKTOP = "1.16.0"
# OBS keeps its module interface within a major version; newer ones are added once tried.
OBS_MAX_MAJOR = 33
FILES = {
    "streamerz-obs-linux-x86_64.so": ("linux", "x86_64", b"\x7fELF"),
    "streamerz-obs-windows-x86_64.dll": ("windows", "x86_64", b"MZ"),
}


def component(dist, version):
    builds = {(dist / f"build-id-{os}").read_text().strip() for os in ("linux", "windows")}
    minimums = {(dist / f"minimum-obs-{os}").read_text().strip() for os in ("linux", "windows")}
    if len(builds) != 1 or len(minimums) != 1:
        raise SystemExit(f"the builds differ: {sorted(builds)} {sorted(minimums)}")
    files = []
    for name, (system, arch, magic) in FILES.items():
        data = (dist / name).read_bytes()
        if not data.startswith(magic) or len(data) < 10_000:
            raise SystemExit(f"{name} is not a module")
        files.append({"os": system, "arch": arch, "name": name, "size": len(data),
                      "sha256": hashlib.sha256(data).hexdigest()})
    return {"schema": 1, "id": "obs-module", "version": version, "build": builds.pop(),
            "protocol": PROTOCOL, "desktop": {"min": DESKTOP},
            "obs": {"min": minimums.pop(), "maxMajor": OBS_MAX_MAJOR}, "files": files}


if __name__ == "__main__":
    folder, release = Path(sys.argv[1]), sys.argv[2]
    (folder / "component.json").write_text(json.dumps(component(folder, release), indent=2) + "\n")
    for extra in [*folder.glob("build-id-*"), *folder.glob("minimum-obs-*")]:
        extra.unlink()
