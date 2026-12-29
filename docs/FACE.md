# Face filters

`streamerz-face` is a module of its own. The ordinary Streamerz module knows nothing about it, and without it nothing
of what follows is on the computer. How Streamerz talks to it is in [PROTOCOL.md](PROTOCOL.md), and how to draw a look
of your own in [LOOKS.md](LOOKS.md).

## Use it in OBS

Open **Streamerz gallery** from the Docks menu and click a look. A camera without the filters gets them
with its first look. For another kind of source, add **Streamerz face filters** to it as an effect
filter. **Open gallery** in the filter's properties opens the same dock. Pick the source at the top.
Neither Streamerz nor a WebSocket connection is needed.

- Under **Looks**, click a picture to wear it. Click again to take it off. The highlighted pictures and
  **Layers** menu show what is on. Use the menu to remove a layer even when a search hides its picture.
- Under **Effects**, click to play once. **Stop** ends the animation. **Clear** takes
  the looks off without interrupting the effect.
- **Import** accepts a JSON look, a JSON effect or a GLB model. [Make your own](LOOKS.md#import-in-obs)
  explains the files. **Folder** shows the local copies.
- In OBS Settings, Hotkeys, search for Streamerz. Each effect has a shortcut of its own, the imported
  ones too: it comes with the import, goes when the effect is removed, and keeps its keys when the effect
  is imported again or OBS restarts. Next and previous include imported looks. The custom
  effect shortcut plays the last imported effect you played from the dock on that filter. A shortcut
  set up with a file in an earlier version still uses that file until you pick a new effect.

The closed dock keeps no pictures, source list or timer. An open dock listens for changes and wakes
once when a timed layer expires. Imports and reading the gallery run on the OBS work queue. OBS saves
only lasting layers. A damaged import is named with what is wrong, can be removed from the same menu,
and leaves the others alone. What a crash left of an import, an update or a removal is put right when
OBS starts again.

## How it works

1. OBS draws the camera. While a look is on and the camera is on screen, the graphics card cuts a square of 256 points
   out of it for each face that is followed, turned so that the eyes are level. Until there is a face it makes a small
   copy of the picture instead, 128 points wide, in turns of the whole and of a part.
2. The models run there too, as compute shaders of OBS's own OpenGL 4.3 or Direct3D 11: one to find a face, only when
   one is looked for, one for its 478 points, and one for its expressions, only when something waits for one. The
   pictures never leave the card. What comes back is the numbers of the places that were looked at, and nothing else
   (`face/compute.h`). OBS waits for them only within the limit below.
3. One thread of low priority turns those numbers into a head. A card that can't (older than OpenGL 4.3, or a renderer
   that is no card at all) sends the cut-outs back instead, and the same thread runs the models with ncnn on the
   processor.

   Automatic looks 30 times a second on the card, and 15 while the head is still. On the processor it goes up to 60
   when they fit, or 30 on four threads or less. Lightest caps this at 10. Fastest and Glued take each available
   picture up to 60. There is never more than one look under way.
