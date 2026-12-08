# Aglantha

A Jellyfin client for the PlayStation Portable, written from scratch in C99.

Aglantha browses a Jellyfin library and plays H.264/AAC streams on the PSP's
Media Engine, and it can reach a remote server through its own built-in
WireGuard VPN client:

- home rails, a library grid/list with search, filters and sorting, and global
  search across every library with grouped results
- series, season and episode pages, watched/favourite marks
- a player with a transport deck, seeking, chapters, skip intro/credits,
  autoplay, trickplay seek previews, live subtitles and a volume control the
  console's own keys and Up/Down keep extending past 100%
- **WireGuard VPN support** — a userspace client with lwIP, carrying the app's
  own traffic without a system-wide VPN
- **in-app software update** — checks GitHub releases, stages a new EBOOT and
  commits the swap from the staged build
- a poster cache on the Memory Stick and a 60 FPS interface

License: **GPL-3.0-or-later**. Third-party notices are at the end of this file.

## Disclaimer

Aglantha is a spare-time homebrew project. It is **not affiliated with,
endorsed by, sponsored by or approved by** Jellyfin, Inc., the Jellyfin project,
Sony Interactive Entertainment Inc., Sony Corporation, or any other rights
holder. "Jellyfin" is a trademark of Jellyfin, Inc. "PlayStation", "PSP" and
"PlayStation Portable" are trademarks of Sony Interactive Entertainment Inc.
All other trademarks belong to their respective owners. Aglantha uses
Jellyfin's public HTTP API and contains no code from Jellyfin or Sony.

## Status

Works on a PSP-3000 (6.61, ARK-5) and in PPSSPP 1.20.4 against Jellyfin 12.4.0.
PPSSPP can browse and sign in, but it does not implement the AVC path the player
uses, so video playback needs real hardware.

`make test` reports **46 groups, 3847 checks, 0 failures**.

## Install

1. Download `aglantha-psp.zip` from a release, or build it yourself (below).
2. Connect the PSP over USB (Settings → USB Connection) or use a card reader.
3. Extract the zip inside `PSP/GAME/AGLANTHA/`. It contains `EBOOT.PBP` and
   the `fonts/` folder the text renderer needs; keep them together.
4. On the PSP: **Game → Memory Stick → Aglantha**.
5. On first run, enter the server address, user and password and press Square
   to sign in — or drop a `jellyfin.txt` next to the EBOOT first (see
   [`docs/USAGE.md`](docs/USAGE.md)).

Requires custom firmware (6.60/6.61 with ARK-4, PRO or LME). An optional
`wireguard.conf` in the same folder enables remote access
([`docs/WIREGUARD.md`](docs/WIREGUARD.md)). `settings.txt`, its sealed
`settings.txt.secrets` and the poster cache also live there, so replacing only
the EBOOT keeps them. `fonts/` is replaceable: drop in other `.ttf`/`.otf`
faces and pick one in Settings → System → Font.

Once installed, **Settings → System → Software update** checks GitHub and can
install a newer release in place ([`docs/UPDATE.md`](docs/UPDATE.md)). The staged
launch needs CFW with `SystemCtrlForUser` (ARK-4/5, PRO or LME). It prefers the
full `aglantha-psp.zip`, so bundled fonts and future loose files are updated
too; settings, cache and credentials are preserved.

## Building instructions

