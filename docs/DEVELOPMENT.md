# Development notes

## Host checks

```sh
make test          # host unit and fake-server tests
make test-asan     # the same tests with AddressSanitizer and UBSan
make strict        # first-party C99 warning sweep; STRICT_WERROR=1 to fail
make analyze       # GCC -fanalyzer (skipped with clang)
make format-check  # clang-format --dry-run; skipped if not installed
make check         # strict test test-asan format-check
```

Objects are kept per configuration under `build/host/obj`, `build/asan/obj`
and `build/psp/obj`.

## Host simulator

```sh
make sim
./build/aglantha-sim --data build/sim-data --script tests/ui_walkthrough.txt \
                    --shot build/shots/final.ppm
```

With no settings, the simulator loads `JELLYFIN_HOST` / `JELLYFIN_USER` /
`JELLYFIN_PASSWORD` or the first connection file it finds. Screenshots are PPM
(P6) and can be converted with `sips -s format png in.ppm --out out.png` on macOS
or ImageMagick elsewhere.

`--mock-player <osd|skip|autoplay|seek>` raises the player with the fields a
running stream would publish (chapters, segments, trickplay geometry and a
synthetic preview). Without `--mock-player`, the host has no Media Engine, but
`AGLANTHA_HOST_VIDEO=1` enables a small host-only decoder stand-in that accepts
a real `PfVideoStream` window from `nw_job_stream`, advances playback from wall
time and reserves the same decoder large block as the PSP; the integration
suite below uses it. `tools/capture_playback_shots.sh` starts the fake server,
drives the mock screens and refreshes `docs/screenshots/playback/*.png`.

Script commands (one per line):

```
wait 180            # run N frames
waitfor home.loaded=1 30000   # pump frames until a predicate, or fail
assert playback=playing       # fail immediately unless true
state state.txt     # dump App, connection, settings, decoder/memory/log state
shot out.ppm
tap cross           # press+release for one frame
hold right 30       # hold for N frames (repeat logic in the app applies)
chord l r           # hold two buttons together (L+R page refresh)
suspend             # run the suspend hook (stop report before sleep)
resume              # signal resume (progress report, retry current page)
analog 60 0 20      # push the nub for N frames
osk night           # answer the next OSK with "night" (AGLANTHA_OSK_TEXT)
sleep 500           # milliseconds
vol up|down
mute on|off
net up|down
quit
```

`--logging` enables `settings.logging` for the run and writes
`<data>/aglantha.log`. A failed `waitfor`/`assert` or unwritable `state` file
prints the failed predicate with the actual state summary and exits non-zero.

Predicates are `key<op>value` with `=`, `!=`, `<`, `<=`, `>`, `>=` or `~`
(substring); numeric comparisons can name another key on the right, for example
`large.decoder<=limit.decoder`. Useful keys include `page`, `page.load`,
`home.loaded`, `home.error`, `home.libraries`, `home.sections`,
`library.loaded`, `library.items`, `detail.loaded`, `detail.tracks`,
`detail.actions`, `playback` (`idle`/`buffering`/`playing`/`finished`/`failed`),
`playback.error`, `player.page`, `player.item`, `player.session`,
`player.paused`, `player.osd`, `player.frames`, `player.position_ms`,
`decoder.reserved`, `decoder.active`, `large.decoder`, `large.video`,
`large.total`, `limit.*`, `memory.free`, `memory.largest`,
`memory.heap.current`, `memory.heap.peak`, `connection.host`,
`connection.port`, `connection.user`, `connection.server`,
`settings.tab`, `settings.focus`, `settings.logging`, `settings.bitrate` and
`settings.video_buffer`. Newer diagnostic/player keys include
`player.osd_sel`/`player.osd_panel` (named), `player.sub_local`,
`player.sub_index`, `player.sub_loaded`, `player.sub_loaded_index`,
`player.sub_cues`, `player.seeking`/`player.seek_pending`,
`player.buffer_start`/`player.buffer_end`, `cache.used`/`cache.cap`,
`detail.resume_prompt`/`detail.position_ticks`, `volume.level`/`volume.boost`,
`diag.follow`/`diag.scroll`/`diag.max_scroll`, `connection.device_id`,
`home.section.N.label`/`count`, `settings.hidden.N`/`settings.hidden_count`
(plus the matching `hidden_recent` keys), and `settings.ui_font`,
`font.selected`/`font.default`/`font.ascii`/`font.cyrillic`/`font.choices`/
`font.choice.N`.