4. A head belongs to the picture it was found in, never to the clock: OBS shows a picture of a webcam several times,
   unevenly, and when it is already old. Usually the answer comes while OBS still draws that same picture, and nothing
   is delayed. When it keeps coming too late, the camera is shown one picture later ([below](#on-the-face-and-in-time)).
5. The card draws the looks: paint on the skin, bent places, solid shapes with depth of their own, then effects.

What is behind a person (`face/behind.h`) takes another way. A copy of the picture, 256 by 144 points, goes through a
model that says how much of each point is a person. It runs as compute shaders too, and its answer stays on the card as
a picture that is used at once, on the same picture of the camera: the outline is never late, no number comes back and
no thread waits for one. Along the outline each point goes with those near it that have its colour, which makes the
small mask fit the large picture. The model looks 30 times a second, 15 in Lightest and 60 in Fastest and Glued.

Nothing about a face is saved, logged or sent. Pictures, points and scores stay in memory and are written over by the
next look. What leaves the module is the name of the camera and one word, as `smile`, and only when asked for. No one
is recognised, and no age or gender is guessed. `tests/test_face.py` reads the source for all of this.

With nothing on, or with the camera hidden, there is no thread, model or texture. The drawing code stays with the
graphics card from the first look until OBS closes (about 0.6 MB): OBS leaks memory each time it is made again.

## What it costs

Measured in an isolated libobs with a drawn head that moves as a person who talks does, on a laptop's Core i7-1355U and
its Iris Xe, while other builds ran. Each number is on top of the same camera without the filter.

| | 1280x720 at 30 | 1920x1080 at 60 |
| --- | --- | --- |
| Processor, of all 12 threads, models on the card | 0.13 to 0.35% | 0.6% |
| the same, models on the processor | 1.2 to 1.8% | 1.2 to 3.5% |
| Graphics time in each picture for the models | 5 ms with the card at its slowest clock, 2 ms at full clock, and 1.5 ms more for expressions | 3.3 ms |
| the same, only the drawing: makeup | 0.24 ms | 0.56 ms |
| the same, sunglasses | 0.48 ms | 0.72 ms |
| the same, crown, makeup and hearts together | 0.76 ms | 1.04 ms |
| Processor, only the room behind blurred or taken away | 0.08% | 0.1% |
| Graphics time in each picture for that | 3.5 ms at a slow clock | 1.5 to 3.7 ms |
| Late pictures | 0 of 720 | 0 of 1440 |
| Memory, one look (with the card's) | 40 MiB | 46 to 66 MiB |
| Memory, those three together | 64 MiB | 88 MiB |
| Drawn behind the head | about 10 ms | about 6 ms |

And on Windows 11 with Direct3D 11, on a Ryzen 5 5500U laptop and the graphics inside it:

| | 1280x720 at 30 | 1920x1080 at 60 |
| --- | --- | --- |
| Processor, of all 12 threads, models on the card | 0.1% | 0.3 to 0.6% |
| the same with expressions | 0.14% | |
| the same, models on the processor | 1.1 to 1.5% | 1.4 to 2.1% |
| Graphics time in each picture for the models | 3 ms, and 0.5 ms more for expressions | 0.6 to 3 ms, by the card's clock |
| the same, only the drawing: makeup | 0.47 ms | 0.57 ms |
| the same, sunglasses | 0.60 ms | 0.61 ms |
| the same, crown, makeup and hearts together | 0.91 ms | 0.96 ms |
| Late pictures | 0 of 960 | 0 of 1919 |
| Memory, one look, and those three together | 16 to 21 and 31 MiB (29 and 44 on the processor) | 15 and 31 MiB |

With the models on the processor, held to four of the small cores of the same computer, as a laptop with 4 threads:
about 2.1 to 2.5% of 12 threads, which is 6 to 8% of four, 15 looks a second and no late picture. When a look costs
too much or other programs need the time, it looks 15, 10 or 5 times a second, and more again when it can.

The points are 2 to 3 of a 720p picture off the drawn head's (0.12 to 0.15 cm). Most of that is the model: exact points
given to our part come out 0.3 off when still and 2 when moving fast. Turned by 60 degrees they are 9 off, and with a
hand over the mouth 12.

### Models on the card

`face/plan.h` reads the same ncnn files as the processor's version and makes a list of jobs of them: a convolution, the
sum after it and its activation are one. Weights are 16 bit numbers, and places in the card's memory are used again
once nothing needs what is there. The model of expressions is only matrices, turned between them. `face/compute.glsl` is
one text for both OpenGL and Direct3D. All cameras share the programs and weights, which are made on the tracker's thread
the first time, and go with the last look.

The model of people is Google's selfie segmenter, landscape. `scripts/people_model.py` makes the same kind of jobs of
its file while building.

When Windows loses the card (a driver update, a crash of it), all of it is made again on the new one.

## Building it

Python 3.10, CMake and the three files named in [face-dependencies.cmake](../scripts/face-dependencies.cmake), which
checks what they contain. Archives that are already in the folder, as `model.zip` and `ncnn.zip`, are not fetched again.

`python3 -P scripts/build-face.py` does all of it. A development build of Streamerz runs it when its Install button is
pressed and there is no add-on yet. By hand, with the tests:

```sh
mkdir -p build/face && cd build/face
cmake -P ../../scripts/face-dependencies.cmake
python3 ../../scripts/build-face-runtime.py ncnn runtime
cd ../..
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_FACE=ON -DSTREAMERZ_OBS_TEST=ON \
  -DSTREAMERZ_FACE_MODELS="$PWD/build/face/model" -Dncnn_DIR="$PWD/build/face/runtime/dist/lib/cmake/ncnn"
cmake --build build --parallel 4
```

On Windows, in a developer PowerShell, add `-A x64 -DSTREAMERZ_OBS_SDK=ON` instead of using an installed OBS SDK, and
build with `--config Release`.

## Testing it

There is no camera, no window and no picture of a person in any test. `tests/head.h` draws a head whose points are
known exactly, for any turn, size, expression, skin and light.

```sh
xvfb-run -a ctest --test-dir build -j 4 --output-on-failure
```

| test | what it proves |
| --- | --- |
| `tracking-test` | pose, tremble, delay, expressions that don't flicker, slowing down |
| `inference-test still` | 19 kinds of picture (turned, dark, glasses, a hand, far) and 160 without a face |
| `inference-test moving` | a moving head, two faces, leaving and coming back |
| `inference-test cost` | what a look costs |
| `face-test card` | the models on the card say what ncnn says on the processor: points to 0.02 px, expressions to 0.01 |
| `face-test people` | the person and nothing else, and that the room never shows: without a model, a lost card, hidden and back |
| `face-test looks 1/3` | each look against `tests/looks.png`, and that bends leave the background alone |
| `face-test library` | import, preview, wear, play, remove and recover from an incomplete folder |
| `face-test life` | off, hidden, bad requests, failures, events, sizes, closing in the middle of a look |
| `face-test long` | memory after thousands of pictures |
| `face-test latency 30 automatic 24` | how far a look is from the face, on a camera of 24 pictures a second and an OBS of 30 |
| `face-test clip drawn '{"op":"set","layers":[{"look":"cat"}]}'` | a moving head fed in as a webcam: every picture has its own tracking. With `try_on`, what the window's preview shows |
| `face-test sync` | the sound against the picture while the camera is held back, that nothing clicks, and that taking a look off never meets a picture being drawn |
| `face-test cameras` | ten minutes of a camera with hiccups, buffered or not, with and without the filter |
| `face-test cameras hiccup` | staying behind, seeing it, and catching up by hand and by itself |

`scripts/on-card.sh CMD` runs a test on the real graphics card, under a compositor without a screen (it needs sway).

### In a whole OBS

The same build makes `drawn-camera`, a plugin that adds a camera with the drawn head to OBS (**Drawn head** in the list of
sources). It sways, smiles, goes away and comes back, and no device is opened. Streamerz's `dev/test-face-module.py BUILD`
starts a private OBS with it and this module, and checks looks, words, a crash of OBS and what is left behind.

### Tracking delay

Use `scripts/on-card.sh build/face-test latency 60 glued` or replace 60 with 30 and glued with automatic, fastest
or lightest. The drawn head holds still with grain and then turns 37 degrees each way in a 960 by 540 picture.
The test compares the nose used by the filter with the known nose in the displayed picture. It reports the
component of error along its velocity as delay, mean and peak distance on turns, and movement per still frame.
Camera delay in Glued is separate.

### A film of your own as the webcam

```sh
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH                       # finds the face in each picture, once
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH '{"op":"set","quality":"glued","layers":[{"look":"cat"}]}'
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH '{"op":"try_on","layers":[{"look":"cat"}]}' OUT.mp4
```

The film is played at its own pace through a camera source of OBS, with the unevenness of a webcam. Each picture that
comes out is compared with where the face is in that very picture. It says how many had tracking of their own, how far
behind a look is in ms and points, and with OUT it writes what came out. It needs ffmpeg. Nothing else of the film is kept,
and a film of a person belongs in no repository: the tests use a drawn head.

### One minute benchmark

```sh
scripts/on-card.sh build/face-test bench                              # Linux
```
```powershell
cd "C:\Program Files\obs-studio\bin\64bit"                            # Windows: OBS's own files are used
& "C:\path\to\face-test.exe" bench
```

It measures the camera alone, then four sets of looks. `bench 1920 1080 60 8 crown,natural` picks the size, the rate, the
seconds for each and the looks. *graphics* is the card's time for the camera and its filter in one picture, *late* what
OBS could not draw in time, *behind* how long after the head the drawing arrives.

With `STREAMERZ_FACE_NO_CARD=1` the models run on the processor, to compare both.

### Pictures and a film

```sh
scripts/on-card.sh scripts/face-gallery.sh OUT build/face-test
```

After a change to the art that is meant, copy `OUT/looks.png` to `tests/looks.png`.

Streamerz's gallery and editor show looks on a mannequin with no face of its own (`face/dummy.h`), from Quaternius'
[Universal Animation Library](https://quaternius.com/packs/universalanimationlibrary.html), which is CC0. Where the points
of a face are on it is known, so nothing is tracked and no person is looked for. It gets two eyes and a mouth only for a
look that changes them or waits for an expression. `python3 scripts/dummy_model.py UAL1_Standard.glb` makes
`face/dummy.bin` from the free download.

The gallery has a small picture of each look. After such a change, or with a new look, make them again:

```sh
scripts/on-card.sh scripts/face-previews.sh ../streamerz/assets/faces build/face-test
scripts/on-card.sh build/face-test thumbnails face/thumbnails.png
```

The second command renders the OBS sheet in gallery order, including each effect at impact. Commit
the sheet with the designs. Both SDK builds embed it and the OBS translations from `face/locale`
into the module. The release SDK itself has no renderer.

## Licenses

The module is GPL-3.0-or-later, as this project's GPL-2.0-or-later allows, because the models are Apache-2.0. ncnn is
BSD-3-Clause. The models are Google's MediaPipe Face Landmarker (the detector, the landmarks, the expressions and the
face mesh) and Selfie Segmenter. They are converted at build time by `scripts/face_model.py` and
`scripts/people_model.py`, which use only Python itself. No model is in this repository. The looks are drawn here.

### Earlier local tracking comparison (synchronous input)

With one drawn head on Intel Iris Xe, each 8.5 second run measured the nose relative to the displayed camera
picture. Glued added two frames of video delay then (67 ms at 30 fps and 33 ms at 60 fps). The other modes added none.
The initial ramp and periods of holding still affect the observed rate. Peak error includes sudden starts.

| fps | Mode | Updates/s | Behind (ms) | Mean turn (px) | Peak (px) | Still (px) | Missed |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 30 | automatic, on the processor | 17.9 | 20.6 | 7.25 | 35.46 | 0.49 | 0 |
| 30 | automatic | 30.0 | 14.9 | 5.61 | 24.13 | 0.42 | 0 |
| 30 | fastest | 30.0 | 14.9 | 5.63 | 24.12 | 0.42 | 0 |
| 30 | glued | 30.0 | 2.5 | 1.49 | 3.25 | 0.16 | 0 |
| 60 | automatic, on the processor | 21.9 | 10.7 | 4.06 | 29.78 | 0.17 | 0 |
| 60 | automatic | 30.0 | 8.9 | 3.60 | 18.42 | 0.13 | 0 |
| 60 | fastest | 60.0 | 8.8 | 3.70 | 12.35 | 0.12 | 0 |
| 60 | glued | 60.0 | 3.3 | 1.88 | 3.77 | 0.07 | 0 |

### Editable looks

On the same Iris Xe with the models on the card, `face-test bench 1920 1080 60 5 shades noir` measured
the camera alone at 0.245 ms before and 0.258 ms after. With sunglasses it took 5.632 and 5.881 ms,
and with noir 0.849 and 0.881 ms. Processor use including the camera was 0.89% and 0.76% for sunglasses,
0.32% and 0.33% for noir. No late frames in either run. These short samples do not establish a speedup.
An unused sheet has no texture. The custom colour pass uses a separate technique only while selected.

### Six editable examples

The studio portrait is for previews and author renders only. The tracking tests still use their original head.
On the Iris Xe at 1080p60, four seconds of sunglasses before and after the portrait change took 5.704 and
5.847 ms on the card, including the camera. Processor use varied from 0.30% to 0.81% of 12 threads.
The portrait renderer does not run in a live filter.

The same benchmark with three seconds per example and the camera alone subtracted gave these results.
Use `scripts/on-card.sh build/face-test bench 1920 1080 60 3 @face/looks/lynx.json` and add more folder
paths with the same prefix. Each sample had 0 late frames out of 180. These are short local measurements.

| Design | CPU, all threads | Graphics per frame |
| --- | --- | --- |
| Lynx | 0.51% | 5.619 ms |
| Brass | 0.56% | 5.546 ms |
| Veil | 0.39% | 5.291 ms |
| Petal | 0.41% | 5.142 ms |
| Corona | 0.49% | 5.630 ms |
| Ember | 0.09% | 0.724 ms |

## On the face, and in time

A webcam gives its pictures when it likes, and OBS shows the one it picked, often twice. `filter_video` is where OBS
says which one that is. It is only read there: `obs_source_get_frame` would take the picture away from the camera.

`face/pace.h` decides how a head and its picture come together:

- A picture is only shown with the face found in it. In all modes but Lightest every picture is looked at when the models
  are on the card. On the processor every one is in Always exact and Never delay, and in Automatic when it keeps up.
- The answer about a new picture is waited for, and the look drawn on that very picture. The wait for the card and the
  worker has one limit together: half a picture, or 60% of OBS's time for it, whichever ends first. The graphics thread
  sleeps meanwhile.
- When an answer is late anyway, the last picture that has one stays on: up to 3 pictures, 1 in Never delay and 8 in
  Always exact. A camera that repeats one picture is hard to see. A look that leaves the face isn't.
- When six answers in a row are too late, or more than a third of them for longer, the camera is shown one picture
  later, and its head is there by then. One more when about one in ten is still late: the sound waits as long, so it
  costs nothing but a stutter less. The longest delay is the limit, and three pictures in Always exact. One picture in 6 still finds out whether the wait would do again. After 10 good ones the
  delay ends, and each time it had to come back it stays twice as long.
- Only when all of that isn't enough, or Lightest is chosen, is the head moved on from the last answer.
- What hangs on a look moves with the head too, unless `sway` is on.
- After the last look the delay stays for a minute, so looks that come and go don't move the camera each time.

The preview in Streamerz's window goes the same way (`face/try_on.h`). It takes OBS's picture, waits for its answer, and
copies it out in the same tick.

A film of a person who moves the head as fast as they can (30 pictures a second at 720p, up to 32 points from one to the
next), played as a webcam on the Iris Xe. The look against the face in the same picture:

| | before | now |
| --- | --- | --- |
| The preview in the window | 19 to 40 ms behind, 74 to 125 px at worst, 22 to 25 pictures/s | 0.4 to 0.5 ms, 6 px, 30 pictures/s |
| On stream | 0.7 ms, 7.3 px at worst | 0.4 ms, 5.4 px |
| On stream, `fastest` with the card busy | 302 of 317 pictures without their own tracking, 24 px | none |
| On stream, `automatic` on the processor only | 305 of 316, 20 px | 5 of 317, at the start |

The processor's work is the same as before: 2.2 seconds for a test of 9.3, and 2.3 now.

The delay is always whole pictures of OBS, so it is the same however unevenly the camera's come. The microphone waits
exactly as long (`face/microphone.h`): a small filter keeps its last samples and gives them later. Changing the times
of the sound instead does nothing: libobs smooths away what is under 70 ms. The microphone's own sync offset is never
touched, since OBS saves it and a crash would leave it wrong. A new delay is faded to in 20 ms. The filter takes itself
off when the camera lets go of it, and also when a crash left it in a scene collection.

A drawn head turns 37 degrees each way at 640 by 480, with grain, blur, jitter and pictures that come in bursts, on an
OBS of 30 pictures a second. The nose against the head in the picture that is shown, on the Iris Xe:

| The camera gives | before | `automatic` now | `glued` now |
| --- | --- | --- | --- |
| 30 a second | 10.8 px | 1.4 px | 1.4 px |
| 24 a second | 8.9 px | 1.3 px | 1.3 px |
| 20 a second | 10.6 px | 1.4 px | 1.4 px |
| 15 a second | 15.2 px | 1.3 to 1.8 px | 1.3 px |

That is the middle of a fast turn. No picture was late in any of them. Most runs held nothing back. Beside a build that
took the whole processor some held the camera back for one picture, and one for two. `fastest`, which
never delays: 1.3 px at 30 a second. `lightest` looks ten times a second and slips as before: 10.8 px. In Streamerz these
modes read Automatic, Always exact, Never delay and Lightest.

The sound against the picture (`face-test sync`, a camera that flashes when the microphone beeps, both measured where
OBS hands them to an encoder):

| The camera is held back | the sound moved, with changed times | the sound moved, with this filter |
| --- | --- | --- |
| 0 ms | 0.0 ms | 0.0 ms |
| 33 ms | 33.3 ms too early | 0.0 ms |
| 67 ms | | 0.0 ms |

The test also sends a pulse through both channels across 1024-sample blocks. At 48 kHz and 30 pictures a second,
it must come out exactly 1600 samples later for one picture, 3200 for two and at once when the delay ends.
The mixer buffer is fixed for this comparison. Run `face-test sync dynamic` to include OBS growing its own buffer.
One extra block there shifts the output by 21.3 ms. Streamerz leaves the mixer settings alone.

### In a recording of a whole OBS

Streamerz's `dev/face-sync.py FOLDER` answers it as a viewer would see it. A real OBS, with its own webcam and microphone
sources on Linux, records a drawn head whose mouth opens and whose corner flashes at each whole second, while the
microphone beeps. Streamerz puts the look on and off meanwhile. The recording is then taken apart: when each flash is
seen and each beep heard, on the microphone's track and on the game's. The pretend webcam stands in for libv4l2
(`tests/webcam.cpp`), and the sound server, the display and the profile are the test's own. On Windows a plugin gives
both (`tests/drawn-camera.cpp`).

On Linux with an i7-1355U and Iris Xe, about 50 beeps in each recording:

| Tracking on | OBS | Camera | Camera held back | The voice waited | The voice from the lips |
| --- | --- | --- | --- | --- | --- |
| the card | 30 a second | 30 and 24 | 0 | 0.00 ms | 0.00 ms |
| the card | 60 | 30 | 0 | 0.00 ms | 0.00 ms |
| the processor | 30 | 30 | 0 | 0.00 ms | 0.00 ms |
| the processor, OBS drawn by it too | 60 | 30 | 50 ms | 50.00 ms | 0.00 ms |

And on Windows 11 with a Ryzen 5 5500U, Radeon graphics and OBS 32.1.2, tracking on the card and on the processor, OBS at
30 and at 60: nothing held back, 0.00 ms in every part of all four recordings. With six processes burning the processor
beside it, single pictures came one step (17 ms) late and the voice still didn't leave the lips.

That is with no look, in Automatic, in Always exact, and after taking it off; nothing clicked. While a delay begins or
ends, for one or two seconds, a single picture may be one step (17 or 33 ms) late. When a computer has nothing left at all
OBS drops pictures by itself, and then its own sound leaves the picture for good, with no filter on: 116 ms in one run.

With `--shake` it changes the filter hundreds of times in 50 seconds, at any moment. That found a crash of OBS: libobs
forgets a filter's camera the moment it is taken off, also while the filter draws. A request now takes it off between two
pictures, and `face-test sync` does it a hundred times.

A webcam's own delay (many are 30 to 100 ms late) can't be seen from here. OBS's **Sync Offset** of the microphone is
the setting for that, and the filter adds to it.

## A camera that gets slow

Two causes were found, and neither is the filter:

- In a dark room a webcam may take fewer pictures, to have more light in each. The Linux driver turns that on by itself
  (`exposure_dynamic_framerate`). Only the driver can turn it off: that is in Streamerz, not here.
- OBS plays the pictures of a camera that is buffered, as they are by default, by their own times. After a hiccup of
  0.4 seconds it shows the camera 0.47 seconds late, for as long as the camera is open, with and without this filter.
  Hiding the camera or turning it off and on changes nothing. Ten minutes with a hiccup every 30 seconds:

| Camera | behind at first | behind after ten minutes |
| --- | --- | --- |
| buffered, no filter | under 70 ms | 466 ms |
| buffered, with a look | under 70 ms | 466 ms |
| not buffered, no filter | under 70 ms | 33 ms |
| not buffered, with a look | under 70 ms | 33 ms |

`face/watch.h` counts the pictures and sees how far behind they get, in OBS's own tick. Catching up makes the camera
unbuffered for one picture, which drops all that waits, and then buffered as before: its pictures stay even, and nothing
is saved. Many cameras count from when they were opened, so what they were behind before anyone looked can't be known:
the answer says so (`ageKnown`), and catching up tells how much it dropped.

### On Windows, without a camera

Build with `-DSTREAMERZ_OBS_TEST=ON` as above, then put `face-test.exe` in a folder of its own beside the `bin` and
`data` folders of an unpacked OBS. It uses libobs and Direct3D 11 only: the OBS program never starts, and no camera,
profile or microphone is opened.

```powershell
$kit = "C:\Tests\StreamerzTiming"
$env:APPDATA = "$kit\profile"
$env:LOCALAPPDATA = "$kit\local"
$env:USERPROFILE = "$kit\home"
New-Item -ItemType Directory -Force $env:APPDATA,$env:LOCALAPPDATA,$env:USERPROFILE | Out-Null
Set-Location "$kit\bin\64bit"
$env:PATH = "$PWD;$env:PATH"
foreach ($mode in "automatic","fastest","glued") {
  foreach ($rate in 30,24,20,15) {
    & "$kit\face-test.exe" latency 30 $mode $rate
    if ($LASTEXITCODE) { throw "Latency test failed" }
  }
}
foreach ($part in "sync","cameras","life") {
  & "$kit\face-test.exe" $part
  if ($LASTEXITCODE) { throw "$part failed" }
}
& "$kit\face-test.exe" cameras hiccup
if ($LASTEXITCODE) { throw "Hiccup test failed" }
& "$kit\face-test.exe" bench 640 480 30 5 cat
if ($LASTEXITCODE) { throw "Benchmark failed" }
```
