# Repository rules

One of the Streamerz repositories: `streamerz` (the program), `streamerz-extension` (the browser part),
`streamerz-obs` (this one), `streamerz-relay` and `streamerz-web`. The commit, pull request and writing
rules are the same in all of them.

## Changes

- Commits: conventional commits, one line, max 72 characters: `type(scope)?: subject`. No body, no footer,
  no trailers. Turn the check on once per clone: `git config core.hooksPath .githooks`.
- `main` is protected: branch, pull request, green `ci-ok`, merge commit. Never squash or rebase.
- Every merge to `main` releases by itself: `type!:` major, `feat` minor, `fix` and `perf` patch. Don't tag
  or upload by hand.
- Every bug fixed gets a test.
- English everywhere, plain and short. No em or en dashes, no decorative symbols.

## The module

- OBS is live while this runs. Nothing here may block the graphics or UI thread, wait on the network, open a
  port, write a file or start a thread. Do the least work possible and nothing at all until asked.
- A refused request changes nothing. Check everything first, then write.
- Everything recovers by itself: Streamerz may crash, close or start again at any moment, and OBS may load another
  collection. Nothing here depends on it saying goodbye: temporary views, meters and profiling references expire when it
  goes silent. OBS owns its films, links, transitions and face layers. Timed layers end on the module clock, a missing source or canvas is an answer and never a crash, and a request asked twice does no harm.
  The rules for all repositories are `docs/RECOVERY.md` in `streamerz`.
- Take the scene and frontend state on the thread OBS and Aitum use for it, and release every reference.
- The requests are a contract: `docs/PROTOCOL.md` describes them. Adding a request or a field is a
  `feat` and raises `VERSION` in `src/streamerz.h` when Streamerz has to know. Never change or remove one
  without a `!`, and raise `PROTOCOL` in `scripts/component.py` with it.
- A new OBS major version is added to `OBS_MAX_MAJOR` only after the tests and a real OBS ran on it.
- No bundled libraries: OBS provides the API at load time.

## Releases

- `component.json` tells Streamerz what a release needs. `SHA256SUMS` lists every file and is signed with the
  Ed25519 key in the `release` environment. Streamerz pins its public half, in `release-key.pub` here.
- Changing the key needs a Streamerz release that trusts the new one first.

## Optional camera filter

- `streamerz-face` is a separate module and vendor. Keep it out of the ordinary module's
  sources, build identity, dependencies and downloads. The main module's rules stay in force.
- Only an applied filter on a visible camera may run one low priority worker. Keep one frame
  in flight. The render callback waits for the answer about its own picture only until `Pace::deadline`,
  and not at all once it keeps coming too late. Nothing else is ever waited for there. Queue
  destruction with OBS, discard stale results and release the worker and textures on hide.
- Keep camera pixels, coordinates and scores in process memory only. Never write, log, expose
  or transmit them. Send requested edge names and the OBS source name only.
- Tests use the drawn head (`tests/head.h`), never a picture of a person, a camera or the screen in use. The scripted
  tracker (`tests/stage.h`) never gets into the module.
- Measure a change with `face-test bench` on a real card (`scripts/on-card.sh`), and look at every look with
  `scripts/face-gallery.sh`. Put the numbers in `docs/FACE.md`.
- A look is data (`docs/LOOKS.md`), drawn here: never a copy of another app's.
- Windows headers define `near`, `far` and `small`: don't use them as names.
