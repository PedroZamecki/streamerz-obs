# Requests

Vendor `streamerz` of obs-websocket 5, sent with `CallVendorRequest`. Every answer to a request other than
`version` has a `state`. Anything but the state meant for success changed nothing. Unknown fields are ignored on
both sides.

| Request | Since | Fields | Answer |
| --- | --- | --- | --- |
| `version` | 1 | | `version` (the number in this column), `build` (names the exact build), `release` (1.0.0 on), `profiling`, `links`, `adopt`, `view`, `textures` and `transitions` (3 on), `levels`, `verticalTransitions` and `films` (4 on) |
| `outputs` | 5 | | `state`, `outputs` (service outputs only) |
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

## Face filters (separate module)

Vendor `streamerz-face`, request `filter`. How it works is in [FACE.md](FACE.md). It opens no camera itself: it works on
a DirectShow, V4L2 or PipeWire camera that is already in OBS. OBS saves lasting layers and tracking options in the scene collection, at once after each change. Timed layers and event subscriptions
are for this session only. The `looks` reply advertises `standalone: true` on modules that support this. `maxFaces`
in status is the chosen limit, while `faces` counts faces seen. A renamed filter works too.

| op | fields | does |
| --- | --- | --- |
| looks | | lists the gallery: `looks`, each with `id` and `group`. With `look`, only that one, and its `art` |
| save_design | name, design or art or model, on? | copy into the OBS gallery and return `id` and `kind` |
| status | source | what is on, and how the camera does |
| watch | source | counts the camera's pictures for 4 seconds, also with nothing on it. Ask `status` after 2 |
| catch_up | source | drops the pictures that wait in OBS, once. The camera stays buffered or not, as it was |
| set | source, layers, faces, events, quality | puts these on in place of all others |
| add | source, layers, quality | puts these on too. One with the same key takes its place |
| next | source, group? | step through the gallery, leaving timed layers alone |
| remove | source, key | takes one off |
| off | source | takes all off and the filter away |
| check | layers | validates layers without opening a camera or changing the filter |
| preview | layers, turn, tilt, doing | a picture of these on a mannequin, never of the camera |
| try_on | source, layers, faces, name?, smoothing?, sway? | open or update the local window's private camera view |

Both arrays in `looks` include imported designs. These entries also have a display `name`, an `id`
starting with `obs_`, and `preview`, the full path of a small PNG of the design on a mannequin, on the
computer OBS runs on. Use the id as `look` in a layer or `effect` in `play`. The optional `why` on a
ready list identifies a broken folder that was skipped.

The vendor event `gallery` says that a design came or went, with an empty `source`. Ask for `looks` again.

```json
{"op":"save_design","name":"Gold","model":"/home/me/Gold.glb","on":"eyes"}
```

This needs no source. Give one absolute local JSON path in `design`, a JSON string in `art`,
or an absolute GLB path in `model`. The default GLB anchor is `eyes`. Limits are 64 KiB of JSON
and 8 MiB per asset. Files referenced by a JSON design live beside it. Inline art can use
built-in assets. The reply for the example is `{"state":"ready","id":"obs_gold","kind":"look"}`.
A design with `effect.duration` returns `kind: "effect"`. A name whose id is already in the gallery
updates that design and its preview. An invalid design, or a look under the id of an effect or the
other way around, returns `invalid` and a reason, and the old design stays as it was. After a lost
reply the same request can be sent again. Remove imports in the OBS dock.

With `replaceGroup: true`, adding a lasting layer takes off lasting layers of the same group.
Without it the original key-based behaviour is unchanged.

Only the window uses `try_on`. With no name it opens a single view and returns its random shared memory
`name` and `revision`. With that name and the same camera it replaces the private looks. No picture is
returned. The window opens the memory and unlinks its name on Linux before asking for the first frame.
The header and two BGRA slots follow the scene view format, with a close flag at byte 32 and the two
slots' revisions at bytes 40 and 48 (aligned 64-bit words). Writing 1 at byte 32 closes the view.
After two seconds without a request OBS releases it even if the reader crashed. No filter is added to
the source and the copy emits no events. Each picture is OBS's own of that moment, with the face found in it, and is
put in the memory within the same tick of OBS.

`source` is the name of the camera in OBS. A layer:

| field | | without it |
| --- | --- | --- |
| look | an id of the gallery | one of look, art, model, design, file and picture is needed |
| art | a look as text ([LOOKS.md](LOOKS.md)) | |
| model | full local path to a binary glTF 2 model (see [LOOKS.md](LOOKS.md)) | anchored at eyes |
| design | absolute local path to a look JSON file, including its file name | key defaults to design |
| values | object of number or colour overrides for variables in design or art | defaults from the look |
| file | the full path of a picture on this computer, opened by OBS | |
| picture | the name of an image source in OBS | |
| on | for a model, file or picture, the place on the face | nose |
| key | to tell it from the others, up to 64 letters | the look's id |
| size | percent, 10 to 300 | 100 |
| x, y | to the right and up, in hundredths of the width between the eyes, -200 to 200 | 0 |
| angle | degrees clockwise, -180 to 180 | 0 |
| opacity | percent, 0 to 100 | 100 |
| color | 0xRRGGBB, for the parts that take one | as drawn |
| seconds | goes by itself, up to 3600, also with Streamerz closed | 0, stays |

`faces` is how many to follow, 1 to 3. `events` adds up what to tell: 1 `mouth`, 2 `brows`, 4 `smile`, 8 `blink`,
16 `wink_left`, 32 `wink_right`, 64 `kiss`, 128 `found`, 256 `lost`. `faces` and `events` stay as they are when left out.