- PSP-1000/2000/3000 with custom firmware; WPA2 needs ARK-4 or newer.
- [pspdev](https://github.com/pspdev/pspdev) with `psp-config` on `PATH`.
- A C99 compiler and `make` for the host tests; Python 3 for the fake server.
  On macOS, Homebrew `jpeg` lets the host simulator show real posters and
  Homebrew `freetype`/`pkg-config` provide text rasterization (pspdev includes
  FreeType for the PSP build). The PSP EBOOT uses mbedTLS from pspdev; the
  host test build uses a TLS stub because the simulator talks to the fake
  server over HTTP.

```sh
make test        # host unit + fake-server tests (real-server part is optional)
make test-asan   # same tests under AddressSanitizer and UBSan
make strict      # first-party sources with the full warning set
make check       # strict + test + test-asan (+ format-check with clang-format)
make sim         # host simulator: build/aglantha-sim
make psp         # PSP build: psp/EBOOT.PBP + build/aglantha-psp.zip
```

`make strict` prints the warning count but only fails on real errors (or when
`STRICT_WERROR=1`). The optional integration test talks to a real server only
when `AGLANTHA_RUN_INTEGRATION=1` is set.

## Releases

[Releases](https://github.com/gyenchev/aglantha/releases) are produced by the
GitHub Actions workflow:

- every merge to `main` publishes a **patch** release (`X.Y.Z` -> `X.Y.(Z+1)`);
- once a day at 04:00 UTC, if `main` gained commits since the previous minor, a
  **minor** release (`X.Y.Z` -> `X.(Y+1).0`) is published whose changelog lists
  every commit since that previous minor (the merge-to-patch commits are
  filtered out), and the patch releases are deleted so the release list keeps
  one entry per minor version.

Each release builds `aglantha-psp.zip` (EBOOT plus `fonts/`) and `EBOOT.PBP`,
tags the commit and attaches both.

## Documentation

| Document | Contents |
|---|---|
| [`docs/USAGE.md`](docs/USAGE.md) | controls, connection file, on-card files, credentials |
| [`docs/WIREGUARD.md`](docs/WIREGUARD.md) | VPN setup, keys, network profile |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | layers, threads, UI metrics, memory |
| [`docs/PLAYBACK.md`](docs/PLAYBACK.md) | stream pipeline, buffering, subtitles, OSD |
| [`docs/MUSIC.md`](docs/MUSIC.md) | music browsing, audio queue, playlists, lyrics |
| [`docs/API.md`](docs/API.md) | Jellyfin endpoints and device profile |
| [`docs/UPDATE.md`](docs/UPDATE.md) | GitHub update source, staged self-commit, rollback |
| [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) | host simulator, fake server, PSPLink, releases |
| [`docs/VALIDATION.md`](docs/VALIDATION.md) | measured results and known gaps |
| [`docs/HARDWARE-CHECKLIST.md`](docs/HARDWARE-CHECKLIST.md) | device checklist |

## Known limitations

- HTTPS uses a small bundled root set and works with publicly trusted
  certificates (including GitHub). Self-signed Jellyfin certificates are
  rejected; use the HTTP port or a reverse proxy. When the PSP clock is unset,
  certificate expiry is ignored, but hostname and chain checks still run.
- The WireGuard VPN is app-local: it carries Aglantha's traffic, not the PSP's.
- The player asks for H.264 baseline at ≤480×272 with AAC stereo, so the server
  must transcode other sources; H.264/AAC MP4/MOV files are attempted as direct
  play.
- The PSP decoder has no playback rate control, so Aglantha does not offer a
  speed setting; video plays at 1.0x.
- Trickplay seek previews need a tile that fits the PSP JPEG decoder's 512x384
  limit; Jellyfin's default 10x10 grid at 320 px is too large, so previews may
  only appear on servers configured with smaller tiles.
- Music streams are transcoded to MP3 and held in a 6 MB buffer; very long
  audiobooks are a follow-up. Background audio keeps playing while browsing,
  but a user-mode EBOOT cannot turn the PSP screen off.
- The software update trusts GitHub over HTTPS and checks the asset size and PBP
  magic; v1 has no signed-manifest verification. GitHub's unauthenticated API
  allows 60 requests/hour, only stable releases and the EBOOT are updated, and
  the staged launch needs CFW with `SystemCtrlForUser`. A post-commit crash
  needs `EBOOT.PBP.bak` and a file manager; the PSP loadexec/swap path still
  needs a real-console run.
- No live TV, DVR, downloads or sync play.
- The saved password and token are sealed to the console's WLAN MAC. That stops
  a Memory Stick being read on a PC, not a determined owner of the console. See
  [`docs/USAGE.md`](docs/USAGE.md#credentials).

## Third-party notices

- **lwIP** — BSD-3-Clause, see `third_party/lwip/COPYING`. The in-tunnel
  TCP/IP stack.
- **Monocypher** — BSD-2-Clause, see `third_party/monocypher/LICENCE.md`.
  X25519, ChaCha20-Poly1305 and BLAKE2b.
- **DejaVu Sans** — Bitstream Vera / DejaVu license, see
  `third_party/fonts/DejaVu-LICENSE.txt`. Runtime text rendering.
- **Noto Sans** — SIL OFL 1.1, see `third_party/fonts/NotoSans-LICENSE.txt`.
- **Roboto** — Apache 2.0, see `third_party/fonts/Roboto-LICENSE.txt`.
- **Open Sans** — SIL OFL 1.1, see `third_party/fonts/OpenSans-LICENSE.txt`.
- **FreeType** — FTL / GPLv2, build-time dependency (bundled with pspdev and
  available from Homebrew on the host). Glyph rasterization.
- **pspdev / PSPSDK** — BSD-licensed toolchain, build-time dependency.
- **libjpeg** — host simulator only; not part of the EBOOT.
- **mbedTLS** — Apache-2.0, build-time dependency (pspdev and the host).
  TLS 1.2 for the HTTPS client.
- **Jellyfin** is a separate project; this client only uses its public HTTP API
  and contains no client source from Jellyfin or other Jellyfin clients.
