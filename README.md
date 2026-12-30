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
of what it replaces and never closes OBS. Leave OBS open during installation and restart it when you are ready to use the new version.

By hand, with OBS closed, put the file of the [latest release](../../releases/latest) in:

| System | Folder |
| --- | --- |
| Linux | `~/.config/obs-studio/plugins/streamerz-obs/bin/64bit/streamerz-obs.so` |
| Windows | `%ProgramData%\obs-studio\plugins\streamerz-obs\bin\64bit\streamerz-obs.dll` |

To remove it, close OBS and delete the `streamerz-obs` folder. Links already written stay in OBS.

## Troubleshooting

In OBS, open **Help > Log Files > View Current Log** and search for Streamerz. The startup line gives
the release, build and protocol, or says where registration stopped. In Streamerz, select **OBS** and
**Everything** on the Log page for request times and results. No scene settings or pictures are included
in these entries.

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

## Optional face filters

A second module, `streamerz-face`, puts looks on the streamer's own face: glasses, hats, animals, makeup, bends and
effects. It is built, released and installed apart, and nothing of it is in the module above.

- [docs/FACE.md](docs/FACE.md): how it works, what it costs, building and testing.
- [docs/LOOKS.md](docs/LOOKS.md): how to draw a look.

It is GPL-3.0-or-later, with Google's MediaPipe models (Apache-2.0) and ncnn (BSD-3-Clause).
