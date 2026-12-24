# Aglantha

[![Get it on PSPStore](https://pspstore.baboonlabs.io/badge.svg)](https://pspstore.baboonlabs.io/app/aglantha) [![Get it on Brewology](docs/brewology-badge.svg)](https://store.brewology.com/psp/aglantha/)

A Jellyfin client for the PlayStation Portable, written from scratch in C99.

Aglantha browses a Jellyfin library and plays H.264/AAC video on the PSP's
Media Engine. It can also stream music and reach a remote server through a
built-in WireGuard client.

## Features

- Home with libraries, Continue Watching, Next Up and per-library Recently Added lanes, plus per-library Home visibility toggles
- Movie, series, season and episode pages, with watched/favourite marks and
  resume points
- Library grid or list, sorting, filters and global search across every library
- **L + R** reloads Home, Library, Search or Detail in place; returning to a
  browsing page also refreshes it
- A video player with a transport deck, seek previews, chapters, skip
  intro/credits, autoplay, live subtitles and console volume with a digital
  boost past 100%
- Music, audiobooks and podcasts: artists, albums, tracks, playlists, queue,
  shuffle/repeat, lyrics and playback while browsing
- **WireGuard VPN support** — a userspace client that carries Aglantha's own
  traffic, not a system-wide VPN
- **In-app updates** — checks GitHub releases and installs a new build without
  a PC
- Poster/backdrop cache on the Memory Stick, 60 FPS interface, themes, UI sizes
  and replaceable fonts
- Optional diagnostics overlay and a one-press GitHub issue report

License: **GPL-3.0-or-later**. Third-party notices are at the end of this file.

## Install

1. Download `aglantha-psp.zip` from a release, or build it yourself (below).
2. Connect the PSP over USB (Settings → USB Connection) or use a card reader.
3. Extract the zip inside `PSP/GAME/AGLANTHA/`. `EBOOT.PBP` carries the
   default DejaVu Sans face itself, so text renders even if `fonts/` is
   missing; the zip also bundles `fonts/` with the extra selectable faces.
4. On the PSP: **Game → Memory Stick → Aglantha**.

Requires custom firmware (6.60/6.61 with ARK-4, PRO or LME).

## Connect

On first run, enter the Jellyfin server address, port, user and password, then
press **Square** to sign in. Settings are saved, so later launches go straight
to Home. Servers with sign-in disabled can be used without a password.

You can also drop a `jellyfin.txt` next to `EBOOT.PBP` before the first launch:

```ini
host=192.168.1.10
port=8096
user=alice
password=secret
device_name=Living Room PSP
```

The address field takes a bare host or a full `http://`/`https://` URL with an
optional path prefix; the port has its own row. `jellyfin.txt` also accepts
`host:port`. HTTPS is only accepted when the server certificate chains to one
of the roots bundled for the updater (Let's Encrypt, Sectigo, DigiCert G2);
self-signed certificates and other CAs are rejected. Use plain HTTP on the LAN,
or a reverse proxy with a covered certificate. See
[`docs/USAGE.md`](docs/USAGE.md) for more examples.

For remote access, add an optional `wireguard.conf` in the same folder and turn
**Settings → Network → VPN (WireGuard)** on
([`docs/WIREGUARD.md`](docs/WIREGUARD.md)).

## Status

Works on a PSP-3000 (6.61, ARK-5) and in PPSSPP 1.20.4 against Jellyfin 12.4.0.
PPSSPP can browse and sign in, but it does not implement the Media Engine path
the player uses, so video playback needs real hardware.

`make test` reports **47 groups, 3867 checks, 0 failures**.

## Updating

**Settings → System → Software update** checks GitHub and installs a newer
release in place. Settings, cache and credentials are preserved
([`docs/UPDATE.md`](docs/UPDATE.md)).

## Documentation

| Document | Contents |
|---|---|
| [`docs/USAGE.md`](docs/USAGE.md) | installation, server setup, controls, files, credentials |
| [`docs/WIREGUARD.md`](docs/WIREGUARD.md) | VPN setup, configuration examples, troubleshooting |
| [`docs/UPDATE.md`](docs/UPDATE.md) | in-app and manual updates, rollback |
| [`docs/PLAYBACK.md`](docs/PLAYBACK.md) | video features, subtitles, buffering, playback settings |
| [`docs/MUSIC.md`](docs/MUSIC.md) | music browsing, queue, playlists, lyrics |
| [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) | host simulator, tests, PSP build, releases |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | code layout, threads, memory, UI internals |
| [`docs/API.md`](docs/API.md) | Jellyfin endpoints and device profile |
| [`docs/VALIDATION.md`](docs/VALIDATION.md) | measured results and known gaps |
| [`docs/HARDWARE-CHECKLIST.md`](docs/HARDWARE-CHECKLIST.md) | device test checklist |

## Known limitations

- HTTPS trust is limited to the small root set bundled for GitHub updates
  (ISRG/Let's Encrypt, USERTrust/Sectigo and DigiCert G2). A Jellyfin server
  works over HTTPS only when its certificate chains to one of those; self-signed
  and other private-CA certificates are rejected. Use HTTP on the LAN or a
  reverse proxy with a covered certificate.
- The WireGuard VPN is app-local: it carries Aglantha's traffic, not the PSP's.
- The player asks for H.264 baseline at ≤480×272 with AAC stereo, so the server
  must transcode other sources. H.264/AAC MP4/MOV files are attempted as direct
  play.
- The PSP decoder has no playback-rate control, so video always plays at 1.0x.
- Trickplay previews need a tile that fits the PSP JPEG decoder's 512×384 limit;
  Jellyfin's default 10×10 grid at 320 px is too large.
- Music is transcoded to MP3 and held in a 6 MB buffer; very long audiobooks are
  a follow-up. Audio keeps playing while browsing, but a user-mode EBOOT cannot
  turn the screen off.
- The updater trusts GitHub over HTTPS and checks the asset size and PBP magic;
  there is no signed manifest. A post-commit crash needs `EBOOT.PBP.bak`; the
  PSP loadexec/swap path still needs a real-console run.
- No live TV, DVR, downloads or sync play.
- The saved password and token are sealed to the console's WLAN MAC. That stops
  a Memory Stick being read on a PC, not a determined owner of the console. See
  [`docs/USAGE.md`](docs/USAGE.md#credentials).

## Building

You need [pspdev](https://github.com/pspdev/pspdev) with `psp-config` on
`PATH`, plus a C99 compiler and Python 3 for the host tests:

```sh
make test        # host unit + fake-server tests
make sim         # host simulator: build/aglantha-sim
make psp         # psp/EBOOT.PBP + build/aglantha-psp.zip
```

`make test-asan`, `make strict` and `make check` add sanitizers and the full
warning set. See [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) for the
simulator, PSPLINK and release workflow.

Releases are built by GitHub Actions: every merge to `main` publishes a patch
release, and a daily run publishes a minor release.

## Disclaimer

Aglantha is a spare-time homebrew project. It is **not affiliated with,
endorsed by, sponsored by or approved by** Jellyfin, Inc., the Jellyfin project,
Sony Interactive Entertainment Inc., Sony Corporation, or any other rights
holder. "Jellyfin" is a trademark of Jellyfin, Inc. "PlayStation", "PSP" and
"PlayStation Portable" are trademarks of Sony Interactive Entertainment Inc.
All other trademarks belong to their respective owners. Aglantha uses
Jellyfin's public HTTP API and contains no code from Jellyfin or Sony.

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
