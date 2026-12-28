# Architecture

## Layers

The portable core (`base/`, `io/`, `jelly/`, `model/`, `view/`, `page/`,
`app/`) is C99 and contains no PSP headers. It is compiled unchanged for the
host simulator, host tests and the PSP build.

`port/port.h` is the platform seam umbrella. It includes the domain headers
`port_time.h`, `port_fs.h`, `port_net.h`, `port_sync.h`, `port_gfx.h`,
`port_sys.h`, `port_video.h` and `port_volume.h`, so existing core code keeps one
include while a translation unit can depend on only one area. The seam covers:

- input, graphics (rects and textured quads), text and a separate button-icon
  atlas drawn as textures (Cross/Circle/Square/Triangle/L/R/Select/Start/D-pad)
- UDP for WireGuard and the in-app TCP/IP stack
- time (wrapping 32-bit microseconds), CPU clock
- files (open/read/write/seek/rename/stat), data/cache directories
- TCP sockets, DNS, APCTL state, PSP network dialog
- kernel threads, mutexes, semaphores
- JPEG decode (host: libjpeg; PSP: `sceJpeg`)
- on-screen keyboard and network configuration dialogs
- memory diagnostics and the development framebuffer dump
- playback: a PSMF/AVC decode thread (`sceMpeg`), an AAC thread
  (`sceAudiocodec`/`sceAudio`) and the audio gain applied to decoded PCM
- the console volume keys and mute state, used to extend the volume past the
  firmware's top step