`osk` feeds the same OSK seam the headless tests use. An empty `osk` (no text)
makes the next keyboard return an empty string, which is how the recent-search
screen is reached in the walkthrough.

`AGLANTHA_NO_AUTOCONN=1` suppresses connection-file/env auto-setup.

### Global search walkthrough

`tests/ui_search_walkthrough.txt` drives the real search screen against the
fake server and writes the screenshots under `docs/screenshots/global-search`:

```sh
mkdir -p build/sim-data build/shots
AGLANTHA_DATA=build/sim-data python3 tests/fake_jellyfin.py --port 18103 --mode normal &
make sim
JELLYFIN_HOST=127.0.0.1 JELLYFIN_PORT=18103 JELLYFIN_USER=admin \
JELLYFIN_PASSWORD=secret \
./build/aglantha-sim --data build/sim-data \
    --script tests/ui_search_walkthrough.txt --shot build/shots/final.ppm
kill %1
```

The script opens search from Home, types `night` through the OSK seam, scrolls
through the grouped hits, turns to page 2 with R, clears the query to show the
recent searches, and then opens a library to show the scoped variant.

### Software update walkthrough

`tests/ui_update_walkthrough.txt` opens Settings → System → Software update,
shows the latest release and the version list, confirms an install, captures
the progress and ready states, and ends on the manual fallback (the host has no
CFW loader). `tools/capture_update_shots.sh` starts the fake server with the
release fixtures and refreshes `docs/screenshots/self-update`.

### Detail resume walkthrough

`tests/ui_resume_walkthrough.txt` opens a partly watched movie, shows the single
Resume button and its Resume/Start over popup, then repeats for a movie with no
saved position and for a season whose next-up episode is partly watched.
`tools/capture_resume_shots.sh` starts the fake server and writes the PNGs under
`build/shots/detail-resume` for attaching to the PR description.

## Real Jellyfin integration suite

`tools/real_jellyfin_integration.py` runs the host simulator against a real
Jellyfin server. It builds `build/aglantha-sim`, uses disposable data
directories, enables logging, sets `AGLANTHA_HOST_VIDEO=1`, discovers server
identity, libraries and a playable item through the Jellyfin API, then drives
the app through several scripted passes. All server expectations are computed
dynamically from the Jellyfin API; no item names, ids or library counts are
hardcoded. Playback changes the item's resume position on the server, as any
real client does.

The main pass covers Home → library → detail → real stream playback, including:

- OSD controls: Triangle opens the deck, Up/Down switch between transport and
  function rows, Left/Right move the focused control, and Up/Down do not change
  console volume while the deck is open (`--mock-volume 20`). Cross on Fwd10
  triggers a seek and the stream resumes frames.
- Pause/resume, a repeated `tap r` seek to past the server's resume threshold,
  repeated playback from the detail page with the Resume/Start-over popup,
  and an immediate stop while the next playback is still preparing.
- After every stop: decoder reserved/active are 0, all owned large blocks
  (`large.decoder`, `large.video`, `large.feed`, `large.subtitle`,
  `large.music`, `large.total`, `large.blocks`) are 0, `large.summary` is
  `large 0 B`, and heap live allocations return to the browsing baseline within
  tolerance.
- Suspend/resume reports through the host hook (`report: suspend stop seq` and
  `lifecycle: resumed`), playback continuing across resume, and held Down with
  the OSD closed producing repeated `volume: pad` steps.
- Server checks through the Jellyfin API after the run:
  `UserData.PlaybackPositionTicks` matches the last reported stop position, the position
  advanced past the seeked point, and `/Sessions` has no active playing item
  for the integration device.
- Expected Home section labels/counts, library `min(96, total)` item count,
  Settings tabs/defaults, and Diagnostics follow/scroll behavior: starts at the
  bottom, Up pauses follow and scrolls one line, a new log line (`Square` cache
  clear) leaves paused scroll alone, reaching the bottom re-enables follow,
  and newer log lines follow the bottom again. Screenshots are checked as
  valid 480x272 PPMs.

The suite then runs these additional scripted passes against the same server:

