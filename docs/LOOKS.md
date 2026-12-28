# Looks

A look is a small JSON file: what a face wears. Those of the gallery are in [face/looks](../face/looks), one file each,
and a look of your own can be sent as text (`art`, see [PROTOCOL.md](PROTOCOL.md)). It is only numbers and names: it
can't open a file or run anything. One that isn't right is refused with the reason, and what was on stays on.

```json
{
  "id": "nose", "group": "animals", "on": "nose",
  "parts": [{"shape": "ball", "size": [1.2, 1.2, 1.2], "at": [0, -0.8, 7.6], "color": "#d8121f", "shine": 1}],
  "paint": [{"on": "lips", "color": "#c4203f", "strength": 0.8}],
  "magic": [{"what": "heart", "from": "cheek", "mirror": true, "when": "smile"}]
}
```

## Import in OBS

Choose **Import** in the Streamerz gallery. Pick a JSON file with any image or model next to it,
or pick a GLB and choose an anchor such as Eyes or Forehead. The name makes the design's id. A new
name adds a design; the name of one you imported before updates it, preview included, and keeps its
shortcut. If the new files are refused, the old design stays. A look and an effect can't take each
other's name. A design that is on keeps the old version until you take it off and put it on again.
The gallery
renders a preview on a mannequin before adding the design. JSON with `effect.duration` goes into
Effects. All other designs, including a GLB on its own, go into Looks.

OBS copies the design, the files it uses and a small preview into
`plugin_config/streamerz-face/gallery` under its settings folder. You can move the originals.
**Folder** shows the copies. Right-click an imported picture or use **Remove** to take it
out of the gallery. Take the look off every source first. This deletes the gallery's copy, so keep
your originals to import it again.

For a design saved in Streamerz, use `obs_face` with `op: save_design` and `look: own:NAME`.
Use the returned id with `add` for a look or `play` for an effect.

## Where things are

Everything is in centimetres on a head that looks at you: right, up, and towards you. Some places on it:

| | right | up | towards |
| --- | --- | --- | --- |
| middle of an eye | 3.2 | 2.6 | 4 |
| tip of the nose | 0 | -1.1 | 7.5 |
| mouth | 0 | -4.4 | 5.9 |
| chin | 0 | -9.4 | 4.3 |
| top of the forehead | 0 | 8.3 | 4.5 |
| ear | 7.7 | 1 | -2.4 |

The head on the screen is measured to match, so a look fits every face. `mirror` adds the same on the other side.

A place can also be named: `forehead`, `brows`, `brow`, `eyes` (between them), `eye`, `nose`, `lip` (over the mouth),
`mouth`, `corner`, `chin`, `jaw`, `cheek`, `temple`, `ear`, or a point of the MediaPipe face mesh, 0 to 467.

`when` waits for an expression: `mouth` (open), `brows` (up), `smile`, `blink`, `wink_left`, `wink_right` (of the
person), `kiss`. Colours are `#rrggbb`. `dye: true` marks what takes the colour a person picks.

## The whole look

| | |
| --- | --- |
| id, group | its name, and one of animals, glasses, hats, makeup, paint, shape, magic, season, colour, room |
| when | the whole look only during an expression |
| on | the place the parts hang on (`eyes`) |
| fit | true: grows with the width of the head |

## parts: solid shapes

The head hides what goes behind it, and light, shadow and reflections come by themselves.

| shape | from |
| --- | --- |
| ball | `size`: its radius each way |
| lathe | `line`: points (distance from the middle, height), turned around as on a potter's wheel |
| tube | `line` in space, `radius` (one, or some along the line), `closed`, `flat` (pressed in depth) |
| plate | `line`: an outline, `thick`, `puff` (swells in the middle), `centre` |

`round` is how soft the line is between its points (6; 1 keeps corners). `size`, `turn` (degrees around right, up and
towards) and `at` place it. `around` repeats it in a circle, `out` away from the middle. `curve` bends it back at the
sides and `lift` up, by a radius.

`color`, and `to` at its top. From 0 to 1: `shine`, `metal`, `glow`, `fuzz` (fur, felt), `clear` (1 is solid, less is
glass). `sway`: centimetres the top is left behind when the head moves; negative for what hangs down.

## paint: on the skin

`on` names a place (`lips`, `brow`, `eye`, `lid`, `upper lash`, `lower lash`, `face`), or `line` has points (right, up)
of an outline. `closed: false` with `width` makes a line, and `taper` thins its ends. `soft` is the width of its edge,
`strength` 0 to 1. Paint never covers the eyes themselves or the inside of the mouth.