Pure format helpers used by the ports live in the portable core so they can be
tested on the host: `base/utf8.c` (the OSK's UTF-8/UTF-16 conversion),
`jelly/jpegdim.c` (the SOF marker scan that rejects progressive images),
`base/ppm.c` (framebuffer capture), `jelly/avclock.c` (playback clock, PTS,
pacing and seek targets) and `base/netprofile.c` (APCTL slot matching and
connect order). The ports keep only the platform-specific glue: texture
ownership, GU channel order, the PSP JPEG hardware reset, and the
`sceMpeg`/`sceAudiocodec` calls made from `port/psp_media.c`.

## Threads

- **UI thread** — input, page logic, drawing, texture uploads (at most three per
  frame: two posters and the backdrop). Never blocks on sockets, files or JPEG.
  Uses fixed storage.
- **Network lanes** — five independent worker threads: **API** (auth,
  catalogue, marks, preload list pages, trickplay), **image** (poster/backdrop
  fetch and JPEG decode), **stream** (HLS playlist/segment download),
  **control** (playback reports and subtitles) and **public** (GitHub update
  checks, downloads and issue reports, always with `no_vpn`). Each lane has its
  own queue and semaphore; the API, image, stream and control lanes have their
  own `ApiCtx`, while the public lane reuses the control context. A blocked
  request only stalls that lane.
  The API lane owns the shared JSON scratch; poster preload dispatches its image
  fetches to the image lane. Idle direct HTTP/1.1 connections are pooled by
  origin (`host`, port and TLS) and reused for sequential requests, so HLS
  segment fetches do not open a new TCP connection for every segment. WireGuard
  connections stay one-request-per-socket because the tunnel has only four
  lwIP slots and restart invalidates them.
  Navigation jobs keep FIFO order ahead of image and preload work. A link loss
  aborts an in-flight socket after 500 ms instead of waiting for the request
  timeout. A dedicated **WireGuard pump** thread owns the
  tunnel lifecycle as well as handshakes, keepalives and rekeys: a toggle
  publishes the desired state immediately and the pump starts/stops the tunnel
  on its next pass, so it never waits for a Jellyfin request. WireGuard remains
  single-owner and its transport calls are serialised with the pump, but the
  tunnel lock is released around wait points while plain HTTP lanes run
  independently.
- **System dialogs** — the PSP utility handles OSK/netconf rendering; the app
  polls once per frame and does not open a GU frame while they are visible.
- **Video thread** — owns the Media Engine: consumes the AVC sample ring, calls
  `sceMpegGetAvcNalAu`/`sceMpegAvcDecode` and publishes the latest frame. The
  UI only blits it.
- **Audio thread** — consumes the AAC ring, decodes with `sceAudiocodec` and
  submits chunks to `sceAudio` with the volume boost applied.
- **Audio-only thread** — music streams are MP3: the worker downloads the
  rendition and the port decodes it with `sceMp3` on a separate thread. The
  queue and now-playing page live in `app/app_music.c`; playback continues while
  other pages are open.

No API/JSON mutex is held across a request. The poster pack and JPEG engine
have their own short-lived locks; the WireGuard transport serialises its own
calls and TLS handshakes are serialised, while plain HTTP lanes run
independently. Lane shutdown is a stop flag + per-lane semaphore + bounded
thread join (8 s); the poster pack is flushed after each put and at shutdown, so
a forced exit does not lose the index. If the join expires the process exits and
the kernel reclaims the threads.

## Visual style

The shell keeps the same layout metrics but uses a glassy, PS3-inspired
surface: an animated layered wave backdrop and vertical gradient, translucent
navy glass panels and pills with a thin ice rim and top sheen, a cyan/teal
accent per theme, and a rounded blue focus halo on rows, cards, chips, tiles
and tabs. Semantic panels keep their bad/warn/good tone. See
`docs/PSP_APP_STYLE.md` for the app-wide chrome and settings tab-focus
behaviour.

Navigation uses short, cheap transitions (no per-frame allocation):

| Motion | Duration |
|---|---|
| Library one-row slide | 120 ms |
| List / settings row focus slide | 90 ms |
| Menu pop-in (sort, filter, tracks) | 140 ms |
| Page fade-in and header accent sweep | 160 / 180 ms |
| Backdrop wave drift | continuous, time-based |

All animations are time-based (`port_now_ms`) and run inside the normal frame
loop.

Focused posters keep their artwork untouched: the halo is drawn as a glass
ring around the card (pulsing smoothly from `ui_focus_pulse`, which rises and
falls instead of snapping back), never as a translucent wash over the image.

Controller prompts use a separate baked 4×4 icon atlas: blue Cross, red Circle,
pink Square and green Triangle keycaps, plus L/R keycaps, long labelled
SELECT/START ovals and d-pad art.  The atlas is drawn in its own colours rather
than tinted by the footer text.  The footer is 24 px tall; SELECT/START are
drawn at 24 px and the other prompts at 18 px.

## Credential storage

`base/secret.c` owns the only credentials the app persists: the account
password and the Jellyfin access token. `settings.txt` is now preferences only.

```
settings.txt.secrets
  "PFSC" | version 1 | flags | reserved        (8 bytes, used as AEAD data)
  nonce[24] | mac[16] | ciphertext              (XChaCha20-Poly1305)
  plaintext: password \0 token \0
```

- Key: `BLAKE2b_keyed(hardware id, "aglantha credential key v1")`, 32 bytes.
  The port exposes the identity via `port_hw_id`; the PSP implementation reads
  the WLAN MAC with `sceWlanGetEtherAddr` (loading the network modules if they
  are not up yet), the host port uses a fixed id that tests can override.
- Nonce: 24 random bytes per write from `port_random_bytes`; every save rewrites
  the whole file atomically, so nonces never repeat for a given key.
- The 8-byte header is authenticated as associated data, and the Poly1305 tag
  rejects edits and files sealed on another console (`PF_E_AUTH`).
- Storage errors do not fail the settings save: the app logs the problem, keeps
  the session in RAM, and simply asks for the password next boot.
- `settings_load` migrates a `password=`/`token=` pair found in an older
  `settings.txt` into the sealed file and rewrites the text file without them.
- `settings.txt.report.secrets` uses the same container for the optional GitHub
  report token; `report.txt` is only the first-run import source and is deleted
  after sealing.

Threat model, stated plainly: this stops a Memory Stick being read in a PC or
copied between consoles from revealing the password, and detects tampering. It
does not protect against someone running code on the console that owns the
key, and the MAC is readable by any homebrew.

## List view

List rows keep fixed columns so metadata lines up: year, certificate, runtime
and community score are right-aligned against anchors that are recomputed from
the current UI scale (`text_width` of the widest sample), with the watched tick
and favourite star in their own slots at the far right. The title is clipped
before the year column's left edge, and an episode/season subtitle follows the
title when it fits. A selected title that does not fit scrolls left after a
short pause (`title_at`, 36 px/s) inside a clip box, so it never runs under the
metadata; other rows are ellipsized.

## Detail pages

Movies, episodes, series and seasons share `PAGE_DETAIL` but not one layout:

- **Series**: a compact hero (poster, title, meta, one-line overview), Play
  Next (Resume Next MM:SS when the next-up episode has a saved position),
  Watched and Favourite, then a horizontal row of season posters with
  names. Down moves from the buttons to the row, Left/Right scroll it, Cross
  opens the season. Playing a partly watched item opens the resume popup with
  Resume from MM:SS and Start over. Play Next asks `api_play_next`, which
  returns the series next-up episode and falls back to the first episode in
  index order.
- **Season**: the same hero, Play Next (first unwatched episode in the season)
  with the same Resume Next label and popup, Watched and Favourite, then the
  episode list: `S1E3`, title, saved progress
  and a watched tick, five rows visible and scrolled by the D-pad. Cross opens
  the episode page.
- **Movie / episode**: the original layout; Resume MM:SS (or Play) opens the
  same resume popup, with Watched, Favourite and optional audio/subtitle rows.

## Playback seam

`NW_JOB_PLAYBACK` resolves a stream before the player page draws: PlaybackInfo
with the PSP device profile, then a transcode URL and play session. The worker
fetches the HLS playlist and fMP4 segments, the muxer builds PSMF decode
windows, and `port_video.h` hands them to the Media Engine thread; audio takes a
separate AAC ring. `jelly/avclock.c` owns the master clock and the
present/seek policy; the PSP port only supplies `port_now_ms()` and the decoded
frames. `docs/PLAYBACK.md` covers the fMP4/PSMF details. PlaybackInfo
also carries the media source's audio and subtitle tracks, which the player OSD
uses without reloading the detail page.

## Player OSD

The player owns the screen. Triangle/Start/Select opens the PSP-style glass
control panel over the film: a Subtitles/Video & audio function row, a
back/play/forward transport row, a selected-action caption and the bottom
status strip with title, play/pause and chapter pills, `current / total`, the
buffered seek rail with chapter notches. While playing it hides after four
seconds of inactivity; pausing, seeking and an open panel keep it visible.
When the control panel is up, Left/Right move focus within the current row and
Up/Down switch between the transport row and the Subtitles/Video row. When it
is down, Left/Right seek 10 seconds and Up/Down drive volume; L/R always seek
30 seconds. The two outer transport buttons are
chapter-aware: they jump to the previous/next chapter (`|◀` / `▶|`) when one
exists in that direction and fall back to −30/+30 seconds otherwise.
The control panel, status strip, panels, skip chip, volume pill, autoplay card,
seek preview and finished/interrupted cards use translucent glass chrome. They
shrink with the UI size; the glass pictograms, battery and link-lost badge keep
their pixel size so they stay legible over the picture.

While seeking, the status strip and trickplay preview stay on screen with a
Seeking pill instead of the control-panel grid. The skip chip shows while a
Skip Intro/Credits segment is active and the OSD is closed.

Subtitles opens a panel over the running film. Text tracks are fetched as cues
and switched live; Off and another text track do not reload the stream. Size
and delay are stored per language; position, outline and background are global,
and all apply live. Server burn-in and bitmap tracks need a restart because the
subtitles are part of the video.

Video & audio stages stream quality (the transcode bitrate), audio track,
RAM/SD buffering and cache size. Pending changes are applied when the panel is
closed; Square discards them. The restart stores the displayed position and
pause state, asks PlaybackInfo again and resumes at the same point. Button press
repeat applies live.
Up/Down and the console volume keys share one volume control: at the top of the
console scale each press adds 3 dB of digital gain (up to +18 dB) and drops the
console back to 29/30, so the next press is visible. The Settings → Playback
**Volume boost** row is the manual pre-amp; the player has no separate boost
row. Playback info shows stream mode, resolution, bitrate, buffer-ahead, audio
and subtitle mode, FPS/frame count and Wi-Fi/VPN state. Square toggles text
subtitles directly; when the active track is server burn-in it performs the
restart instead.

Seasons and episodes are fetched as child lists with
`SortBy=ParentIndexNumber,IndexNumber` (`API_SORT_INDEX`) so they keep Jellyfin's
order rather than the library sort, and are not affected by the library filter.
`PF_SEASON_ITEMS` and `PF_EPISODE_ITEMS` bound the two buffers; a very long
season shows the first 64 episodes.

`a->detail` and `a->list` are shared one-deep caches, so a view that asks for a
different item drops the old data first (`app_load_detail` compares the page id,
`app_open_library` clears the grid) and the page shows its loading panel until
the matching response arrives. `app_pop` reloads the page it returns to
(Home, Library, Search or Detail) without moving its selection; a detail page
whose item is no longer the loaded one (show -> season -> back) also drops its
zone/description focus and re-requests the matching child list. **L + R**
calls the same refresh path on the current browsing page. Selecting the
description unfocuses the action buttons, and Circle clears that focus (or
closes the popup) before it leaves the page.

Square/Triangle act on the focused item: an episode in the season list, a
season in the show's row, otherwise the page's own item. The Watched button
(Circle row action) still marks the whole show/season, and the local rows
mirror Jellyfin's cascade so they update immediately.

Every detail page can select its description with Up from the action row.
Cross opens a full-height popup (the whole `PF_OVERVIEW_MAX` text) with Up/Down
scrolling via `text_draw_wrapped_from`/`text_wrap_count`; Circle closes it and
then clears the focus before leaving the page.

## Status bar

`ui_header` is 24 px tall and draws the page title on the left and optional
context on the right (library range, server name); both, and the VPN chip label,
sit on the same computed baseline. The app sets `ui_status_vpn` once per frame
from the worker stats, cached by the two-second network poll: a 32×24 chip with
a green dot when the tunnel is up, amber when enabled but not connected, red on
error, and nothing when the VPN is off. The chip's width is reserved from the
right-hand text and from the title ellipsis budget.

## Data flow

```
input -> app pages -> request ids -> lane queues (API / image / stream / control
                         |             / public)
                         |                 |
                         |          Jellyfin HTTP / JPEG / pack / GitHub
                         |                 |
                         +<--- bounded results + image events
texture upload <- ready image slots (128×256 poster, 512×256 backdrop)
```

The UI keeps 27 poster texture slots and one backdrop slot, enough to fill any
of the Default 6×2, Small 8×2 or Extra small 9×3 grids without reloading. Each
slot has a cache key
(`imageId:tag:kind`). A slot is requested once; a failed slot cools down for
15 s before retrying, so a slow/unsupported image cannot flood the worker
queue. The worker also fails image jobs immediately when its queue is full,
which releases the UI slot.

The System tab has Default/Small/Extra small UI sizes. Text is drawn from the
same bitmap atlas at 1/1, 4/5 or 2/3 scale (with linear filtering when reduced);
layout metrics shrink with it:

| | Default | Small | Extra small |
| --- | --- | --- | --- |
| Text scale | 1.0 | 0.8 | 0.67 |
| Settings rows | 24 px | 19 px | 17 px |
| Library grid | 6×2 | 8×2 | 9×3 (8×3 with titles) |
| Library list (one per row) | 8 rows | 10 rows | 11 rows |
| Home rail cards | 76×104 | 64×96 | 52×78 |

The Library tab also has a **Library titles** switch. When on (default), each
library poster gets a one-line ellipsized title underneath and the grid reserves
space for it (Extra small switches from 9×3 to 8×3); off restores the compact
poster-only grid.

**Library view** switches between Grid and a one-row-per-item List. List rows
show a small poster, the title, and a right-aligned subtitle or metadata line
(year/rating/runtime/score), with watched/favourite marks and a progress bar.
The visible size follows the UI size (8/9/10 rows).

Both views scroll through a 96-item window. Moving past the top or bottom
visible row moves the viewport by one row and starts a 120 ms pixel slide;
holding the d-pad accumulates the slide so motion stays continuous. Before the
viewport reaches the window edge, the worker fetches another 96-item slice that
still covers the visible items. A slice is only accepted if it covers the
current viewport, so a fetch never makes the list jump. First and last items
simply stop the viewport.

List mode always animates. Grid mode slides at Default and Small; Extra small
already uses 24–27 of the 27 poster textures, so it snaps by one row instead of
needing a whole extra row of textures. It still scrolls continuously, just
without the 120 ms tween.

All modes use the 27 poster slots. Home-rail titles wrap to two lines before
clipping, and the detail action buttons/track popups shrink their heights and
widths with the selected size so the scaled text stays centred and grouped.

Jellyfin is asked for images at the on-device size (`maxWidth/maxHeight`,
128×192 posters and 480×256 backdrops), so originals are never downloaded.
They are decoded, scaled to exactly that size and stored as 16-bit RGB565
(48 KB per poster, 240 KB per backdrop); no original-resolution copy is kept.
On the PSP, GU_PSM_5650 stores BGR565, handled by `port_image_rgb565`.

Decoded thumbnails and backdrops live in `cache/posters.pak`, a single
append-only file keyed by a 64-bit hash of id + tag + kind with CRC checking
and compaction. The index holds up to 11264 entries (a 512 MB pack of posters)
and the cache setting selects 4–512 MB (default 32 MB), so browsing a large
library does not re-download unchanged artwork. **Settings → System → Preload
posters** pages through every library and fills the pack in small batches, so
browsing stays responsive while it runs. The texture slots are only the display
window into that store.

## Memory

The PSP build caps the user heap at 6 MB (`PSP_HEAP_SIZE_KB(6144)`) and sizes the
decode window from whatever is free. The 2 MB Media Engine decoder block is
reserved from the user partition before the playback window is allocated, so a
fragmented or tightly aligned later layout cannot block video open. `make psp`
fails when the ELF's static footprint exceeds `PSP_STATIC_BUDGET_KB` (9600 KiB).
Measured on a PSP-3000 (6.61, ARK-5):

| Point | Value |
|---|---|
| free after boot | 11.7 MB (largest block 11.7 MB) |
| heap after boot | 719 KB |
| free after browsing | 10.9 MB |
| free after a film played | 8.2–8.4 MB |
| heap peak while playing | 5.5 MB |
| decode window | 2.5 MB when free RAM is under 13 MB |
| framebuffers | 2 × 512×272×565 = 557 KB VRAM |

`docs/VALIDATION.md` records the run notes. The app logs free/largest block and
heap peak at boot and exit when logging is on. Frame stats stay in memory for
the diagnostics page, so an idle app does not write to the card.

## Search

`PAGE_SEARCH` is a browsing page with its own bounded buffer: 16 items per
server page, grouped for display into Movies, Shows, Episodes, Collections and
Videos. The worker uses one `NW_JOB_SEARCH` request against
`/Users/{userId}/Items` with `Recursive=true`; an optional `ParentId` scopes it
to the library the screen was opened from, which preserves per-library search.
Results carry `UserData` and image tags, so rows draw posters and watched
marks without follow-up calls. L/R replace the window with the next
`StartIndex`; the old window stays on screen until the new one arrives. Recent
queries are five fixed slots in `settings.txt`. The screen uses the same fixed
arrays and request-id rules as the library list; it never allocates.

## Startup and Wi-Fi

A cold boot starts with APCTL disconnected. When the PSP reports a last
connected profile (`sceUtilityGetNetParamLatestID`), the app does not send the
first Jellyfin request immediately: it enters `net_waiting`, shows the reconnect
screen and samples APCTL every 250 ms (`NET_WAIT_POLL_MS`), starting
`port_net_ensure()` on the first frame to connect that profile. When the link
comes up it clears the wait and retries the current page. After 15 seconds, or
immediately when the WLAN switch is off, the screen adds the instructions and
the X (Wi-Fi dialog), Square (retry) and Select (Settings) actions.

With no last PSP profile the app opens the PSP network selection dialog on
startup; the firmware records the chosen network, so the next boot connects it
directly without the app saving a profile in settings. A browse request
that fails while the link is down keeps the page's loader instead of showing a
server error; "Cannot reach Jellyfin" is reserved for a reachable link with a
wrong or down server. During normal running, a connection state stuck in a
transitional APCTL state for 15 seconds, or a stream that keeps failing for
10 seconds while APCTL still reports `GOT_IP`, forces an APCTL reset so the
normal reconnect path can run.

## Navigation and state

A fixed page stack owns navigation. Each page has bounded lists (`HomeData` 4×16
items with per-library slices for Recently added, `ListData` 96, one `ItemDetail`,
`PF_SEASON_ITEMS` 24 and `PF_EPISODE_ITEMS` 64 for the detail lists). Results
carry request ids; stale results
are discarded. Session events update the token and preferences on the UI thread.
Settings are saved atomically at most every 500 ms and on exit.

## WireGuard and lwIP

`vpn/` contains a multi-peer WireGuard engine implemented from the public
WireGuard protocol:

- `wg_crypto.c` — BLAKE2s HKDF/MAC, X25519, ChaCha20-Poly1305,
  XChaCha20-Poly1305 (cookies), base64 and entropy
- `wg_config.c` — full `.conf` parser: multiple peers, multiple interface
  addresses, DNS, MTU, ListenPort, AllowedIPs and the wg-quick options that are
  meaningless on a PSP
- `wg.c` — Noise IKpsk2 handshake, cookie replies/MAC2, 2048-bit replay window,
  previous/current keypairs, transport padding, per-peer timers, keepalive,
  roaming, ingress AllowedIPs filtering and statistics
- `vpn_net.c` — lwIP netif, DNS, raw TCP client, link reset and the `pf_net`
  transport

The VPN screens live in `page/page_vpn.c`: status, peers, traffic and config.

On startup the app asks the PSP for the last connected profile with
`sceUtilityGetNetParamLatestID` and connects that APCTL slot instead of opening
the network-selection dialog. When the dialog is used, the active connection
can still be matched back to its slot with `sceUtilityGetNetParam` (profile
name, then SSID) for reconnecting after a cancelled dialog.

`sceUtilityNetconfInitStart` fails while APCTL is connected, so the Network
entries ask before opening it and drop the link first. The slot that was
connected is remembered, and if the dialog closes without a new connection the
app reconnects that slot, so cancelling the dialog leaves the console online.

The handshake is rate-limited and jittered. A rekey keeps the previous key
until the session expiry time rather than destroying a working tunnel. The
engine is single-owner: the worker services lwIP and UDP, and the UI receives a
lock-protected snapshot. A request waits only a short time for the tunnel; the
worker continues the handshake in the background and the UI can retry when the
tunnel comes up.

The lwIP netif is an IP (not Ethernet) interface with MTU from the config. lwIP
uses a larger TCP window and pbuf pool for Jellyfin streaming. The PSP UDP
socket requests larger receive/send buffers and is kept for the tunnel's
lifetime, like the official clients; an APCTL generation counter resets it when
the Wi-Fi link changes. The handshake timestamp is the TAI64N wall clock, like
the official clients. The highest timestamp sent is persisted in `vpn.ts` and
seeds the next tunnel, so a toggle or restart stays ahead even when the clock is
wrong. A PSP RTC reset to 2000 is refused until the clock is set (or
the server peer is recreated). Builds before this change stored a ceiling in
`vpn.state.a`/`vpn.state.b`; those files are removed on startup.

The PSP still has no hardware CSPRNG and no user-mode system-wide VPN. The
private key and PSK live in clear text in `wireguard.conf`; use a dedicated
peer and revoke it if the card is lost. Outer IPv6 endpoints are unavailable
because `sceNetInet` has no `AF_INET6`; the current lwIP build routes IPv4 only.

## Device profile

`jelly/playback.c` builds the PSP device profile (H.264 baseline, 480×272,
AAC stereo 44.1 kHz, HLS fMP4), the playback-info/report/active-encoding URLs
and the transcode URL. `jelly/parse.c` parses the same `MediaStreams` array for
both the detail page and PlaybackInfo, so the player OSD can list tracks from
the authoritative media source.
