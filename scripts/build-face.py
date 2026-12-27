#!/usr/bin/env python3
"""Builds the face filters beside the ordinary module, with all they need, in one go.

    python3 -P scripts/build-face.py [BUILD FOLDER]

The first time it gets Google's face models and ncnn's sources (about 20 MB, checked against the sums in
face-dependencies.cmake) and takes some minutes. After that only what changed is built. Archives that are already in
BUILD/face, as model.zip and ncnn.zip, are not fetched again. Streamerz runs this itself in development.
"""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build").resolve()


def run(*command, **more):
    print("+", *command, flush=True)
    subprocess.run([str(part) for part in command], check=True, **more)


def main():
    needs = BUILD / "face"
    needs.mkdir(parents=True, exist_ok=True)
    runtime = needs / "runtime/dist/lib/cmake/ncnn"
    if not (needs / "model/selfie_segmenter_landscape.tflite").is_file() or not (needs / "ncnn").is_dir():
        run("cmake", "-P", ROOT / "scripts/face-dependencies.cmake", cwd=needs)
    if not (runtime / "ncnnConfig.cmake").is_file():
        run(sys.executable, "-P", ROOT / "scripts/build-face-runtime.py", "ncnn", "runtime", cwd=needs)
    fresh = [] if (BUILD / "CMakeCache.txt").is_file() else ["-DCMAKE_BUILD_TYPE=Release", "-DSTREAMERZ_OBS_SDK=ON"]
    run("cmake", "-S", ROOT, "-B", BUILD, *fresh, "-DSTREAMERZ_FACE=ON", f"-DSTREAMERZ_FACE_MODELS={needs / 'model'}",
        f"-Dncnn_DIR={runtime}")
    run("cmake", "--build", BUILD, "--config", "Release", "--parallel", "4", "--target", "streamerz-face")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(f"This step failed: {' '.join(error.cmd)}")
