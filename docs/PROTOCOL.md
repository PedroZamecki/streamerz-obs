# Requests

Vendor `streamerz` of obs-websocket 5, sent with `CallVendorRequest`. Every answer to a request other than
`version` has a `state`. Anything but the state meant for success changed nothing. Unknown fields are ignored on
both sides.

| Request | Since | Fields | Answer |
| --- | --- | --- | --- |
| `version` | 1 | | `version` (the number in this column), `build` (names the exact build), `release` (1.0.0 on), `profiling`, `links`, `adopt`, `view`, `textures` and `transitions` (3 on), `levels`, `verticalTransitions` and `films` (4 on) |
| `profile_begin` | 1 | | `token`, or `state` and what `profile_read` answers |
| `profile_read` | 1 | `token` | `state`, `budgetMs`, `truncated`, `rows` |
| `scene_links` | 2 | `width`, `height` | `state`, `links` |
| `scene_link` | 2 | `sceneUuid`, `width`, `height`, `scene` | `state`, `scene` |
| `scene_adopt` | 2 | the same | the same, and refuses to replace a different link |
| `view_open` | 3 | `sceneUuid`, `maxEdge`, `socket` (optional) | `state`, `name`, `width`, `height`, `stride`, and for textures `slots`, `format`, `modifier`, `rowBytes`, `offset` |
| `view_close` | 3 | `name` | `state` |
| `aitum_refresh` | 3 | | `state`, `changed` |
| `transitions` | 3 | | `state`, `transitions` |
| `transition_set` | 3 | `name`, `kind`, `settings` | `state` and the transition |
| `transition_remove` | 3 | `name` | `state` |
| `levels_open` | 4 | `inputs`: `[{"uuid"}]`, 1 to 64 | `state`, `name`, `count` |
| `vertical_transitions` | 4 | `width`, `height` | `state`, `transitions`, `current`, `scenes` |
| `vertical_transition_set` | 4 | `width`, `height`, `name`, `kind`, `settings`, `use` | the same |
| `vertical_transition_remove` | 4 | `width`, `height`, `name` | the same |
| `vertical_transition_scene` | 4 | `width`, `height`, `sceneUuid`, `name`, `ms` | the same |

## States

| State | Meaning |
| --- | --- |
| `ready` | Done. For `scene_link` and `scene_adopt`, OBS holds the link that came back |
| `invalid` | A field is missing or out of range |
| `unsupported` | This OBS has no canvases |
| `no_scene` | The scene isn't on the main canvas |
| `no_vertical` | No scene of that name on a vertical canvas of that size |
| `conflict` | `scene_adopt` found a different link and kept it. The transition is another kind, or one of OBS's own |
| `no_list` | Aitum Vertical has no list of scenes, or of transitions, in this OBS |
| `no_canvas` | No vertical canvas of that size |
| `no_input` | None of the inputs is there, or none has sound |
| `no_transition` | No transition of that name, and no `kind` to make one |
| `failed` | OBS didn't take the change |
| `busy`, `empty`, `expired` | Profile: someone else is sampling, nothing was measured, or the token is old |
| `busy` | Too many views are open, or a transition can't be removed while live or recording |
| `expired` | The view closed already |

## Profile

`profile_begin` starts a sample and gives a `token`. A second later `profile_read` with it returns the sample, once.
When OBS's own profiler is already open, `profile_begin` answers `ready` with its readings and no token. Times in `rows` are
nanoseconds: `source`, `filter` (empty for a source), `tickNs`, `cpuNs` and `gpuNs` (0 when the graphics driver
gives none). OBS has one set of profiler switches, so a sample running for someone else answers `busy`. A
sample nobody reads stops by itself after four seconds.

## Scene links

Aitum Vertical keeps a link in the main scene's settings, as
`"canvas": [{"width": 1080, "height": 1920, "scene": "Vertical Game"}]`. These requests read and write exactly
that, on OBS's UI thread, where Aitum does too.

- `scene_links` lists the main scenes linked on a vertical canvas of that size: `sceneUuid`, `sceneName` and
  `scene`, the vertical one.
- `scene_link` sets one, or removes it when `scene` is empty. It answers with the link OBS now holds. Links to
  other canvas sizes are kept.
- They need OBS built with canvases (31 or newer), else `links` and `adopt` are false in `version`.

## Views