`quality` stays as it is when left out: `automatic` (the default), `lightest` (at most 10 looks per second), `fastest`
(every picture, and the camera is never delayed) or `glued` (every picture, delayed by as much as it takes). In all but
`lightest` a look is drawn on the picture its head was found in ([FACE.md](FACE.md)). `automatic` and `fastest` can only
slip on a computer too slow for that. A source that draws its own pictures is shown two later in `glued`.

`set` and `add` also take these, which stay until they are changed or the filter goes:

- `maxDelayMs` (0 to 200, 70 at first): the longest the camera may be shown later. Whole pictures of OBS, three at most.
  `glued` may take three whatever this says.
- `smoothing` (0 to 100, 50 at first).
- `sway` (false at first): what hangs on a look, as ears and pompoms, swings a moment behind the head.
- `micUuid`: the id of the microphone that waits as long as the camera, or empty for none. Its settings are not changed.
- `catchUp`: true drops the waiting pictures by itself when the camera got 0.15 seconds behind.

The answer says `quality`, the `rate` it looks at, `delayMs` (how much later the camera is shown now) and `mic`: `on`,
`off`, or `missing` when there is no such microphone or another camera has it. A look goes on without it. `pictures` and `exact` count the last pictures shown with a face, and
how many of them had it found in that very picture. Once a second was counted there are
also `cameraFps` (different pictures shown in a second), `obsFps`, `ageMs` (how far behind they are), `ageKnown` (false when
the camera was open before anyone counted, and only what was added since is known), `late` (pictures OBS itself was too
late for in that second). `caughtMs` is what the last catching up dropped.

`preview` changes nothing and needs no camera. `turn` (-45 to 45) and `tilt` (-30 to 30) are degrees, `doing` names
expressions with commas between them (the names of the events). The answer has `size` and `rgb`: a square picture of that
many points a side, three bytes each, in Base64.

The answer has `state`:

| state | |
| --- | --- |
| ready | done |
| retrying | the graphics card or the tracker failed. It tries again by itself, after 1 second to 1 minute |
| invalid | nothing was changed. `why` says what is wrong |
| no_input | no camera has this name |
| conflict | the camera has a filter of someone else with our name |
| failed | OBS could not add the filter |

And, but for `looks` and `off`: `layers` (each as it was asked for, with its `key`, and `left` in seconds or 0), `faces` seen now, `rate` in looks a
second and `workerUs`, the processor time of one look.

An event is a vendor event with one field, `source`, sent when an expression starts, a first face is found or the last
one is lost. No picture, point or score is ever in an answer or an event.

### Editing a look

`{"op":"check","layers":[{"design":"/home/me/orbit/look.json","values":{"size":0.9,"ink":"#638aea"}}]}`
checks the same layers that `set`, `add`, `try_on` and `preview` use. It needs no camera name. It returns
`ready` or `invalid` with `why`. On save, resend `add` with the same key to reload a design and its files.
Use distinct keys for multiple designs. Files are local to the computer running OBS.

### Use without Streamerz

In OBS, open **Docks > Streamerz gallery**, pick a camera and click looks to wear or take off, or an effect
to play it. Bind toggle, next and previous in Settings,
Hotkeys. Filters belong to their camera. A change made through the connection also belongs to that scene collection.

Connect a client to OBS's authenticated WebSocket. In a Stream Deck action that sends OBS raw requests,
choose `CallVendorRequest` and use this request data. Replace Camera with the source's name.

```json
{"vendorName":"streamerz-face","requestType":"filter","requestData":{"op":"add","source":"Camera","layers":[{"look":"cat","seconds":10}]}}
```

In Streamer.bot, add an OBS Raw sub-action and send this request.

```json
{"requestType":"CallVendorRequest","requestData":{"vendorName":"streamerz-face","requestType":"filter","requestData":{"op":"next","source":"Camera","group":"hats"}}}
```

A Python script with obsws-python can use the same API. Read the password from your environment.

```python
import os, obsws_python as obs
client = obs.ReqClient(host="localhost", port=4455, password=os.environ["OBS_PASSWORD"], timeout=5)
print(client.send("CallVendorRequest", dict(vendorName="streamerz-face", requestType="filter",
    requestData=dict(op="status", source="Camera")), raw=True)["responseData"])
```

### Play once

The `looks` reply includes `effects`, each with an `id`. Ask for `{"op":"looks","effect":"bonk"}`
for its JSON in `art`. An older module without this list needs an update and an OBS restart.

```json
{"op":"play","source":"Camera","effect":"bonk","size":100,"speed":100}
```

Give a shipped or imported effect id, an absolute `design` file path or an inline JSON string in `art`.
Size is 10 to 300 percent and speed is 25 to 400 percent. A new play replaces the previous effect.
Send `{"op":"stop","source":"Camera"}` to end just the effect. One-shot keys never loop or
come back with the scene. Check status if a reply is lost. Sending play again starts a new effect.

Use `check` or `preview` with `requireEffect:true` and one layer such as `{"effect":"bonk"}`.
Set `frameMs` to sample the motion at a particular time. The default shows the impact.
See [One-shot effects](LOOKS.md#one-shot-effects) for files, models and keyframes.

## Service outputs

Each `outputs` row gives `outputName`, `outputActive` and `outputReconnecting` from libobs.
The request listens for changes to those instances before reading them. The vendor events
`output_started`, `output_stopped`, `output_reconnecting` and `output_reconnected` give the
runtime `name`. Read again on OBS and plugin events too. Libobs has no global creation
signal, so a new instance first appears on the next read. No settings or stream keys are read.