- **Exit while playing**: reuses the main data directory, reaches playback,
  captures state and sends `quit`. After the process exits it verifies the
  server's saved position advanced to the exit stop report, the stop report was
  logged before the worker stopped, and no active playing `/Sessions` entry
  remains for that device.
- **SD buffer / playback cache**: a seeded disposable settings file selects
  SD buffering with a 128 MB cache. During playback it asserts the SD feeder
  (`large.feed`, within `limit.feed`), decoder and video blocks within their
  limits, cache usage/cap, log evidence that `playback.pak` opened, and a seek
  exercised inside the cached range (`cache: seek to …`). Stop asserts every
  large block (including feed) is freed, heap returns to baseline, and
  `playback.pak` is removed.
- **Local subtitles**: discovers a playable item with a text subtitle track
  (SRT/ASS/WebVTT, skipping bitmap-only codecs). If none exists in the bounded
  library scan it prints an explicit `SKIP` message and does not fail. When
  found it seeds local rendering with that track's language, asserts the track
  fetch, fetched bytes, parsed cue count and released `large.subtitle` block,
  switches to another text track through the OSD while the stream runs (the
  old deferred-fetch/HLS-buffer-borrow path), toggles subtitles off/on with
  Square while playback stays alive, and checks clean stop/heap/large-block
  cleanup and absence of unavailable-track/fetch errors.
- **Stale-token re-auth and token reuse**: seeds a disposable `settings.txt`
  with a deliberately stale token plus valid plaintext credentials (the app
  migrates them to `settings.txt.secrets`). The first run must transparently
  re-authenticate exactly once (`api: got 401, re-authenticating once`), load
  Home with a token, and leave no plaintext secrets in settings or artifacts.
  A second run on the same data directory must load Home directly with
  `connection.token=1` and no 401/re-auth/sign-in log line.
- **Navigation / refresh / stale prune**: seeds stale and valid hidden library
  and recent ids, verifies the home load prunes stale ids while keeping valid
  ones, checks per-library section labels/counts against server API data, and
  uses the L+R chord to refresh Home, Library and Detail (checking request
  counts and stable loaded/selection state). It also returns Home twice to
  catch stale section-label state after repeated navigation.

The integration runner lives in `tools/jellyfin_integration/` (`common.py`,
`api.py`, `harness.py`, `cli.py`, and one module per scenario under
`scenarios/`); `tools/real_jellyfin_integration.py` is the executable entry
point. The full pass takes roughly 1–2 minutes on a LAN and prints all check
counts, plus an explicit skip summary if the subtitle pass is unavailable.

The suite also validates UI rendering and fonts:

- Every main-pass page screenshot is checked in pixel regions (header title,
  footer hints, body content, settings tabs, and the player OSD top/middle/
  bottom bands).
- An Extra small UI pass captures Home, every Settings tab, Diagnostics and the
  player OSD, checking the scaled layout still renders in the expected bands.
- Font passes verify the bundled DejaVu face renders with no `fonts/` directory,
  a stale or case-variant default filename normalizes to the bundled row, the
  font picker hides duplicate default/AppleDouble files, an optional face can
  be selected and switched back, a missing selected face falls back to the
  bundled default, and rendered text pixels are present throughout.
- Do not commit credentials, connection files, generated logs, state dumps or
  screenshots; keep temporary test files under `/tmp/opencode/`.

```sh
JELLYFIN_HOST=192.168.1.10 JELLYFIN_PORT=8096 \
JELLYFIN_USER=alice JELLYFIN_PASSWORD=secret \
tools/real_jellyfin_integration.py --out /tmp/opencode/jellyfin-integration
```

`JELLYFIN_HOST` is a bare host, `host:port` or `http://host[:port][/path]`
(`https` is not supported by the host TLS stub); `JELLYFIN_PORT` overrides the
port. `JELLYFIN_URL` can supply the address instead, and
`JELLYFIN_CONNECTION_FILE=...` or `--connection-file PATH` reads the same
`jellyfin.txt` format (`host`, `port`, `user`, `password`). Missing settings
print usage and exit non-zero. Never commit credentials, connection files or
generated logs; keep temporary test files under `/tmp/opencode/`.

For repeated local runs, put the credentials in the gitignored file
`run/real-jellyfin.env`:

```sh
set -a
. run/real-jellyfin.env
set +a
tools/real_jellyfin_integration.py --out /tmp/opencode/jellyfin-integration
```

The file uses the variables above (`JELLYFIN_HOST`, `JELLYFIN_PORT`,
`JELLYFIN_USER`, `JELLYFIN_PASSWORD`). Coding agents must run the suite for
every PR before requesting review; see `AGENTS.md`.

`--data DIR` selects the data directory (a temporary one outside the repository
is used by default and removed afterwards) and `--out DIR` selects where the
script, state dumps, PPM screenshots, simulator output and `aglantha.log` are
kept. Additional passes write into subdirectories of `--out`. Artifacts are
preserved on failure, and the command exits `0` only when every check passes.
The host simulator cannot decode video pixels, so the player screenshot is
dark, but playback state, stream timestamps/frames, cache/feed blocks and memory
accounting are real. PPSSPP/real-hardware Media Engine playback still needs a
manual console run (see `docs/HARDWARE-CHECKLIST.md`).

## Fake Jellyfin server

```sh
python3 tests/fake_jellyfin.py --port 18096 --mode normal
```

Endpoints are the ones in `docs/API.md`. Test-only controls:

- `GET /__stats` — request/auth/mark counts and played/favourite/resume state
- `GET /__delay?ms=N` — add latency to every request
- `GET /__chunked` — multi-chunk chunked response
- `GET /__redirect` — 302 to `/System/Info/Public`
- `GET /__shutdown` — stop the server
- `POST /__reset` — reset marks/state
- `GET /api/github/releases` — GitHub releases fixture for the update page
- `GET /aglantha/EBOOT.PBP` — a small valid PBP for the staged download
- `GET /api/github/rate-limited` — a 403 with GitHub's rate-limit message

Start it with `--mode html` to simulate a non-Jellyfin HTTP server.
`--update-delay-ms N` slows the update asset in 8 KB chunks so the simulator
can capture the progress frame; `tools/capture_update_shots.sh` does this and
refreshes `docs/screenshots/self-update/*.png`.

Tests pick a per-process port automatically; set `AGLANTHA_FAKE_PORT` to override.

## PSP build

```sh
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"
make psp      # psp/EBOOT.PBP + build/aglantha-psp.zip
```

Install by extracting `build/aglantha-psp.zip` inside
`PSP/GAME/AGLANTHA/`; the zip is rooted there (`EBOOT.PBP` and `fonts/`).
The PSP build also reports the ELF's static `.text`/`.rodata`/`.bss` footprint
and fails if it exceeds `PSP_STATIC_BUDGET_KB` (default 9600 KiB) so new
static assets cannot silently take partition memory from video playback.
PPSSPP on macOS uses `~/.config/ppsspp/PSP` as the memory stick.

## Real PSP test through PSPLINK

Build an unencrypted PRX for PSPLINK; this does not replace the installed
`EBOOT.PBP`:

```sh
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"
make -C psp BUILD_PRX=1
```

Connect the PSP over USB, start PSPLINK on the PSP, then open two host
terminals. In terminal 1, serve the repository root as `host0:` and leave the
server running:

```sh
cd /path/to/aglantha
"$PSPDEV/bin/usbhostfs_pc"
```

In terminal 2, from the same repository root, connect with `pspsh`. At its
prompt you can launch the built PRX; use the `.prx`, not the installed
`EBOOT.PBP`:

```sh
cd /path/to/aglantha
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"
pspsh -n
```

At the `pspsh` prompt, run:

```
./psp/aglantha.prx
```

The `host0:` device maps to the directory served by `usbhostfs_pc`; `ms0:` is
the PSP Memory Stick. Use `pspsh` commands such as `ls`, `cp`, and `rm` to
transfer scripts/captures and inspect the app directory.

Stop the app with its own **Quit** entry (or reboot the console) before copying
a new build over `aglantha.prx`. Do not force-unload a running module with
`modstun` or `kill`: it leaves the worker, network and audio threads dangling
and the PSP can crash on the next launch.

For scripted input, copy a local script to
`ms0:/PSP/GAME/AGLANTHA/script.txt` before launching the PRX. Example script:

