# Aglantha — Missing Jellyfin Features Checklist

Comparison baseline: official Jellyfin clients (Web, Android, Android TV, Swiftfin)
plus the Jellyfin server API. Features already in Aglantha are not listed.

**How to use:** tick the parent checkbox of anything you want built. Tick
individual variants only when you want part of a feature. Add notes inline.

**Legend**
- Effort: `S` ≈ days, `M` ≈ 1–2 weeks, `L` ≈ several weeks, `XL` ≈ a project on its own
- Value on a PSP: `High` / `Med` / `Low`
- `(partial)` = something exists but does not cover the official behaviour

**Status markers** (one per parent feature; variants inherit the parent's status)
- `[X]` = selected for implementation
- `☐` = selected, not implemented yet
- `🚧` = implementation in progress / PR open
- `✅` = implemented and merged
- `⛔` = selected but blocked (add a note)

**Implementation PRs** (one subsystem per PR)

| PR | Branch | Scope | Status |
|---|---|---|---|
| Music | `feature/music` | MUS-1 … MUS-10 | ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41)) |
| Playback | `feature/playback` | PLY-1 … PLY-5, PLY-11 … PLY-14, PLY-16, PLY-19, PLY-20 | ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42)) |
| Global search | `feature/global-search` | DIS-1 | ✅ ([#40](https://github.com/gyenchev/aglantha/pull/40)) |
| Bandwidth test | `feature/bandwidth-test` | ACC-13 | ✅ ([#38](https://github.com/gyenchev/aglantha/pull/38)) |
| Software update | `feature/self-update` | UI-7 | ✅ ([#45](https://github.com/gyenchev/aglantha/pull/45)) |
| UI tools | `feature/ui-tools` | UI-15 | ❌ closed, not merged ([#39](https://github.com/gyenchev/aglantha/pull/39)) |

**Excluded as not feasible on a PSP** (see the bottom of this file for why):
IPv6, 4K/HDR/HEVC/VP9/AV1 direct play, 5.1/AC3/DTS passthrough, Chromecast/DLNA,
OS-level picture-in-picture, screen reader/TTS, custom CSS, client-side bitmap
subtitle decoding (PGS/VobSub/DVBSub), Arabic/Indic/Thai shaping and bidi, and
video playback inside PPSSPP.

---

## 1. Music and audio

- [X] **MUS-1 Music library browsing** — Artist → album → track pages for `music` libraries. `L`, High — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
  - [X] Artist grid and artist detail (albums, top tracks)
  - [X] Album grid, album detail with disc/track numbers
  - [X] Track list with duration, play count, favourite
  - [X] Album/artist primary and backdrop artwork
- [X] **MUS-2 Audio-only playback** — Play tracks without a video stream. `M`, High — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41)) (MP3 path; other codecs via server MP3 transcode)
  - [X] MP3/AAC direct play where the server allows it
  - [X] Server transcode fallback for FLAC/Opus/other codecs
  - [X] Now-playing bar on every page
  - [X] Next/previous track, pause, seek
- [X] **MUS-3 Audio queue and shuffle** — Queue tracks/albums/playlists. `M`, High — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
  - [X] Play album / play artist / play all
  - [X] Shuffle all, repeat one, repeat all
  - [X] Reorder queue and remove items
- [X] **MUS-4 Server playlists** — Real Jellyfin playlists. `M`, High — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
  - [X] List playlists and open a playlist
  - [X] Create playlist, rename, delete
  - [X] Add/remove current item to a playlist
  - [X] Playlist artwork
- [X] **MUS-5 Instant mix / radio** — Jellyfin's `/Items/{id}/InstantMix`. `S`, Med — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
- [X] **MUS-6 Lyrics** — Fetch and display timed or plain lyrics. `M`, Low — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
- [X] **MUS-7 Background audio** — Keep playing while browsing or with the screen off. `L`, Med — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41)) (browsing background only; screen-off impossible)
- [X] **MUS-8 Audiobooks and podcasts** — Audio libraries with resume and chapters. `L`, Med — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41)) (book/podcast libraries + resume; podcast specifics pending)
- [X] **MUS-9 Theme music** — Play an item's theme song on detail pages. `M`, Low — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41))
- [X] **MUS-10 Gapless / crossfade playback** — Avoid silence between tracks. `L`, Low — ✅ ([#41](https://github.com/gyenchev/aglantha/pull/41)) (gapless queue start; no crossfade)

## 2. Other media types

- [ ] **MED-1 Photos** — Browse `photos` libraries. `M`, Med
  - [ ] Photo grid and full-screen viewer
  - [ ] Zoom/pan and next/previous
  - [ ] Slideshow with interval
- [ ] **MED-2 Comics** — Read CBZ/CBR comic libraries. `M`, Med
  - [ ] Page-by-page viewer with fit modes
  - [ ] Reading progress and resume
- [ ] **MED-3 Books / EPUB** — Read `books` libraries. `L`, Low
  - [ ] EPUB text renderer and pagination
  - [ ] Reading position sync
  - [ ] PDF fallback (rasterise pages via server or decode locally)
- [ ] **MED-4 Trailers** — Local and remote trailers from the detail page. `S`, Med
- [ ] **MED-5 Extras / featurettes** — Show `SpecialFeature` items on movie pages. `S`, Med
- [ ] **MED-6 Folder view** — Browse `Folder`/`CollectionFolder` trees. `S`, Med
- [ ] **MED-7 Box set contents** — Open a BoxSet and list its movies/series. `S`, High
- [ ] **MED-8 Playlist items** — Open a playlist library and play its entries. `S`, High
- [ ] **MED-9 Live TV — channels and guide** — `M`, Med
  - [ ] Channel list and current programme
  - [ ] EPG timeline/grid with now/next
  - [ ] Tune a channel through the existing transcode path
- [ ] **MED-10 Live TV — DVR** — `L`, Low
  - [ ] Recordings list and playback
  - [ ] Record now / record series
  - [ ] Timers and series rules
  - [ ] Scheduled recordings status
- [ ] **MED-11 Internet radio** — Audio-only Live TV/radio streams. `S`, Low

## 3. Playback and player

- [X] **PLY-1 Autoplay next episode** — Wire up the existing dead `autoplay_next` setting. `S`, High — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
  - [X] Auto-start the next episode at the end
  - [X] "Next episode in N" countdown overlay with cancel
- [X] **PLY-2 Skip intro** — Use Jellyfin `MediaSegments` to offer a Skip Intro button. `M`, High — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-3 Skip credits** — Same for end credits; optionally jump to next episode. `M`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-4 Chapters** — Parse the already-requested `Chapters` field. `S`, High — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
  - [X] Chapter list in the OSD
  - [X] Chapter markers on the seek rail
  - [X] Previous/next chapter buttons
- [X] **PLY-5 Trickplay thumbnails** — Show preview images while seeking. `L`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42)) (PSP previews need small trickplay tiles)
  - [X] Fetch trickplay tiles from the server
  - [X] Decode/resize one preview per seek step
  - [X] Cache trickplay tiles on the Memory Stick
- [ ] **PLY-6 Playback speed** — Removed: the PSP decoder has no rate control, so there is no speed setting or UI row.
- [ ] **PLY-7 A-B repeat** — Set and clear an A-B loop. `S`, Low
- [ ] **PLY-8 Aspect / zoom / fit modes** — Fit, fill, stretch, 4:3, 16:9, zoom. `S`, Med
- [ ] **PLY-9 Audio delay** — Positive/negative delay for out-of-sync audio. `S`, Low
- [ ] **PLY-10 Subtitle search and download** — Jellyfin remote subtitle search. `M`, Med
  - [ ] Search by item/language
  - [ ] Download and attach a subtitle
  - [ ] Upload a local subtitle file (from Memory Stick)
- [X] **PLY-11 Per-track subtitle settings** — Remember delay/size per language or track. `S`, Low — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-12 Richer ASS styling** — Read more than colours from the SRT/ASS conversion. `M`, Low — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-13 Resume prompt** — "Resume from MM:SS / Start over" for every item type. `S`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-14 Better error recovery** — Auto-retry a failed segment/request before showing an error. `S`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [ ] **PLY-15 Sleep timer** — Stop playback after a chosen time. `S`, Low
- [X] **PLY-16 Playback info sheet** — Full media source, stream, and transcode details. `S`, Low — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [ ] **PLY-17 Quality presets** — Named presets (Data saver / Balanced / Best) on top of the bitrate slider. `S`, Low
- [ ] **PLY-18 Resolution/fps caps** — Offer 368×208 and 480×272, plus fps caps. `S`, Low
- [X] **PLY-19 Direct-play improvements** — Try direct play for more H.264/AAC MP4 variants. `M`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))
- [X] **PLY-20 Adaptive bitrate** — Lower quality automatically when the link stalls. `L`, Med — ✅ ([#42](https://github.com/gyenchev/aglantha/pull/42))

## 4. Discovery and library navigation

- [X] **DIS-1 Global search** — Search all libraries, not just the open one. `M`, High — ✅ ([#40](https://github.com/gyenchev/aglantha/pull/40))
  - [X] Search results grouped by type
  - [X] Recent searches
  - [X] Search from Home and from any page
- [ ] **DIS-2 Genres** — Genre list and genre-filtered results. `S`, High
- [ ] **DIS-3 People** — Cast/crew list and person detail pages. `M`, Med
  - [ ] Person photo, biography, filmography
  - [ ] Tap a cast member from an item
- [ ] **DIS-4 Studios** — Studio list and studio-filtered results. `S`, Low
- [ ] **DIS-5 Years** — Browse by release year. `S`, Low
- [ ] **DIS-6 Similar items** — "More like this" rail on detail pages. `S`, Med
- [ ] **DIS-7 Recommendations** — Jellyfin recommendation/movie recommendations rails. `M`, Low
- [ ] **DIS-8 Favourites page** — Global favourites list. `S`, High
- [ ] **DIS-9 Watched page** — Global watched history. `S`, Med
- [ ] **DIS-10 Resumable page** — Global continue-watching list with pagination. `S`, Med
- [ ] **DIS-11 Collections page** — Global box-set/collection browser. `S`, Med
- [ ] **DIS-12 Playlists page** — Global playlist browser. `S`, High (with MUS-4)
- [ ] **DIS-13 Sort options** — Add Date Added, Premiere Date, Runtime, Play Count, Random, Critic Rating. `S`, High
- [ ] **DIS-14 Filter options** — Add played, resumable, genre, year, rating, official rating. `M`, Med
- [ ] **DIS-15 Alpha picker** — Jump-to-letter strip in big libraries. `S`, Med
- [ ] **DIS-16 Multi-select / batch actions** — Mark watched, favourite, add to playlist, delete. `M`, Low
- [ ] **DIS-17 Play all / shuffle all** — On seasons, collections, playlists, filtered lists. `S`, High
- [ ] **DIS-18 User ratings** — Like/dislike in addition to favourite. `S`, Med
- [ ] **DIS-19 Played history per item** — Last played date and play count on detail. `S`, Low
- [ ] **DIS-20 Home customization** — Reorder/hide rails, add extra rails. `M`, Med
- [ ] **DIS-21 Recently played rail** — Separate from Continue Watching. `S`, Low
- [ ] **DIS-22 Full Next Up list** — Paginated page instead of the 16-item rail. `S`, Med
- [ ] **DIS-23 Missing/unaired episodes** — Show gaps and upcoming episodes in a season. `M`, Low
- [ ] **DIS-24 Specials / Season 0** — First-class handling of specials. `S`, Low
- [ ] **DIS-25 Episode air dates** — Show premiere date on episode rows/details. `S`, Low
- [ ] **DIS-26 Media info sheet** — Container, codecs, bitrate, HDR, tracks, subtitles. `S`, Med
- [ ] **DIS-27 Cast/crew on detail** — Horizontal cast row on movie/series pages. `S`, Med
- [ ] **DIS-28 Richer detail metadata** — Tagline, studios, genres, external links, premiere. `S`, Med
- [ ] **DIS-29 More artwork types** — Logo, thumb, banner, disc art, chapter images. `M`, Low
- [ ] **DIS-30 Cast photos** — Person images in cast rows. `S`, Low

## 5. Accounts, connection, and server

- [ ] **ACC-1 HTTPS/TLS** — Currently rejected outright. Requires mbedTLS or similar on PSP. `XL`, High
  - [ ] TLS transport under the HTTP client
  - [ ] Certificate validation and a clear error for bad certs
  - [ ] Optional "allow self-signed" setting
- [ ] **ACC-2 Quick Connect** — Sign in with a code from another client. `M`, High
  - [ ] Request a code and display it
  - [ ] Poll for approval
  - [ ] Fall back to username/password
- [ ] **ACC-3 Multiple users** — Switch Jellyfin users without re-entering the server. `M`, High
  - [ ] User picker at startup and from Settings
  - [ ] Per-user settings and resume state
  - [ ] Store multiple sealed tokens
- [ ] **ACC-4 Multiple servers** — Save and switch between servers. `M`, Med
  - [ ] Server list with names and addresses
  - [ ] Per-server credentials and cache
- [ ] **ACC-5 Server discovery** — Find Jellyfin servers on the LAN. `M`, Med
  - [ ] UDP broadcast probe
  - [ ] Manual fallback and saved results
- [ ] **ACC-6 Proxy support** — HTTP proxy for the app's traffic. `S`, Low
- [ ] **ACC-7 API key / token-only login** — Paste a token instead of a password. `S`, Low
- [ ] **ACC-8 Parental controls** — PIN lock, user selection, content-rating filter. `M`, Med
- [ ] **ACC-9 Session and device management** — List and revoke sessions. `M`, Low
- [ ] **ACC-10 Logout / switch account** — Clean sign-out without wiping preferences. `S`, Med
- [ ] **ACC-11 Server status page** — Public info, version, health, active sessions. `S`, Low
- [ ] **ACC-12 Connection profiles** — LAN/WAN/VPN presets with different bitrates. `M`, Low
- [X] **ACC-13 Bandwidth test** — Measure the link and suggest a bitrate. `S`, Low — ✅ ([#38](https://github.com/gyenchev/aglantha/pull/38))

## 6. Downloads and offline

- [ ] **OFF-1 Download an item** — Save a movie/episode to the Memory Stick. `L`, High
  - [ ] Original or transcoded quality choice
  - [ ] Download subtitles and artwork with the media
  - [ ] Resume a partial download
- [ ] **OFF-2 Download queue** — Queue, pause, cancel, retry. `M`, High
  - [ ] Progress and speed in the UI
  - [ ] Background downloads while browsing
- [ ] **OFF-3 Offline library** — Browse and play downloaded items without a server. `M`, High
- [ ] **OFF-4 State sync** — Push watched position/marks when the server returns. `M`, Med
- [ ] **OFF-5 Storage management** — Per-item size, free space, eviction policy. `S`, Med
- [ ] **OFF-6 Download series/season** — Bulk download with per-episode selection. `M`, Med
- [ ] **OFF-7 Offline subtitles** — Local subtitle selection for downloads. `S`, Med

## 7. Sync, remote control, and second screen

- [ ] **SYN-1 SyncPlay** — Watch together with synced playback. `XL`, Med
  - [ ] WebSocket client and session handshake
  - [ ] Time sync, play/pause/seek propagation
  - [ ] Group create/join/leave UI
  - [ ] Queue display and "next" voting
- [ ] **SYN-2 Remote control** — Control another Jellyfin session. `L`, Med
  - [ ] List controllable sessions
  - [ ] Send play/pause/seek/stop commands
  - [ ] Pick media to play on the target
- [ ] **SYN-3 Now Playing UI** — See and manage other sessions. `M`, Low
- [ ] **SYN-4 Session transfer** — Move playback from one device to another at the same position. `M`, Low

## 8. Client, platform, and UX

- [ ] **UI-1 Localization** — Translate the UI; currently English strings only. `L`, High
  - [ ] String catalog and runtime language switch
  - [ ] At least one non-English translation
  - [ ] Date/time/number formatting per locale
- [ ] **UI-2 Accessibility theme** — Higher contrast and larger text option. `S`, Med
- [ ] **UI-3 Configurable home layout** — Reorder sections, choose rails. `M`, Med (overlaps DIS-20)
- [ ] **UI-4 Screensaver / backdrop slideshow** — Idle screen with artwork and clock. `M`, Low
- [ ] **UI-5 Clock/date overlay** — Optional in the header or player OSD. `S`, Low
- [ ] **UI-6 In-app notifications** — Toasts for server events, downloads, errors (partly exists). `S`, Low
- [X] **UI-7 Auto-update** — Check GitHub releases and install a new EBOOT from the app. `L`, Low — ✅ ([#45](https://github.com/gyenchev/aglantha/pull/45))
  - [X] Latest stable release, notes and a scrollable version list
  - [X] Download the release's `EBOOT.PBP` over HTTPS with progress
  - [X] Staged self-commit: launch the staged build, then swap the EBOOT
  - [X] Automatic rollback to the old EBOOT if the staged launch never commits
- [ ] **UI-8 Crash reporting** — Optional log upload/export after a crash. `M`, Low
- [ ] **UI-9 Multiple settings profiles** — Per-user or per-server UI settings. `M`, Low
- [ ] **UI-10 Performance mode** — Disable animations/blur for slow cards. `S`, Low
- [ ] **UI-11 Button remapping** — Reassign common actions. `M`, Low
- [ ] **UI-12 Sleep timer** — App-wide timer. `S`, Low (overlaps PLY-15)
- [ ] **UI-13 Parental/app lock** — PIN required to open the app or a profile. `S`, Low
- [ ] **UI-14 Guest mode** — Browse-only or restricted mode. `M`, Low
- [X] **UI-15 Diagnostics export** — Save a support bundle to the Memory Stick. `S`, Low — ❌ closed, not merged ([#39](https://github.com/gyenchev/aglantha/pull/39))

## 9. Administration

- [ ] **ADM-1 Library scan** — Trigger a scan and show progress. `S`, Low
- [ ] **ADM-2 Metadata refresh** — Refresh metadata for an item. `S`, Low
- [ ] **ADM-3 Metadata edit** — Edit title, overview, dates, ratings. `M`, Low
- [ ] **ADM-4 Image editing** — Pick/upload primary, backdrop, logo. `M`, Low
- [ ] **ADM-5 User management** — Add, edit, delete users and permissions. `L`, Low
- [ ] **ADM-6 Device management** — View and remove devices. `M`, Low
- [ ] **ADM-7 Server settings** — Read/edit common server settings. `L`, Low
- [ ] **ADM-8 Logs viewer** — Browse server logs. `M`, Low
- [ ] **ADM-9 Plugins** — List, install, enable/disable plugins. `L`, Low
- [ ] **ADM-10 Scheduled tasks** — View and run tasks. `M`, Low
- [ ] **ADM-11 Activity dashboard** — Now playing, recent activity. `M`, Low
- [ ] **ADM-12 Delete/rename media** — With confirmation. `M`, Low
- [ ] **ADM-13 Active transcodes** — Show and stop server transcodes. `S`, Low

---

## Excluded as not feasible on a PSP

These are intentionally left out of the checklist. They are either hardware
limits or require a subsystem the PSP cannot provide in a user-mode EBOOT.

- **IPv6** — `sceNetInet` has no `AF_INET6`; the lwIP build is IPv4-only, and
  outer IPv6 for WireGuard is impossible.
- **4K, HDR, HEVC/VP9/AV1 direct play** — the Media Engine decodes H.264 only;
  the server must transcode, and the screen is 480×272.
- **5.1/AC3/EAC3/DTS passthrough** — the PSP audio hardware is stereo.
- **Chromecast / DLNA output** — the console cannot act as a cast sender.
- **OS-level picture-in-picture** — there is no window manager.
- **Screen reader / TTS** — no accessible OS layer to hook into.
- **Custom CSS** — a web-client feature with no equivalent here.
- **Client-side PGS/VobSub/DVBSub decoding** — bitmap subtitle formats stay on
  the server burn-in path; a PGS decoder is not practical here.
- **Arabic/Indic/Thai shaping and bidi** — the text renderer has no shaping
  engine; server burn-in remains the fallback.
- **Video playback in PPSSPP** — PPSSPP does not implement the Media Engine
  path; this is an emulator limitation, not a client feature.

---

## Known limitations and follow-ups

Collected from the merged implementation PRs. Tick an item to mark it for a fix;
add a note if the scope or priority changes. The diagnostics half of #39
(UI-15) is intentionally excluded from this list for now.

### ACC-13 Bandwidth test ([#38](https://github.com/gyenchev/aglantha/pull/38))

- [ ] **BW-1 — Conservative high-speed readings.** Three samples over fresh TCP
  connections include connect/setup time, so very fast links read slightly low.
  The 65 % suggestion keeps headroom.
- [ ] **BW-2 — Fallback needs a playable item.** Without
  `/Playback/BitrateTest`, the bounded `/Items/{id}/Download` fallback needs a
  movie or episode. A server with neither the endpoint nor a playable item only
  gets the clear error message.
- [ ] **BW-3 — No cancel when playback starts.** A queued or running test is not
  cancelled if playback begins; it finishes quickly, but the player could cancel
  it.
- [ ] **BW-4 — VPN label is inferred.** “Direct” vs “via VPN” comes from
  WireGuard being enabled and the existing fail-closed tunnel path, not from an
  independent route probe.
- [ ] **BW-5 — No hardware/PPSSPP run.** The PSP build was verified, but the
  test has not been run on a real console or PPSSPP.

### DIS-1 Global search ([#40](https://github.com/gyenchev/aglantha/pull/40))

- [ ] **SEARCH-1 — Grouping is client-side across pages.** Groups are built
  within each 16-item server page; a page boundary can split a group. Server-side
  grouping needs one request per type or an aggregate endpoint.
- [ ] **SEARCH-2 — No search filters.** `SearchTerm` is title/substring
  matching; the screen has no year, genre or library filter yet.
- [ ] **SEARCH-3 — Recent searches are capped and shared.** Five entries, shared
  between global and per-library search, and Square clears the whole list; there
  is no per-entry removal.
- [ ] **SEARCH-4 — Start is now global search.** App-wide `Start` opens search;
  Home refresh moved to Square. Documented, but a control change to revisit if it
  surprises users.
- [ ] **SEARCH-5 — OSK screenshots use the host seam.** The PSP uses the system
  keyboard; the host simulator is driven by `AGLANTHA_OSK_TEXT` (`osk <text>`),
  so the screenshots are not a hardware keyboard test.

### MUS-1 … MUS-10 Music ([#41](https://github.com/gyenchev/aglantha/pull/41))

- [ ] **MUSIC-1 — `sceMp3` needs hardware validation.** The PSP audio path
  compiles and the host clock exercises the queue, but it has not run on a real
  PSP.
- [ ] **MUSIC-2 — 6 MB audio buffer.** Long audiobooks need a windowed or
  streaming fetch; the current buffer is a fixed 6 MB.
- [ ] **MUSIC-3 — No crossfade; gapless is queue-level.** “Gapless” means the
  next track starts automatically, not a sample-accurate decode overlap.
- [ ] **MUSIC-4 — Podcast-specific gaps.** Feed dates, cross-client played-state
  quirks, variable speed, and skip intro/outro remain follow-ups.
- [ ] **MUSIC-5 — No screen-off audio.** A user-mode EBOOT cannot turn the screen
  off; playback continues only while the app is open and browsing.
- [ ] **MUSIC-6 — MP3-only audio path.** AAC, FLAC and Opus rely on the server
  transcoding to MP3.
- [ ] **MUSIC-7 — No music-specific bitrate setting.** Quality is whatever the
  server chooses for its MP3 transcode.

### PLY-1 … PLY-20 Playback ([#42](https://github.com/gyenchev/aglantha/pull/42))

- [ ] **PLAY-1 — No playback speed control.** `sceMpeg` decodes at the stream’s
  PTS pace and `sceAudio` runs in real time. The speed setting and its video
  panel row were removed rather than keeping a control that could not work.
- [ ] **PLAY-2 — Trickplay needs small tiles.** PSP `port_jpeg_decode` accepts
  at most 512×384. Jellyfin’s default 10×10 tile grid at 320 px is larger, so
  previews work on the host simulator and on servers configured with small tiles
  but quietly fail on a default server.
- [ ] **PLAY-3 — Direct play is limited.** Only mp4/m4v/mov with H.264 + AAC
  attempts direct play; everything else uses the transcode profile.
- [ ] **PLAY-4 — Adaptive bitrate is one step.** One quality step down after a
  six-second stall, at most three steps per playback. This is not full ABR.
- [ ] **PLAY-5 — Autoplay ordering is basic.** Autoplay crosses seasons through
  the series episode list; it does not skip a whole missing season or honour
  per-user “next up” ordering.
- [ ] **PLAY-6 — No skip chip without MediaSegments.** Servers without
  `/MediaSegments` (older than 10.10) show no Skip Intro/Credits chip; a 404 is
  treated as “none”.
- [ ] **PLAY-7 — No multi-hour soak.** The new countdown and trickplay paths have
  not had a long hardware run.
- [ ] **PLAY-8 — Player screenshots use the host mock.** The simulator has no
  Media Engine, so the previews use `--mock-player`; the overlays are the
  production drawing code, but the frame behind them is black.

### UI-7 Software update ([#45](https://github.com/gyenchev/aglantha/pull/45))

- [ ] **UPD-1 — TLS-only trust for v1.** GitHub over HTTPS plus asset-size and
  PBP-magic checks; there is no Ed25519/signed manifest. A future custom HTTP
  feed needs signed manifests first.
- [ ] **UPD-2 — GitHub's 60/hour unauthenticated limit.** The API can reject a
  check with 403/429; the page shows GitHub's message and a retry.
- [ ] **UPD-3 — Stable releases and package limits.** Drafts and prereleases
  are hidden; older stable versions are selectable. The full
  `aglantha-psp.zip` is preferred and its fonts/extra files are applied;
  ZIP64/encrypted archives and methods other than stored/deflate are rejected.
- [ ] **UPD-4 — CFW with `SystemCtrlForUser`.** ARK-4/5, PRO or LME is required
  for the staged launch; the EBOOT links `-lpspsystemctrl_user`.
- [ ] **UPD-5 — No boot-counter rollback after commit.** A post-commit startup
  crash needs `EBOOT.PBP.bak` and a file manager or card reader.
- [ ] **UPD-6 — Hardware run pending.** The list, streaming download and commit
  are host-tested, but the PSP loadexec and the FAT rename/swap still need a
  real-console test.

### Cross-cutting

- [ ] **X-1 — TLS trust is a curated root set.** HTTPS works with public CAs
  (GitHub); self-signed/private-CA servers are rejected, and certificate expiry
  is ignored when the PSP clock is unset. The self-update relies on TLS in v1;
  a signed feed is a follow-up (see UPD-1).
- [ ] **X-2 — Media Engine playback needs hardware.** PPSSPP cannot validate the
  video or audio paths.
- [ ] **X-3 — No long-run soak.** The new music, search and bandwidth paths have
  not had a multi-hour test on a real console.

---

## Selection summary

Fill this in after ticking features:

- Chosen feature IDs:
- Notes / ordering:
- Anything missing from this list:
