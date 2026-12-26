# Streamerz OBS module

An optional OBS Studio module that gives [Streamerz](https://github.com/PedroZamecki/streamerz) more than
obs-websocket alone can. It answers a few requests on the connection Streamerz already has (the
`streamerz` vendor of obs-websocket), opens no port and does nothing until it is asked.

- **Scene links that OBS switches itself.** With Aitum Vertical, a link between a main scene and a
  vertical one is written as Aitum's own, so the vertical canvas changes with the main scene, with no
  wait, even with Streamerz closed.
- **OBS's own picture on the Stream page.** The scene as OBS already drew it, shown straight from the graphics
  card (Linux) or through shared memory, instead of drawing the overlays a second time.
- **Films.** Plays the moving parts of an overlay that never react for about a tenth of what the page or a video
  costs, see-through ones too.
- **Transitions.** Adds, changes and removes stingers and other transitions, which obs-websocket can't.
- **Aitum's scene list, up to date.** Vertical scenes made in Streamerz show there at once.
- **Finding expensive sources.** A one-second profile of what OBS spends on each source and filter.

It needs a 64-bit OBS 32 or 33 on Windows or Linux.

## Install

Streamerz downloads, checks and installs it for you: **Settings > Add-ons**. It asks first, keeps a copy
of what it replaces and never closes OBS.

By hand, with OBS closed, put the file of the [latest release](../../releases/latest) in:

| System | Folder |
| --- | --- |
| Linux | `~/.config/obs-studio/plugins/streamerz-obs/bin/64bit/streamerz-obs.so` |
| Windows | `%ProgramData%\obs-studio\plugins\streamerz-obs\bin\64bit\streamerz-obs.dll` |

To remove it, close OBS and delete the `streamerz-obs` folder. Links already written stay in OBS.

## Build

You need CMake, a C++17 compiler and Qt 6 (OBS's own version or older).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_OBS_SDK=ON   # pinned OBS headers, as releases
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_OBS_TEST=ON  # the OBS installed here, with tests
cmake --build build
env -u WAYLAND_DISPLAY LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a ctest --test-dir build --output-on-failure
```

The second one also needs the SIMDe headers on Linux. A development build of Streamerz beside this folder finds
the build by itself and offers it in **Add-ons**, where **Build again** runs these commands.

The tests run the module inside an isolated libobs, never in your OBS.

The requests are described in [docs/PROTOCOL.md](docs/PROTOCOL.md). How changes are made and released is in
[AGENTS.md](AGENTS.md).

## License

GPL-2.0-or-later, as OBS Studio. See [LICENSE](LICENSE).

## Optional face filter

The default build makes the ordinary plugin alone. The separate camera plugin requires
Python 3.10 or newer, the two pinned archives and CMake. Streamerz never needs Python,
a camera driver of its own or a separate model download at runtime.

The release builder runs the following from a new build directory. The dependency step
can reuse archives already placed there as `model.zip` and `ncnn.zip`. CMake verifies the
SHA-256 pins in [face-dependencies.cmake](scripts/face-dependencies.cmake) before extraction.

```sh
cmake -P ../scripts/face-dependencies.cmake
python3 ../scripts/build-face-runtime.py ncnn runtime
cmake -S .. -B . -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_FACE=ON -DSTREAMERZ_OBS_TEST=ON \
  -DSTREAMERZ_FACE_MODELS="$PWD/model" -DCMAKE_PREFIX_PATH="$PWD/runtime/dist"
cmake --build . --parallel 4
./tracking-test
./inference-test
env -u WAYLAND_DISPLAY xvfb-run -a ./face-test 60
env -u WAYLAND_DISPLAY xvfb-run -a ../scripts/face-gallery.sh gallery ./face-test
```

Use the installed OBS SDK and Qt 6 to run tests. The isolated tests create their own
synthetic source in libobs. No camera, running OBS, accounts or personal pictures are needed.
With tests enabled but no models, the standalone rendering test uses scripted landmarks
and the plugin answers `no_runner` without sampling a picture. Never distribute that build.

To compare Vulkan with CPU inference use a fresh build directory, add `--vulkan` to
the runtime build and run `inference-test --vulkan` and `face-test 60 --vulkan`.
On Linux `--system-glslang` selects an existing glslang installation. Check the renderer
name in the OBS log. Software OpenGL under Xvfb measures CPU rasterization.

On Windows use a developer PowerShell, an OBS SDK with the Direct3D 11 module, and Qt 6.
Put the OBS bin directory on PATH and add the SDK and Qt installation prefixes to
CMAKE_PREFIX_PATH. From a fresh subdirectory of the repository run the following.

```powershell
cmake -P ../scripts/face-dependencies.cmake
python ../scripts/build-face-runtime.py ncnn runtime
cmake -S .. -B . -A x64 -DSTREAMERZ_FACE=ON -DSTREAMERZ_OBS_TEST=ON "-DSTREAMERZ_FACE_MODELS=$PWD/model" "-Dncnn_DIR=$PWD/runtime/dist/lib/cmake/ncnn"
cmake --build . --config Release --parallel 4
./Release/tracking-test.exe
./Release/inference-test.exe
New-Item -ItemType Directory -Force gallery
$env:FACE_PICTURES = (Resolve-Path gallery).Path
./Release/face-test.exe 60
```

The benchmark splits its time between the unchanged source and three stacked effects at
1280 by 720 and 30 fps. CPU is a percentage of all logical processors. It reports RSS,
submission and sampled GPU time, deadline misses, lagged OBS frames and, with a model,
time from capture to inference. Pass 14400 for two hours per case. The renderer compares
tile differences against saved references to allow small rasterization differences. For a
reviewed artwork change, set FACE_PICTURES to an empty directory and run face-test, then
run `python3 scripts/face-reference.py DIRECTORY > tests/gallery.inc` on the 720p RGBA files.
The gallery script needs FFmpeg.

### Licensing and reproducibility

The combined optional plugin uses GPL-3.0-or-later, available under this project's
GPL-2.0-or-later terms. The [model license](https://github.com/google-ai-edge/mediapipe-samples/issues/407)
is Apache-2.0, [compatible with GPLv3](https://www.apache.org/licenses/GPL-compatibility.html).
The pinned ncnn source contains its BSD-3-Clause license and third-party notices in LICENSE.txt.
The CPU release includes those notices with the two licenses and the model modification notice.
No model, compiled runner or converted weights are committed. Conversion reads only the two
pinned TFLite graphs, with the Python standard library. It omits the separate blendshape
model. Mouth opening, brow height, smile and blink use ratios of geometric distances.
