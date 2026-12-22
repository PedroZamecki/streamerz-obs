# Requests

Vendor `streamerz` of obs-websocket 5, sent with `CallVendorRequest`. Every answer to a request other than
`version` has a `state`. Anything but the state meant for success changed nothing. Unknown fields are ignored on
both sides.

| Request | Since | Fields | Answer |
| --- | --- | --- | --- |
| `version` | 1 | | `version` (the number in this column), `build` (names the exact build), `release` (1.0.0 on), `profiling`, `links`, `adopt` |
| `profile_begin` | 1 | | `token`, or `state` and what `profile_read` answers |
| `profile_read` | 1 | `token` | `state`, `budgetMs`, `truncated`, `rows` |
| `scene_links` | 2 | `width`, `height` | `state`, `links` |
| `scene_link` | 2 | `sceneUuid`, `width`, `height`, `scene` | `state`, `scene` |
| `scene_adopt` | 2 | the same | the same, and refuses to replace a different link |

## States

| State | Meaning |
| --- | --- |
| `ready` | Done. For `scene_link` and `scene_adopt`, OBS holds the link that came back |
| `invalid` | A field is missing or out of range |
| `unsupported` | This OBS has no canvases |
| `no_scene` | The scene isn't on the main canvas |
| `no_vertical` | No scene of that name on a vertical canvas of that size |
| `conflict` | `scene_adopt` found a different link and kept it |
| `failed` | OBS didn't take the change |
| `busy`, `empty`, `expired` | Profile: someone else is sampling, nothing was measured, or the token is old |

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