```
wait 1200
tap cross
wait 1800
shot ms0:/PSP/GAME/AGLANTHA/movies-loaded.ppm
tap down
wait 2
tap down
wait 2
tap down
wait 300
shot ms0:/PSP/GAME/AGLANTHA/poster-scroll.ppm
quit
```

`wait N` is a frame count (about 16 ms per frame at 60 FPS); `waitms N` is in
milliseconds. Increase the wait after `tap cross` if the screen still says
“Loading library…”. `shot` writes a PPM on the Memory Stick; copy it to the
host with, for example,
`cp ms0:/PSP/GAME/AGLANTHA/movies-loaded.ppm host0:/build/movies-loaded.ppm`.

The script takes control away from the physical buttons, so **always remove
`script.txt` after the run, including after a failed run**. `quit` exits the
app but does not delete the script. Also remove that run's PPMs and capture
flags from the Memory Stick. Back up and restore existing `aglantha.log`,
settings and `cache/posters.pak` when a test should not leave changes; do not
use Clear Cache on a shared/user cache.

To check poster caching, record the cache pack before a run, browse and quickly
scroll the movie library, then restart and revisit cached titles. Posters with
unchanged image tags should render from `cache/posters.pak`; cache compaction
must not discard existing entries. Use Clear Cache only with a disposable test
pack (or use the host cache tests) when checking explicit invalidation.

`psp/Makefile` uses pspdev's `build.mak` and overrides `EXPORT_OBJ` because a
plain EBOOT does not need prxexports (which pulls kernel-only symbols).

## Scripted PSP run (development aid)

If `ms0:/PSP/GAME/AGLANTHA/script.txt` exists, the PSP shell ignores real input and
runs the script instead:

```
wait 700
shot ms0:/PSP/GAME/AGLANTHA/home.ppm
tap cross
wait 220
shot ms0:/PSP/GAME/AGLANTHA/library.ppm
```

Commands: `wait N`, `waitms N`, `tap cross|circle|up|down|left|right|square|triangle|l|r|start|select`,
`play <ms0 pmf>`, `shot <ms0 path>`, `quit`. Remove the file to return to normal
control. This is how the PSP frames were validated without a physical
controller. `capture.flag` remains the simpler one-shot option.

## WireGuard test peer

`tests/wg_peer.py` generates a throwaway client key/config and acts as a real
WireGuard responder on loopback, then serves one HTTP request over the tunnel.
It needs the `cryptography` Python package (test-only, not in the EBOOT):

```sh
~/.venv-aglantha/bin/python tests/wg_peer.py --port 51899 --config-out /tmp/wg-local.conf &
WG_LOCAL_CONFIG=/tmp/wg-local.conf ./build/aglantha-tests wg
```

The test proves the handshake, transport encryption, keepalive, lwIP TCP, and
HTTP path without a server. For the real server, set `WIREGUARD_CONFIG` to a
real `.conf` and `AGLANTHA_RUN_INTEGRATION=1`, then run the same group; it
fetches `/System/Info/Public` from the Jellyfin instance in `.jellyfin`. Both
tests are skipped when their variables are unset. The endpoint in an exported
config must be current.

## Capturing the PSP frame

Create an empty file:

```
ms0:/PSP/GAME/AGLANTHA/capture.flag
```

At frame ~900 the app copies the draw buffer through the GE into RAM, writes
`capture.ppm` next to the EBOOT and removes the flag. This is a development aid;
it is never enabled by default. The same seam exists on the host
(`port_debug_capture`).

## Fonts and art

Text is rasterized at runtime by FreeType into two A8 glyph atlases (16 px and
32 px cells) at the exact size the screen uses (`view/font.c`). The faces live
in `third_party/fonts/`. The default DejaVu Sans face is linked into the binary
with `.incbin` in `view/font_default.c` so text renders without external font
files; the extra selectable faces are packaged by `make dist`. No generated
font C files are committed. The zip is the install artifact:

```sh
export PATH="$HOME/pspdev/bin:$PATH"
make psp          # EBOOT + build/aglantha-psp.zip
```

Extract the zip inside `PSP/GAME/AGLANTHA/`. `tools/deploy_psp.sh` copies
the EBOOT and the fonts to a mounted card.

```sh
python3 -m venv ~/.venv-aglantha
~/.venv-aglantha/bin/pip install pillow
~/.venv-aglantha/bin/python tools/bake_icons.py  # view/icon_data.c (18px button art)
~/.venv-aglantha/bin/python tools/bake_art.py    # psp/icon0.png, psp/pic1.png
```