`mode`: `tint` (as makeup, the skin shows through), `cover` (as face paint), `soften` (smooths the skin, no colour).

## bends: another shape

`at` a place, `reach` [right, up] in centimetres, `size` (0.45 to 3: 1.5 is half as large again), `move` [right, up],
`mirror`, `when`. Nothing outside the reach moves. A `move` of more than 0.6 of the reach would fold the picture and is refused.

## magic: effects

`what`: `heart`, `star`, `sparkle`, `bubble`, `snow`, `tear`, `confetti`, `note`, `flower`, `kiss`, and `rainbow` and
`fire`, which pour out of the mouth. `from` a place, `area` around it, `when`, `mirror`. `rate` in a second, `size`,
`speed`, `fall` (negative rises), `life` in seconds, `spread` and `angle` in degrees, `color` or `colors`.

## tone: the whole picture

`gray` and `edge` (darker corners) from 0 to 1. `warm`, `contrast` and `bright` from -1 to 1. A look with only a tone
doesn't look for a face at all.

## behind: the room

What happens to all that isn't a person, each from 0 to 1: `clear` (1 takes it away, and whatever is under the camera in
the scene shows), `blur`, `dim` and `gray`. A look with only this doesn't look for a face. Together with parts or paint
those are drawn over it, so a hat is never cut.

```json
{"id": "stage", "group": "room", "behind": {"dim": 0.8, "blur": 0.4}}
```

While the model isn't ready, or after the graphics card failed, everything counts as room: it never shows by accident.
It needs a card with OpenGL 4.3 or Direct3D 11. On another one it's refused with the reason.

## Limits

64 KiB of text, 96 pieces, 60,000 corners, 16 bends and 8 effects in a look, 12 looks at once.

After changing a look of the gallery, see it with `scripts/face-gallery.sh` ([FACE.md](FACE.md)).

## Bringing a model

For a first test, export a rigid object as a binary glTF 2 file. Put its origin where the bridge of the glasses
touches the nose. Positions are metres, so a pair of glasses is about 0.14 wide. In a filter request use
`{"model":"/home/me/shades.glb","on":"eyes","size":100}` as a layer. The normal position, angle, opacity and
size controls work on it. The camera never supplies a model or a file name.

Use one embedded buffer, triangle meshes, float positions and normals, unsigned indices, and the first UV set
(float pairs). Normals are calculated if absent. Material colour, metallic, roughness, occlusion, emission, alpha
and tangent space normal maps are sampled at **vertices** on load. This trades fine texture detail on sparse
surfaces for no extra texture reads while drawing. Export tangents for normal maps. The shader uses the light
level from the face, its room reflection and the depth of the head. A model that stays in one place, moved there
with `keys` or not, gets a soft contact shadow estimated from its vertices. It cannot see individual hairs.

The first animation loops. Animate translation, rotation or uniform positive scale of a single root with no
initial transform. Use STEP or LINEAR and up to 1024 keys per channel. Put static parts under that root.
Skins, morph targets, separate files, compression and required extensions are unsupported.

Keep the whole animation within 60 cm of its anchor, the GLB under 8 MiB, JSON under 512 KiB, 256 nodes,
24 levels, 60000 vertices and 100000 triangles. Embed at most eight PNG or JPEG images up to 2048 by 2048
and 32 MiB decoded in total. A refused model leaves the previous look on.

## Editable folders

Put a `look.json` file in a folder with the images and models it uses. Start with this file.

```json
{
  "id": "orbit", "group": "hats", "on": "forehead",
  "variables": {
    "size": {"min": 0.2, "max": 1.5, "default": 0.65},
    "ink": {"default": "#e9af51"}
  },
  "parts": [
    {"shape": "ball", "size": "$size", "at": [0, 11, 3], "metal": 0.8, "color": "$ink", "sway": 0.4}
  ],
  "keys": [
    {"seconds": 0, "move": [0, 0, 0], "scale": 1},
    {"seconds": 1, "move": [0, 0.5, 0], "scale": 1.1},
    {"seconds": 2, "move": [0, 0, 0], "scale": 1}
  ]
}
```

A reference replaces one value. Numbers have a minimum and maximum. Colours use six hex digits.
Send `values` with the layer to override defaults. A gift can change size by replacing a layer with the same key.
Keys loop, with linear interpolation in seconds. Move is in centimetres, scale is uniform and turn is in degrees
about the three axes. Use `when` for expression triggers and `sway` for springs on parts.

For a model use `"model":"shades.glb"`. For a picture use `"image":"ears.png"`. Put files beside the JSON,
with no path or URL. A sprite sheet lays its frames out in one horizontal row. Set `frames` and `fps`.

## Check and render

Build the tests in [FACE.md](FACE.md) once. These commands use isolated libobs and the mannequin. They never
start OBS Studio or open a camera. On Linux run the render command under a private display as shown.

```sh
build/face-test check examples/orbit/look.json
scripts/on-card.sh build/face-test render examples/orbit/look.json orbit.ppm
scripts/on-card.sh build/face-test render examples/orbit/look.json orbit.rgba 90
ffmpeg -f rawvideo -pixel_format rgba -video_size 800x800 -framerate 30 -i orbit.rgba -pix_fmt yuv420p orbit.mp4
```

The last number is the frame count, 2 to 300 for a film. A still is an 800 by 800 PPM. For the editable
fields see [look.schema.json](look.schema.json). Run `check` to validate the actual assets and geometry.
In OBS send a layer with `design` set to the absolute path of the JSON file. To apply an edit, send `add`
again with the same key. A failed edit leaves the last good version on. Inline `art` can use keys, variables
and shaders. Only a local design can name files of its own.

## A shader for the whole picture

The last active `shader` runs after tone. This example shifts the colour and sweeps a faint band across the picture.

```json
{"shader":{"red":[1.04,0,0,0.02],"blue":[0.05,0,0.95,0],"wave":[6,3,-2,0],"gain":[0.05,0.01,-0.02,-0.12]}}
```

Each of `red`, `green` and `blue` is a row multiplying [red, green, blue, 1]. Missing rows leave their channel alone.
The wave is the sine of the dot product of `wave` and [u, v, seconds, 1], with UVs from 0 to 1. Its amplitude is
the first three values of `gain`. The last adds a multiple of squared distance to the centre. Results stay between
0 and 1 and keep the original alpha. Each row has four numbers from -4 to 4, or -100 to 100 for wave.
The program has a fixed instruction budget. It cannot loop, open other textures or compile driver code.

## Designs to start from

Copy one with the files it names and change it. Lynx, Brass, Petal and Ember are in the gallery. Their pictures and
models are inside the module, so a copy that keeps the name `lynx.png` or `brass.glb` works without the file.
Orbit, Veil and Corona are only examples.

| Design | What to change first |
| --- | --- |
| [Lynx](../face/looks/lynx.json) | Edit the ear drawing in [lynx.svg](../face/looks/lynx.svg), export it as a PNG 900 wide and adjust its keys. |
| [Brass](../face/looks/brass.json) | Put another rigid model beside the look and change the file name. Keep the [model credit](../face/looks/brass.md) when sharing this one. |
| [Petal](../face/looks/petal.json) | Move individual freckles and petals on the skin. |
| [Ember](../face/looks/ember.json) | Edit the colour matrix or slow the wave. No tracking is needed. |
| [Veil](../examples/veil/look.json) | Pick another lip tint or shorten the outer edge of the eyeliner. |
| [Corona](../examples/corona/look.json) | Change the arc of the band or the spring on a star. |

To measure one, use `scripts/on-card.sh build/face-test bench 1920 1080 60 5 @face/looks/lynx.json`.

## One-shot effects

An effect is a look with an extra `effect` object. The same [schema](look.schema.json), local asset rules,
particle emitters, 3D parts, GLB loader and keyframes apply. Start with
[BONK](../face/effects/bonk.json), [Duck](../face/effects/duck.json), [Pie](../face/effects/pie.json),
[Abduct](../face/effects/abduct.json) or [Tomato](../face/effects/tomato.json).

```json
{
  "id": "pop",
  "effect": {"duration": 1.5, "impact": 0.4, "stars": true},
  "parts": [{"shape":"ball","at":[0,-1,8],"size":2,"color":"#ef235a","shine":1}],
  "keys": [
    {"seconds":0,"move":[-12,6,0],"scale":0.1},
    {"seconds":0.4,"scale":1.3},
    {"seconds":0.6,"scale":1},
    {"seconds":1.5,"move":[13,-5,0],"scale":0.01}
  ],
  "magic":[{"what":"confetti","from":"nose","rate":30,"spread":120}]
}
```

Duration is 0.25 to 30 seconds and includes all keys. The last key holds until the end.
At impact (default 0), bends kick in and relax over 0.38 seconds, particles burst for 0.35 seconds,
and optional stars circle the head. Use `model` with the file name of a rigid GLB instead of `parts`
to animate a model. A GLB with its own animation uses its embedded keys. Files live beside the JSON.
Import the JSON in the gallery and click its picture under Effects.
There is no audio output. The video filter leaves the camera and microphone audio alone.