`view_open` gives the picture of a scene as OBS draws it, on any canvas, for a program on the same computer. It is
drawn on the graphics card at `maxEdge` pixels (32 to 1920) on its longest side and copied into shared memory:
`name` for `shm_open` on Linux (only the same user can open it), or for `OpenFileMapping` on Windows.

| Offset | What |
| --- | --- |
| 0 | `uint32` magic `0x57565A53`, width, height, stride |
| 16 | `uint64` `want`, written by the reader |
| 24 | `uint64` `seq`, the number of the newest picture |
| 64 | two pictures of `stride * height` bytes, BGRA. Picture `seq` is in the half `seq % 2` |

Adding one to `want` asks for one picture, ready two frames later. Nothing is drawn unless it is asked for. A
reader that asks again while it copies may check `seq` afterwards: when it went up by more than one, the copy may
mix two pictures. After two seconds without being asked the scene no longer counts as shown (a browser source may
stop), and after thirty the view closes and its memory is gone. At most six views are open.

A canvas that shows this scene already has its picture: that one is copied, and the scene isn't drawn again.

### Textures

On Linux a picture can stay on the graphics card, which costs OBS almost nothing. The reader listens on a Unix
socket of its own (same user) and names it in `socket`. When the driver can share textures, the answer has
`slots` (3), and one byte arrives on the socket with that many DMA-BUF files (`SCM_RIGHTS`), one a slot. All are
described by `format` (DRM fourcc), `modifier` (a decimal string: it needs all 64 bits), `rowBytes` and `offset`.
Picture `seq` is in slot `seq % slots`, the memory carries only the header above, and `want` works the same. The
slot shown isn't drawn again before two more pictures were asked for.

Without `slots` in the answer the pictures are in memory. A reader that can't open the textures opens another view
without `socket`. OBS never waits for the reader, and connects only to a socket of the user it runs as.

## Levels

`levels_open` gives the sound levels of inputs, as OBS's own mixer shows them, in memory opened by `name` as a
view's is:

| Offset | What |
| --- | --- |
| 0 | `uint32` magic `0x4C565A53`, `count` |
| 16 | `uint64` `want`, written by the reader |
| 24 | `uint64` `beat`, up by one each second while the meters are there |
| 64 | `count` meters of 32 bytes, in the order asked: `uint32` `seq`, then four `float`, in decibels: the magnitude of the left and the right side, then their peaks |

OBS writes a meter each time its input sends sound, and `seq` goes up: one that stands still is an input that sends
none. An input that isn't there stays at minus infinity, as does a muted one. The reader adds one to `want` each
time it reads. Three seconds without that and the meters are gone, so there is nothing to close. Four readers at
most: a fifth takes the oldest one's place. A reader whose `beat` stands still for three seconds opens them again.

## Transitions

- `transitions` lists them: `name`, `uuid`, `kind`, `configurable` and `settings`.
- `transition_set` changes the settings of one, keeping those not sent, or adds it when `kind` is given and the name
  is free. A stinger is `obs_stinger_transition`, with OBS's own settings: `path`, `transition_point`, `tp_type`
  (0: milliseconds, 1: frames), `preload`, `hw_decode`, `enable_monitoring`, `audio_fade_style`.
- The picked transition stays the streamer's. Picking one, its duration and a scene's own transition are
  obs-websocket's: `SetCurrentSceneTransition`, `SetCurrentSceneTransitionDuration`,
  `SetSceneSceneTransitionOverride`.
- OBS has no function for adding or removing one, so its window's own steps are run, without the dialogs. An OBS
  without them answers `unsupported`.

## Transitions of the vertical canvas

Aitum Vertical keeps a list of transitions of its own, which its canvas uses for every change of scene.

- `vertical_transitions` lists them by `name`, which one is picked (`current`), and the scenes that have one of their
  own (`scenes`: `sceneUuid`, `transition`, `ms`).
- `vertical_transition_set` adds one, or changes the settings of the one of that name. Without `kind` a new one is the
  same as OBS's own of that name, and starts with its settings: a stinger can then get a film as tall as the
  canvas (`path`). With `use` it is the one picked from then on, else the pick stays.
- `vertical_transition_scene` gives a scene of that canvas its own (`ms` for those that have a time), or takes it away
  when `name` is empty.
- `vertical_transition_remove` removes one. `busy` while live or recording.

## Aitum Vertical's lists