Button icons are separate 32x32 texture cells drawn at 18x18; `view/buttons.h`
maps them to U+E000..U+E00B.

## Adding a page

1. Add an enum value in `app/app.h`.
2. Add `page_x_enter/draw/input` in `page/page.h` and implement in `page/`.
3. Call them from `app_enter_page`, and from the draw/input switch in `app.c`.
4. Use request ids for worker results and `app_page()` for state.
5. Do not block the UI thread; enqueue a worker job or return a placeholder.

## Rules of thumb

- no PSP headers outside `port/psp_*.c` and `shell/main_psp.c`
- no per-frame heap allocation; fixed arrays and bounded queues
- no locks held across sockets/files; the worker owns I/O
- never log tokens, passwords or full URLs with them
- the worker publishes bounded sample rings; only the PSP port touches
  `sceMpeg`/`sceAudio`, and only from the player's decode threads
- run `make test` after changes; integration skips cleanly unless
  `AGLANTHA_RUN_INTEGRATION=1`
- never commit `.jellyfin`, `run/`, logs, caches, `EBOOT.PBP` or build output

## Integration test device

The optional integration test (`test_integration`) is skipped unless
`AGLANTHA_RUN_INTEGRATION=1` is set.  When enabled it signs in to whatever
`JELLYFIN_HOST` / `run/jellyfin.txt` points at.  It uses the fixed device id
`aglantha-integration` so repeated runs update one Jellyfin device entry instead
of adding a new one for every run.  It is read-only apart from that session;
revoke or delete the device in Jellyfin's dashboard when done.

## Releases (GitHub Actions)

`.github/workflows/release.yml` releases on two triggers:

- **every merge to `main`** publishes a patch release (`X.Y.Z` -> `X.Y.(Z+1)`);
- **once a day at 06:00 EET** (04:00 UTC; GitHub cron has no DST, so it lands at
  07:00 EEST in summer) it publishes a minor release (`X.Y.Z` -> `X.(Y+1).0`)
  when `main` gained non-release commits since the previous minor tag.

It can also be started on demand with `gh workflow run release.yml`; the manual
`bump` input defaults to `patch` and can be set to `minor` or `major`. A manual
dispatch with `dry_run=true` builds and tests without tagging or publishing;
`allow_empty=true` releases even when `main` has no new commits since the last
release tag (default off).

- checks out `main` inside the pinned `pspdev/pspdev` image on a GitHub-hosted
  runner, then resets to the current `origin/main` so a queued run releases the
  latest state,
- skips when there is nothing to release: a patch run whose `main` tip already
  carries the latest tag, or a minor run without commits since the previous
  minor tag,
- runs `make test`,
- builds `make psp` with `VERSION=<next version>` (EBOOT plus
  `build/aglantha-psp.zip`; the image needs `$PSPDEV/bin` on `PATH` and the
  `zip` package). The version is compiled in, so no release commit is made,
- tags the commit it built `v<version>` and publishes a release whose notes
  follow the standard structure: the commit list since the previous tag (for a
  minor, every commit since the previous minor tag), first-install steps, the
  in-app updater and manual update steps, and the custom-firmware note,
- attaches `aglantha-psp.zip` (EBOOT and `fonts/`) and the bare `EBOOT.PBP`,
- for minor and major releases, uploads `aglantha-psp.zip` to PSPStore through
  its MCP endpoint (`tools/pspstore_release.py`) and submits the version for
  review. This step needs the repository secret `PSPSTORE_TOKEN`, an access
  token created in PSPStore My apps; it is never committed. PSPStore publishes
  after its admins review the version, so the store can lag the GitHub release.
  Existing approved/pending versions are skipped and a draft with the same
  version is resumed, so workflow reruns are safe;
- after a minor or major release, deletes all patch releases and their tags,
  keeping the release list to one entry per minor/major version.

The job runs with the repository's `GITHUB_TOKEN` and only needs `contents:
write`; PSPStore access uses `PSPSTORE_TOKEN`. To check PSPStore state without
uploading:

```sh
PSPSTORE_TOKEN=... python3 tools/pspstore_release.py --version 1.15.0 --check
```
