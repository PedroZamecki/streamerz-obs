# Face filters

`streamerz-face` is a module of its own. The ordinary Streamerz module knows nothing about it, and without it nothing
of what follows is on the computer. How Streamerz talks to it is in [PROTOCOL.md](PROTOCOL.md), and how to draw a look
of your own in [LOOKS.md](LOOKS.md).

## How it works

1. OBS draws the camera. While a look is on and the camera is on screen, the graphics card cuts a square of 256 points
   out of it for each face that is followed, turned so that the eyes are level. Until there is a face it makes a small
   copy of the picture instead, 128 points wide, in turns of the whole and of a part.
2. The models run there too, as compute shaders of OBS's own OpenGL 4.3 or Direct3D 11: one to find a face, only when
   one is looked for, one for its 478 points, and one for its expressions, only when something waits for one. The
   pictures never leave the card. What comes back, some pictures later, is the numbers that were found
   (`face/compute.h`). OBS never waits for them.
3. One thread of low priority turns those numbers into a head. A card that can't (older than OpenGL 4.3, or a renderer
   that is no card at all) sends the cut-outs back instead, and the same thread runs the models with ncnn on the
   processor.

   Automatic looks 30 times a second on the card, and 15 while the head is still. On the processor it goes up to 60
   when they fit, or 20 on four threads or less. Lightest caps this at 10. Fastest and Glued take each available
   picture up to 60. There is never more than one look under way.
4. The head's place, turn and speed are kept apart from how the skin moves on it. At each picture of OBS the head is
   moved on to where it is by now. Glued instead keeps two extra camera textures and draws on the picture
   from two frames ago. The tracker never holds up OBS. If the result is late, the same prediction covers the gap.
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

There is no camera, no window and no picture of a person in any test. `face/head.h` draws a head whose points are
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
| `face-test life` | off, hidden, bad requests, failures, events, sizes, closing in the middle of a look |
| `face-test long` | memory after thousands of pictures |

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

### One minute benchmark

```sh
scripts/on-card.sh build/face-test bench                              # Linux
```
```powershell
cd "C:\Program Files\obs-studio\bin\64bit"                            # Windows: OBS's own files are used
& "C:\path\to\face-test.exe" bench
```

It measures the camera alone, then four sets of looks. `bench 1920 1080 60 8 crown,glam` picks the size, the rate, the
seconds for each and the looks. *graphics* is the card's time for the camera and its filter in one picture, *late* what
OBS could not draw in time, *behind* how long after the head the drawing arrives.

With `STREAMERZ_FACE_NO_CARD=1` the models run on the processor, to compare both.

### Pictures and a film

```sh
scripts/on-card.sh scripts/face-gallery.sh OUT build/face-test
```

After a change to the art that is meant, copy `OUT/looks.png` to `tests/looks.png`.

Streamerz's gallery has a small picture of each look. After such a change, or with a new look, make them again:

```sh
scripts/on-card.sh scripts/face-previews.sh ../streamerz/assets/faces build/face-test
```

## Licenses

The module is GPL-3.0-or-later, as this project's GPL-2.0-or-later allows, because the models are Apache-2.0. ncnn is
BSD-3-Clause. The models are Google's MediaPipe Face Landmarker (the detector, the landmarks, the expressions and the
face mesh) and Selfie Segmenter. They are converted at build time by `scripts/face_model.py` and
`scripts/people_model.py`, which use only Python itself. No model is in this repository. The looks are drawn here.

### Local tracking comparison

With one drawn head on Intel Iris Xe, each 8.5 second run measured the nose relative to the displayed camera
picture. Glued adds two frames of video delay (67 ms at 30 fps and 33 ms at 60 fps). The other modes add none.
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
Use `scripts/on-card.sh build/face-test bench 1920 1080 60 3 @examples/lynx/look.json` and add more folder
paths with the same prefix. Each sample had 0 late frames out of 180. These are short local measurements.

| Design | CPU, all threads | Graphics per frame |
| --- | --- | --- |
| Lynx | 0.51% | 5.619 ms |
| Brass | 0.56% | 5.546 ms |
| Veil | 0.39% | 5.291 ms |
| Petal | 0.41% | 5.142 ms |
| Corona | 0.49% | 5.630 ms |
| Ember | 0.09% | 0.724 ms |