Aitum hears of a scene only when it makes, loads or loses it. After making or renaming one on its canvas,
`aitum_refresh` brings its lists up to date: `changed` is how many rows did.

## Films

The source `streamerz_film` (setting `file`) plays a film that goes round, with no sound. Its pictures are kept the
way graphics cards read them, so nothing is decoded: a full HD one takes about 3% of a processor core, where the same
as an H.264 video takes 15%. It may be see-through. While hidden it stands still and reads nothing. A file that is
missing or broken leaves the last picture, and is tried again after 2 seconds, then 4, up to a minute.

All numbers are `uint32`, little-endian. The file starts with 32 bytes:

| Offset | What |
| --- | --- |
| 0 | `SZFILM1` and a zero byte |
| 8 | `width` and `height`, 1 to 8192 |
| 16 | `rate`, pictures a second, 1 to 240 |
| 20 | `frames`, 1 to 36000 |
| 24 | `planes`: 1, or 2 when it is see-through |
| 28 | zero |

Then comes what changes in each picture, the first one from nothing, and at the end what turns the last one into the
first. That is, for each plane, the number of runs, and for each run how many blocks stay as they are, how many change,
and those blocks. A block is 4 by 4 pixels, from left to right and top to bottom, the last ones reaching past the edge.

- The first plane has 16 bytes for a block, as DXT5 does. Alpha is the brightness `(R + 2G + B) / 4`. Red and green are
  `(R - B) / 2` and `(2G - R - B) / 4`, times 1 to 32, around 16/31 and 32/63. Blue is that number less one, of 31.
  The colours are sRGB, already multiplied by how much the pixel covers.
- The second plane has 8 bytes for a block, as the alpha of DXT5: how much the pixel covers.

## Face filters (separate module, development)

Vendor `streamerz-face`, request `filter`. The ordinary `streamerz` module has no dependency
on this one. This protocol starts at 1. Without the tracker a request answers `no_runner`
before attaching a filter. No module opens a camera. Use an existing DirectShow, V4L2 or
PipeWire camera input on this computer.

| op | fields | effect |
| --- | --- | --- |
| status | source | Read selected preset, last workerUs and requested tracking rate, zero until measured |
| set | source, preset | Apply to this camera in every scene, replacing its previous session choice |
| off | source | Remove the module's filter. Repeating off succeeds |

A successful answer has `state: ready`. `invalid`, `no_input`, `no_runner`, `conflict`, `busy`
and `failed` mean the request could not run. Another filter with the same name stays untouched.
`retrying` means the graphics or worker path failed and is restarting with a growing delay.
A timed choice ends in OBS even when Streamerz has closed. Choices are in memory only.

For `set`, combine IDs from [the gallery](../face/gallery.txt) with commas, up to 64 drawing
layers. Or use `picture` with `picture` set to an existing OBS image source name and `point`
set to a landmark index from 0 to 477 (default 1). No file path is accepted. Optional integers:

| field | range | default |
| --- | --- | --- |
| size, percent | 10 to 300 | 100 |
| x, y, percent of eye span | -200 to 200 | 0 |
| angle, degrees clockwise | -180 to 180 | 0 |
| opacity, percent | 0 to 100 | 100 |
| tint, RGB | 0 to 16777215 | 16777215 |
| faces | 1 to 3 | 1 |
| seconds | 0 to 3600 | 0, until changed |
| events | 0 to 63 | 0, none |

The bits 1, 2, 4, 8, 16 and 32 request the vendor events `mouth`, `brows`, `smile`, `blink`,
`found` and `lost`. Only an edge across all faces fires. One face entering starts presence,
the last leaving ends it. Expressions switch on at 0.65 and reset below 0.38. The only event
field is `source`. No frame, landmark, score or person identifier is in a reply or event.

### Drawing a preset

Edit `face/gallery.txt` and rebuild. One row makes one layer. Lines starting with # are comments.
The fields are the preset ID, shape, landmark, eight hexadecimal digits RRGGBBAA, x and y offsets,
horizontal and vertical radii, clockwise degrees, depth and expression (or a hyphen). Distances
are in spans between the outer eye corners. Depth towards the viewer is positive. Negative
tips are clipped against the forehead. Shapes are `disk`, `ring`, `fade`, `star`, `heart`,
`tip`, `lips` (two loops of mouth points) and `warp`. For a warp the depth is the signed
strength. The outer texture coordinates stay fixed. Warps draw before the other layers.
