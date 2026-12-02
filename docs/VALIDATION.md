# Validation notes

Latest pass: 2026-11-29.

- macOS 14 arm64, pspdev v20261101 (psp-gcc 15.2.0)
- PPSSPP 1.20.4 (SDL, macOS arm64)
- PSP-3000, firmware 6.61, ARK-5, PSPLINK over USB, 32 MB profile
- Jellyfin Server 12.4.0 at a private LAN address (HTTP)

## Host tests

```
36 test groups, 3160 checks, 0 failures
```

Covered:

- JSON edge cases (escapes, surrogate pairs, arena exhaustion, trailing data)
- wrap-safe 32-bit clock differences
- `jellyfin.txt` / env / URL parsing, including HTTPS rejection and base paths
- preferences, settings round-trip, password-remember behaviour
- sealed credential store: round-trip, tamper and wrong-console rejection,
  empty-file removal, migration out of a clear-text `settings.txt`
- logging disabled by default and no credentials written when enabled
- HTTP GET/POST, multi-chunk chunked bodies, redirect, truncation, 404,
  unreachable host
- auth, wrong password, 401 transparent re-auth, non-Jellyfin HTML, empty
  credentials, real-server read-only integration
- home/list/detail parsing, sorting, filters, pagination, marks
- poster pack persistence, corruption preservation, explicit clear, compaction
  without evicting live entries, capacity limits and cache hits across restarts
- worker auth/home/detail/image/mark, cache hit after worker restart
- WireGuard: BLAKE2s/HKDF/AEAD vectors, config parsing, timestamp monotonicity
  and crash invariants, local handshake and lwIP TCP/HTTP through a test peer,
  optional real-server tunnel probe
- fMP4 parsing, PSMF muxing, video/audio ring bounds and the playback cache
- library navigation, viewport scrolling, list rows and view-mode persistence
- full headless app: home → library → search → detail → player, marks, detail
  navigation and track popups, theme change + restart, token reuse, OSK seam,
  suspend/resume, slow-server responsiveness, zero steady-state allocations,
  server loss + reconnect + re-auth
- update: version ordering, manifest parsing (comments, repeated notes, size,
  relative and HTTPS URLs, malformed files), worker check against the fake
  server, `EBOOT.PBP.new`/zip downloads, short-download deletion, local
  `update.txt`
- support bundle: content fields, settings whitelist, credential/MAC/URL
  redaction, log tail only when logging is on, truncation marker

Integration against the real server is read-only (auth, home, list, detail).
Marks are exercised against the fake server.

## PSP build

- `psp/EBOOT.PBP` ≈ 1.3 MB (pspdev v20261101), firmware target 6.60
- no compiler errors or warnings
- the build caps the heap at 6 MB and the EBOOT boots on hardware

## Hardware run (PSP-3000)

- Boot to Home with a saved profile: APCTL connect and first handshake, 60 FPS
  UI, real artwork and Cyrillic text
- memory at boot: free 11,707 KB, largest block 11,659 KB, heap 719 KB; after
  browsing: free 10,967 KB; after a film: 8,359–8,407 KB free, heap peak 5.5 MB
- poster cache: one `cache/posters.pak`, index flushed after each put
- playback: H.264 picture and AAC audio together, seek, pause, resume position,
  subtitles on the server and local paths
- WireGuard to the real server: handshake, lwIP TCP, Jellyfin HTTP, home rails;
  VIP chip and the VPN tabs show endpoint, handshake age and counters
- WireGuard timestamps: first handshake after a clean exit connected on
  `attempt 1` with the persisted ceiling; two rekeys also completed on the
  first attempt. A stale floor recovered with the 1 h/2 h/4 h/8 h/16 h probes
- Network dialog: opening it while connected asks first, Circle keeps the link,
  Cross reconnects the previous profile when the dialog is cancelled
- Player link loss: the full-width bar was replaced by a 16×16 corner glyph
- Credentials: PPSSPP migrated the old clear-text `settings.txt`, wrote
  `settings.txt.secrets`, and a fresh boot restored the session from it

## PPSSPP run

Browsing and networking only; PPSSPP does not implement the Media Engine path.

- boot → APCTL connect ~6.1 s → home loaded at ~7.1 s
- 60 FPS, 15–16 ms per frame, worst frame 66 ms (JPEG decode/upload)
- free RAM at boot 13,227 KB; heap peak 1,286 KB in the older pass
- Default shows 12 thumbnails (6×2), Small 16 (8×2), Extra small 27 (9×3) or 24
  with poster titles; 27 texture slots backed by the pack
- grid and list scroll by one row with the 120 ms slide; the 96-item window
  prefetches without a jump
- series/season pages, play next, description popup, marks and track popups were
  checked against the real server
- GU texture coordinates and `sceJpeg` context sizing were fixed during an
  earlier pass; the PSP renders the same frames

## Known gaps

- Long-run stability is unproven: no multi-hour playback soak test yet.
- MP4/HEVC sources rely on server transcoding; direct play is only attempted for
  H.264/AAC MP4.
- WireGuard outer IPv6 is impossible from a user-mode EBOOT, and the lwIP build
  routes IPv4 only.
- PPSSPP cannot validate video playback, so playback regressions need hardware.
- The PSP network settings dialog cannot be opened while connected; the app asks
  and disconnects first (see `docs/USAGE.md`).
