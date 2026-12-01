# Maintainability and correctness audit

Status: complete, 2026-12-02
Scope: all hand-written C in `base/ io/ jelly/ model/ view/ page/ app/ vpn/ port/ shell/`,
the build system, tests, tools and CI. Vendored `third_party/` and generated
data (`view/icon_data.c`, `view/font*_data.*`) were excluded from the review.

This document records **findings only**. The proposed target architecture and
the execution plan are in [`MAINTAINABILITY-PLAN.md`](MAINTAINABILITY-PLAN.md).
Nothing in this audit changes code; it is a report.

## How the audit was done

Six independent passes over the tree, one per area plus a cross-cutting
duplicate-helper search:

| Area | Files | Result |
|---|---|---|
| `base/` + `io/` | 10 modules, ~2,450 lines | 28 findings |
| `app/` + `model/` | `app.c` 2,678, `worker.c` 2,556, model modules | 31 findings |
| `view/` + `page/` | ~7,000 lines | 26 findings |
| `jelly/` + `vpn/` | media, API, WireGuard, lwIP glue | 26 findings |
| `port/` + `shell/` + build/tests/CI | 3,753 port lines, 67-TU build | 18 findings |
| Cross-cutting | 537 static functions fingerprinted | 40 exact + ~220 near-duplicate groups |

Compile audit: 46 first-party `.c` files with
`-std=c99 -pedantic -Wconversion -Wsign-conversion -Wshadow -Wcast-align
-Wstrict-prototypes -Wvla -Wdouble-promotion` → **0 errors, 48 warnings**
(`io/http.c` 10, `view/widget.c` 7, `port/host_port.c` 6, rest ≤ 2 each).
The default build (`-Wall -Wextra`) is clean; the strict set is what CI should
adopt.

**Confidence.** Every P1 marked ✔ was re-read in the source during
consolidation. Other findings cite `path:line` evidence; each fix should begin
with a failing test that reproduces it.

Measured baseline:

| Metric | Value |
|---|---|
| Hand-written C (excl. third-party/generated) | 30,207 lines, 392 files incl. headers |
| Largest units | `port/psp_port.c` 2,639 · `app/app.c` 2,678 · `model/worker.c` 2,556 · `port/host_port.c` 1,114 · `page/page_player.c` 1,302 |
| `App` | 153 fields; static `g_app` = 2,294,304 B BSS |
| Poster/backdrop pixel banks inside `App` | 2,031,616 B (88.5% of `App`) |
| Direct `a->` field accesses in `page/` | 722 |
| Port seam | 119 functions, 21 with no core call site |
| Tests | 26 groups, 2,550 checks, 909 `CHECK*` sites |
| CI coverage of PR/push | **none** (only a scheduled release job) |

---

## 1. Critical defects (P1)

These are bugs, not style issues. They are ordered by severity to the user.

### 1.1 ✔ Heap overflow converting CP1251 subtitles to UTF-8
`jelly/subtitle.c:315-331` allocates `len * 2 + 1` bytes and then encodes each
byte through `cp1251_hi`. Several CP1251 bytes map above U+07FF (e.g. `0x82` →
U+201A), which `utf8_encode` writes as **3** bytes. A 100 KB body of `0x82`
writes 300 KB into a 200 KB allocation. Subtitle text comes from the network
(`model/worker.c:1058`), so this is remote memory corruption, not a theoretical
one. Fix: allocate `len * 3 + 1` (the true worst case for this table) or use a
bounds-checked growable buffer; add a test over `0x80..0xFF`.

### 1.2 ✔ MP4 `trun` data offset can wrap and point outside the buffer
`jelly/mp4.c:318-344`: `data_offset` is a signed 32-bit value from the
fragment. A negative value becomes a huge `size_t`; `data_pos + size > len`
then wraps on both 64-bit and 32-bit hosts and passes. The resulting
`buf + data_pos` is handed to `sample_has_idr()` and then the decoder. A
malformed segment can read arbitrary memory. `pf_mp4_parse_fragment()` has no
host test today. Fix: reject negative offsets, do the bounds check in
`uint64_t`/`int64_t`, reject `size > INT_MAX`, add negative/overflow tests and a
small fuzz target.

### 1.3 ✔ DNS callback writes into a returned stack frame
`vpn/vpn_net.c:229-257` passes `&wait` (a local `DnsWait`) to
`dns_gethostbyname()`. On timeout it returns with the lwIP request still
pending; the later callback (`:218-227`) writes through the dangling pointer.
On a slow or hostile network this is stack corruption during VPN connect. Fix:
keep the wait object alive (persistent slot + generation counter) until lwIP
either completes or cancels the request.

### 1.4 ✔ `pf_log_ring` writes one byte past the caller's buffer
`base/log.c:147-152`: when the ring is at least `cap` bytes, `cap` is left
unchanged and `out[cap] = 0` executes. `char buf[4096]; pf_log_ring(buf, sizeof
buf);` writes `buf[4096]`. The only current caller passes `sizeof - 1`
(`page/page_diag.c:80`), which hides it. Fix: reserve the terminator
(`copy = PF_MINV(cap - 1, g_ring_len)`), add a canary test.

### 1.5 ✔ Arena alignment is relative to the buffer, so `PfJson` can be misaligned
`base/arena.c:22-29` aligns `used` in ring coordinates, not the absolute
address. `PfJson` contains a `double`, and `jelly/api.c:15` backs the arena
with `static uint8_t g_arena_mem[...]`, for which C99 guarantees only 1-byte
alignment. On x86 this is silent; on the PSP's MIPS core an 8-byte access
through a misaligned pointer is undefined and may fault or trap. Same pattern
in the tests (`tests/test_base.inc:649`). Fix: align `(uintptr_t)base + used`,
or require `uint64_t` backing storage and assert the contract; test with a
deliberately misaligned backing buffer.

### 1.6 ✔ `SubtitleStreamIndex` is read one byte early
`jelly/api.c:628-632`: `"SubtitleStreamIndex="` is 20 characters, so the value
starts at `p + 20`; the code uses `p + 19`, which points at `'='` and
`atoi()` yields 0. Every PlaybackInfo response whose transcode URL contains
that parameter overwrites the requested subtitle index with 0, so watch
reports name the wrong track (or name track 0 when subtitles are off). The
adjacent audio line uses `p + 17`, which is correct. Fix with a shared
`pf_url_get_int()` instead of `strstr` + `atoi`.

### 1.7 ✔ Failed poster slots never retry, contradicting the documented cooldown
`app/app.c:1515-1560`: `find_image_slot()` returns a slot whose state is `3`
(failed); the `idx >= 0` branch immediately returns `-1` without consulting
`retry_at`. The retry branch is only reached while scanning for a *different*
key. A poster that failed because the worker queue was full
(`model/worker.c:414-418`) therefore stays blank for the life of the page, and
under queue pressure an entire grid can blank. `docs/ARCHITECTURE.md:216-222`
promises a 15-second retry. Fix: check `retry_at` before the early return and
re-enqueue; unit-test the slot state machine.

### 1.8 ✔ Editing the server URL destroys the saved account
`app/app.c:2029-2045`: entering `http://server:8096` builds a fresh
`PfConnConfig` with `pf_conn_defaults()`, parses into it, then assigns the whole
struct to `a->cfg.conn`. Defaults clear user, password, device name and server
name (`base/config.c:7-12`). The next settings save persists the empty password
over the sealed one (`model/settings.c:219-221`), silently logging the user out
and destroying the stored credential. Fix: parse into a copy of the current
config and copy back only host/port/TLS/base-path fields.

### 1.9 ✔ Leaving the player can start playback in the background
`app/app.c:990-1032` (`app_stop_video`) resets video/subtitle/report state but
**not** `playback_req`, `playback_state`, `playback`,
`video_restart_pending/paused/osd`. The result handler at `:1785-1813` accepts
any PlaybackInfo event whose request id still matches and starts a stream. If
the user leaves while PlaybackInfo is in flight — including the session-expiry
path at `:544-546` — video and audio can start with no player page and no way
to stop them. Restart flags from an abandoned item can also leak into the next
one. Fix: one `app_player_reset()` that clears every playback field and bumps a
generation/request counter; call it on pop, go-connect and shutdown; require the
current page to still be `PAGE_PLAYER` before accepting a result.

### 1.10 Subtitle payload is reused while the UI thread parses it
`model/worker.c:1020-1036` publishes `w->subtext` by pointer, `:1045-1070`
reuses one buffer per fetch, and `app/app.c:1828-1850` parses that pointer
after dropping the lock. A second queued subtitle job can overwrite the text
mid-parse. Fix: parse in the worker and hand over an owned `PfSubtitle`, or
double-buffer and copy under the lock before parsing.

### 1.11 Shutdown and cancel flags are not atomics; `stop` is not even volatile
`model/worker.c:75` declares `int stop`, written under the lock at `:2340-2346`
and read unlocked at `:1179`, `:1228`, `:1566`. `cache_seek_req` and
`stream_abort` use `volatile` but inconsistent locking; `browse_paused` is
written unlocked (`:866`). The compiler may hoist the `stop` read, the worker
can miss shutdown until the 8-second join expires, and the binary can exit with
the poster index unflushed. Fix: one cancellation struct with atomic
stop/abort/seek fields (or a documented single-lock protocol) behind a small
`base/atomic` wrapper.

### 1.12 Suspend report snapshot is unsynchronized
`app/app.c:812-819` writes `suspend_report` on the UI thread; `:826-838` reads
it, mutates `report_active/started` and increments `report_seq` from the PSP
power-callback thread. A suspend during an update can send a torn or duplicated
stop report with the wrong position, and `nw_wait_reports(1200)` blocks the
callback for up to 1.2 s. Fix: seqlock/mutex around the snapshot and a
non-blocking handoff to the worker.

### 1.13 Mark results ignore their request id
`app/app.c:1711-1712` drains mark events without checking `me.req`;
`:1631-1651` applies any event by item id and shows a toast. `mark_req`,
`mark_id` and `mark_favorite` are stored at `:475-477` and never read. A late
mark can update the wrong page and show a misleading toast after navigation.
Fix: match `me.req`, or track a small pending-mark set; otherwise delete the
dead fields.

### 1.14 Settings writes happen on the UI thread and rewrite secrets every time
`docs/ARCHITECTURE.md:26-28` promises the UI thread never blocks on files, but
`app/app.c:2655-2660` saves every 500 ms while dirty, on the UI thread.
`model/settings.c:169-235` rewrites `settings.txt` and then re-seals the secrets
file on every save, including saves triggered only by a UI-scale change. On the
Memory Stick this is a multi-frame stall plus needless crypto. Fix: save on the
worker from a snapshot, debounce to idle/exit, and track `secrets_dirty`
separately.

### 1.15 Dead PSMF muxer carries armed memory bugs
`jelly/psmf.c` contains two latent overflows (`ep[0x800]` overflowable at
`ep_count >= 507`; `ep_first[-1]` when the keyframe AU is larger than
`0xFFFF`) and a 27 MHz SCR `int` that overflows after ~79 s of media in one
window. Production does not build `psmf.c` (`psp/Makefile:21`) and the only
callers are tests, so this is dead code carrying armed bugs. See §6.5.

---

## 2. Correctness and safety (P2)

### 2.1 Memory and bounds

| Finding | Evidence | Fix |
|---|---|---|
| HTTP body not NUL-terminated when it exactly fills `cap`; prefix mode sets `body_len = cap` | `io/http.c:509-514,547` vs contract `io/http.h:19-22` | reserve one byte or document and audit callers; test exact-fit |
| `pf_url_add` returns `PF_OK` on truncation; all 47 call sites ignore it | `base/util.c:240-242` | bounded builder, return `PF_E_MEM`, propagate |
| `pf_prefs_save` silently drops entries after ~20 KB while returning `PF_OK`; load reads only 16 KB | `base/prefs.c:108-128` | derive size from limits or return an error; round-trip test |
| Password field is 160 B but sealed password max is 128 B; 129–159 chars truncate silently | `base/config.h:15`, `base/secret.h:10`, `base/secret.c:57,69` | one constant, reject overlong input |
| `pf_mem_*` stats are racy and aligned frees never subtract from `current_bytes` | `base/mem.c:6,20-24,44-50` | atomics + correct accounting |
| `pf_strlcpy` path fits in ellipsis can split a UTF-8 sequence | `view/text.c:271-288` | run the fit path through the codepoint loop |
| `item_meta_line` accumulates `snprintf` results without `n < cap` guard | `model/item.c:72-84` | guard the accumulation |
| `base/config.c` does not reset port before parsing a new URL; IPv6 loses brackets when formatting | `base/config.c:27-89` | parse into a temp, re-bracket IPv6 |
| HTTP request line/headers truncated silently at 4096 B | `io/http.c:323-344` | string builder + error |
| HTTP 307/308 redirect loses method and body; relative `Location` is not resolved | `io/http.c:443-449` | resolve against current URL; preserve method for 307/308 |
| Close-delimited HTTP body treats timeout as success | `io/http.c:248,525-527` | only `n == 0` means EOF |
| `javascript`/JSON escaping not applied to IDs or tokens; token can inject headers | `jelly/api.c:19-37,206-226`, `jelly/playback.c:111-147` | shared escaper, sanitize token |
| Server-controlled IDs used as raw path segments | `jelly/parse.c:55-59`, `jelly/api.c:480-545` | percent-encode path segments |
| Base64 decoder uses signed `int acc` and unmasked shifts (UB) | `vpn/wg_crypto.c:214-236` | `uint32_t` accumulator, mask after emit |
| `pf_json_int` casts `double` to `long long` with no range check (`1e999` is UB) | `base/json.c:338-353` | check `isfinite` and clamp |
| JSON number parser accepts `-`, `+1`, `01`, truncates >63 digits | `base/json.c:154-177` | validate grammar and length |
| `wm` cookie replies are accepted without MAC2 verification | `vpn/wg.c:673-680` | verify over first 48 bytes with the cookie |
| Handshake temporaries and `g_cfg` (private key, PSKs) are not wiped | `vpn/wg_crypto.c:30-78`, `vpn/wg.c:488-583`, `vpn/vpn_net.c:48` | wipe after use, wipe on stop |
| WireGuard config BOM `memmove` can read/write out of bounds; 16 KB load cap drops data silently | `vpn/wg_config.c:335-337,495` | explicit `line_len >= 3`, report truncation |
| `playback_cache` writes a raw C struct as its on-disk header | `jelly/playback_cache.c:9-14,46-63` | explicit LE fields with magic/version, or no header |
| `wg.c` reads `get32le(msg + 4)` before the `len < 28` check | `vpn/wg.c:836-841` | move the read after the check |

### 2.2 Concurrency

- Non-atomic worker flags: see §1.11.
- VPN rate samples (`worker.c:198-204`) and `vpn_state`/`vpn_error`
  (`:2128-2148`) are written without the lock that `nw_get_stats()` uses.
- `port_fs_write_file_atomic` is atomic on the host but **not on the PSP**: it
  deletes the destination when rename fails (`psp_port.c:796-819`). A power cut
  in that window loses `settings.txt` / the sealed secrets.
- Image/error result rings drop the oldest event when full
  (`worker.c:787-805`), and UI slots only leave loading on an event
  (`app.c:1613-1628`): a dropped event leaves a poster slot loading forever.
  The list result slot is shared by library/seasons/episodes
  (`worker.c:111-113,945-949`), so overlapping requests can overwrite each
  other.
- `port_tex_upload` copies pixels on the host but aliases the caller's pointer
  on the PSP (`host_port.c:641-660` vs `psp_port.c:349-363`): a lifetime bug
  invisible in host tests.
- `port_net_state` is always "connected" on the host (`host_port.c:275`), so
  offline/retry paths are never exercised by the host suite.

### 2.3 Logic

- Seasons are requested with `PF_SORT_NAME` while episodes use
  `API_SORT_INDEX` (`app.c:421-444`), producing `Season 1, Season 10, Season 2`.
  `jelly/api.h:30-32` says child lists should keep Jellyfin's index order.
- A live subtitle-swap failure enqueues a second stream job
  (`app.c:591-600`); if the current film later stops, the queued job can
  restart the old URL at the old position.
- `app_player_toggle_subtitles` passes the "no tracks" sentinel `-2` to
  `app_player_pick_sub` (`app.c:1356-1379`); Square on a file with no
  subtitles stages a restart.
- Out-of-range stored settings (`find_int_index` returns 0) make the Settings
  slider show `-2000 ms` after the player set `+1300 ms`, then jump on the first
  keypress (`page_settings.c:229-235,361-365,683-699`,
  `page_player.c:760-768`). Subtitle delay is a continuous 100 ms step in one
  place and a 9-entry table in the other.
- The audio ring has no failure state (`audiostream.c:81-83`), so an
  interrupted audio stream looks like a normal end; video has `failed`.
- `app_push` returns the current page when the 8-page stack is full
  (`app.c:101-112`), and callers then overwrite that page's fields.
- Marking watched updates resume position on detail but not on home rails
  (`app.c:494-535`), leaving stale progress bars.
- Three device-id generators exist with two formats
  (`settings.c:44-50`, `api.c:146-148`, `worker.c:402-405`); the fallback
  changes Jellyfin's device identity and abandons the old session.
- The VPN page prints the handshake count as both `Handshakes` and `retries`
  (`page_vpn.c:329-332`).
- Shell demo drawing does not clamp video height (`main_psp.c:176,253`); a 4:3
  clip overflows the 272 px screen.
- `.otf` fonts keep their extension in the label (`page_settings.c:242-278`).
- `ui_scrollbar` is given focus, not scroll, on the VPN peer list and can
  position the thumb below the track (`page_vpn.c:292-293`,
  `widget.c:415-419`).
- Nested `port_clip` replaces instead of intersecting, so a sliding library row
  can paint over the header (`page_library.c:421-423,568`).

---

## 3. Performance findings

Ordered by expected effect on a 222 MHz PSP. None of these block correctness.

| # | Finding | Evidence | Proposed |
|---|---|---|---|
| P1 | `text_ellipsize` is quadratic: it re-measures the prefix for every copied codepoint | `view/text.c:280` | accumulate advance instead; ~800 glyph lookups per 40-char title today |
| P2 | Settings fetches full `NwStats` (~2 KB, 2 locks) once per visible row per frame | `page_settings.c:405-407,982-987` | one snapshot per frame, only for VPN rows |
| P3 | Subtitle rendering lays out the same text ~10× per frame (8 outline passes + fill) | `page_player.c:958-993` | lay out once into 4 line records, draw passes from it |
| P4 | One `port_rect` per gradient row; a screen costs ~150–300 GU submissions | `widget.c:66-73,38-42`, `psp_port.c:318-345` | batched `port_rects()` / vertex-colour gradient quad |
| P5 | Player clears and redraws the whole background, then covers it with black | `app.c:2605-2608`, `page_player.c:1002` | `owns_screen` page flag |
| P6 | CRC32 is bit-at-a-time over every 49 KB poster | `base/util.c:273-284`, `poster_cache.c:214,357` | 256-entry table (1 KB rodata) |
| P7 | Poster pack rewrites its full index (196,640 B) after **every** thumbnail | `worker.c:1993-2001`, `poster_cache.c:77-90` | idle/shutdown flush, or a journal |
| P8 | JSON numbers parse through `strtod` (soft-float on PSP) | `base/json.c:154-178` | integer fast path |
| P9 | JSON list iteration is O(n²): `pf_json_count`/`pf_json_at` walk the list in the loop | `jelly/parse.c:170,184,223` | iterate `kids.first/next`, cache count |
| P10 | `vpn_refresh_stats()` locks/copies/compares on **every outgoing packet** | `vpn/vpn_net.c:133-145` | atomic counters; publish on a timer |
| P11 | Image fit does a 64-bit division per pixel | `jelly/image.c:46-55` | precompute an x-map (or 16.16) |
| P12 | Every frame reserves ~157 KB of UI stack for `HomeData`/`ListData`/`ItemDetail`, then copies results twice | `app.c:1727-1730`, `worker.c:2370-2398` | `nw_take_*_into()` direct handoff |
| P13 | Player events drained with four separate lock acquisitions; 27² string comparisons per frame while browsing | `app.c:1711-1714,1515-1521` | one poll call, use `ev->slot` |
| P14 | Font cache eviction rebuilds the whole hash on every new glyph; atlas is not trimmed on UI-size change | `view/font.c:102-122,416-427` | clock-hand/direct-mapped cache + trim |
| P15 | `pf_logf` can hold the log mutex across a file write, on any thread including the UI | `base/log.c:84-139` | append in RAM under lock; worker owns flush |

---

## 4. Structural findings

### 4.1 `base/` is not a pure library
`base/log.c`, `base/prefs.c`, `base/secret.c` call `port_*`; `base/config.c`
includes `port/port.h` without using it; `port/port.h` includes `base/base.h`.
The "portable core" therefore cannot be reused or fully host-tested without the
platform seam. `base/base.h` also pulls `<stdio.h>` and `<string.h>` into every
translation unit.

`io/net.c` includes `vpn/vpn.h`, which pulls the whole WireGuard header chain
just to call four `vpn_tcp_*` functions. `io/http.h` includes `base/config.h`
(and through it `prefs.h`) only to name a pointer parameter.

### 4.2 The two god files
`app/app.c` (2,678 lines, ~91 functions) mixes navigation, session, catalog,
playback, OSD, images, dialogs, networking, lifecycle, input and the frame loop.
Page dispatch is duplicated in **six** switches (`app.c:87-97,2366-2375,
2380-2390,2394-2404,2455-2465,2612-2622`), and `app_poll_worker` alone is 269
lines mixing 11 result types. `docs/DEVELOPMENT.md` already warns contributors
to edit three places to add a page.

`model/worker.c` (2,556 lines, ~72 functions) contains queueing, auth, catalog
jobs, the entire playback pipeline, image decode, poster pack, watch reports,
VPN lifecycle and the result API. `job_stream` is **566 lines**
(`worker.c:1366-1931`) with ~30 locals and is effectively untestable without a
real network and timing model.

`App` is a 153-field, 2.29 MB aggregate mutated by 722 direct `a->` accesses
from pages; 289 of them are `a->cfg`. `Page` is a union-by-convention whose
fields are shared by unrelated pages, and `App.list_state`/`list_req`/
`detail_state`/`detail_req` are dead duplicates of `Page.load`/`req`.

### 4.3 Duplication
Fingerprinting found **40 exact** duplicate function groups and ~220
structurally near pairs. The material ones:

| Family | Copies | Lines | Proposed home |
|---|---|---|---|
| Video/audio sample rings | `videostream.c` + `audiostream.c` | ~90 | `jelly/sample_ring.h` |
| Settings defaults/load/save key lists | 3 × ~35 keys | ~60 | descriptor table in `model/settings.c` |
| VPN stats DTOs (`NwVpnPeer`/`NwStats` vs `WgPeerStats`/`WgStats`) | 2 + manual copy loop | ~70 | embed `WgStats` |
| Session fields (token/user/server/device) across settings/api/worker/app | 4 structs + 5 copy sites | ~25 | `base/session.h` |
| `int` option tables + `find_int_index`/`cycle_index` | settings + player | ~50 | `model/settings` + `base/util` |
| Track selection/labels/persistence | 4 files | ~50 | `TrackSet` in `model/item.c` |
| Item type/collection ↔ string maps | 4 files | ~40 | one table in `model/item.c` |
| Endian readers/writers | 4 files + `base.h` | ~25 | `base/bytes.h` |
| UTF-8 decode/encode/validate | 4 divergent copies | ~35 | `base/utf8.h` |
| Path basename | 2 | ~5 | `pf_path_basename` |
| Image slot/key/LRU | app poster + backdrop + cache key | ~25 | one helper + `poster_cache_key` |
| `app_update_item` fan-out | 7 loops | ~25 | `item_apply_mark()` |
| Selected-row style / action button / modal frame | 5 / 2 / 6 | ~65 | `view/widget` |
| HLS `#EXTINF` parser | 4 | ~35 | `pf_extinf_ms()` |
| API fetch wrappers / home sections | 3 / 4 | ~50 | one internal helper |
| Detail page hero/actions | 3 near-copies | ~50 | parameterised helpers |
| Worker request/take/post bodies | 10 / 11 / 4 | ~165 | small macros/helpers |
| Shell key-name map | 2 exact | ~14 | `shell/input_map.h` |
| Connection field labels/values | 3 divergent | ~25 | one field table |

These copies have already diverged into real bugs: season sort order, subtitle
delay value jumps, audio ring failure, OSK UTF-8 decoding, `.otf` labels, VPN
retry label, three device ids, mark-watched progress on home rails, and shell
letterbox clamping. The full roadmap is in the plan document.

### 4.4 UI layer
- Eight hand-rolled viewport/focus/scroll implementations (~750 lines), each
  with a slightly different clamp order and anchoring rule.
- UI-scale branching is copy-pasted 58 times (~200 lines of one-line
  `ui_size` ternaries). Several metrics never scale, so Extra small renders
  22 px episode rows around 12 px text and the Connect page ignores the setting.
- `ui_check` was added for the toggle family and is never called; Settings grew
  its own pill/toggle. Four button variants, two tab bars, six modal frames.
- Poster/backdrop UVs include the zero padding (`widget.c:289`,
  `page_detail.c:590`), producing a 1 px dark seam on the bottom/right edge.
- `ui_status_vpn` documents states 0/1/2 but implements 3 = error;
  `ui_button` has a dead `(void)enabled`; `ui_fill` takes an unused `Theme *`.

### 4.5 Dead code and API surface
- `jelly/psmf.c/h` and `pf_mp4_write_classic()` have no production caller.
  `docs/PLAYBACK.md:13-14` still describes PSMF as the pipeline.
- Test-only: `pf_hls_media`, `pf_hls_segment_at`, `pf_hls_cursor_*`,
  `pf_active_encoding_path`, `wg_handshake`.
- Unused externally: `pf_strlen`, `pf_format_clock`, `pf_conn_base_url`,
  `pf_conn_has_host`, `pf_prefs_changed`, `pf_log_dropped`, `pf_net_is_vpn`,
  `pf_mem_realloc`, `pf_mem_reset_stats`, `pf_arena_used`, `ui_fill`,
  `ui_badge`, `ui_check`, `ui_key_hint`,
  `page_home_section_count/items`, `page_library_apply_sort`.
- Port seam: 21 of 119 functions have no core call site (12 unused anywhere,
  3 port-internal, 6 shell/test-only). `port_log_write` is a no-op in **both**
  ports; `port_logging_available` always returns 1; `base/log.c` bypasses the
  seam and writes through `port_fs_*`.
- `port.h:261` closes the include guard and then declares
  `port_mem_alloc_large`/`port_mem_free_large` outside it.
- `port_jpeg_shutdown` is defined and called but declared in no header.
- Dead fields: `App.mark_req/mark_id/mark_favorite`, `frame_start_us`,
  `video_pos_ms`; `NetWorker.conn`, `psmf_len`, `NetJob.report`;
  `app_settings_changed()` is declared with no definition.

---

## 5. Build, tests and CI

### 5.1 No pull-request CI
`.github/workflows/daily-release.yml` runs on a schedule only, builds the PSP
zip but never runs `make test`, and tags/publishes unconditionally once the
build succeeds. A failing test or a C99 regression can be released daily.

### 5.2 Host build is stale-prone and serial
`Makefile:78-82` lists only `.c`/`.inc` as prerequisites: editing any header
does not rebuild `build/aglantha-tests` or `build/aglantha-sim`. Each target
compiles all ~67 translation units in one command, so `make -j` cannot
parallelize compilation. The PSP Makefile already uses `-MMD -MP`; the host
build does not.

Two hand-maintained source lists (root `Makefile:39-61` and
`psp/Makefile:21-47`) share **63 of 67** entries; adding a core file means
editing both, and forgetting one is a link error on exactly one target. PSP
objects are written next to sources (`psp/Makefile:49`), which is why `.o`,
`.d` and `EBOOT.PBP` litter the tree (ignored, but confusing).

### 5.3 Flags
Default `-O2 -g` with `-Wall -Wextra` is clean, but no strict/sanitizer/analyzer
target exists. The PSP build suppresses `-Wformat-truncation`, which hides
`snprintf` truncation on a platform where paths are short and fixed. No
`-ffunction-sections -fdata-sections` + `--gc-sections`, no optional LTO.

### 5.4 Tests are not hermetic
- `test_integration` auto-loads `.jellyfin`/`run/jellyfin.txt` if present, so in
  a checkout with a real server config, `make test` contacts a LAN server.
- Fixed paths (`build/test-data`, `build/test-app`, `system("rm -rf")`) collide
  between concurrent runs.
- The fake server is started with fixed sleeps; busy CI can time out.
- Untested: port seam contracts (fs error paths, rmw/mkdir semantics, time
  wrap, sema/thread timeout, UDP timeout, DNS failure, net-state transitions),
  `page_diag`, `page_vpn`, `view/widget`, `view/icons`, `vpn_net`, MP4/PSMF
  malformed input, oversized/truncated subtitles and JSON, and stale-result
  handling.

### 5.5 Release pipeline
`pspdev/pspdev:latest` is mutable, `apk add` runs at build time, and the push
URL embeds the token (`https://x-access-token:$TOKEN@...`), which can leak into
logs. `git add -A` can stage unrelated changes.

---

## 6. Documentation drift

| Document claim | Reality |
|---|---|
| `ARCHITECTURE.md:216-222` — failed posters retry after 15 s | retry is unreachable for the same key (§1.7) |
| `ARCHITECTURE.md:270` — poster cache does LRU compaction | `compact()` reclaims dead space but never evicts a live entry; when the pack is full of live data, `put()` simply fails (`poster_cache.c:368-374`). `used` is tracked but not used for eviction. |
| `ARCHITECTURE.md:26-28` — UI never blocks on files | settings are written on the UI thread (§1.14); `pf_logf` can write under a mutex on the UI thread |
| `ARCHITECTURE.md:298-301` — stale results are discarded | mark results are not request-checked (§1.13) |
| `ARCHITECTURE.md:5-7` — portable core is C99 | core uses GNU `__attribute__((aligned))`, POSIX `<strings.h>`/`strcasecmp`, `__sync_*`, and `volatile` as a concurrency primitive |
| `PLAYBACK.md:13-14` — PSMF muxer is the pipeline | production sends raw AVC samples through `PfVideoStream`; `psmf.c` is test-only |
| `VALIDATION.md:49` — "no compiler errors or warnings" | true for the default flags; 48 warnings under the strict set |
| `README.md:34` — 2,550 checks, 0 failures | plausible, but not gated in CI and not hermetic |

There is no `.clang-format`, no analyzer config and no secret scan. The
untracked `wireguard.conf` at the repo root contains 43-character (32-byte)
key fields, i.e. it looks like real key material; `.jellyfin` points at a
non-loopback host. Both are correctly git-ignored, so this is a leak risk
(`git add -f`, backups, screen sharing), not a committed secret.

---

## 7. What is already good, and should be preserved

- **Layering intent and the `port` seam.** 32 core files depend on one seam;
  no PSP header leaks outside `port/psp_*.c` and `shell/main_psp.c`.
- **Fixed memory, no per-frame allocation.** The 27 poster slots, 8-page stack,
  96-item windows and 6 MB heap cap are a sound PSP design. `test_app.inc`
  asserts zero steady-state allocation.
- **Hand-written JSON + arena.** Small, bounded, already tested for escapes,
  surrogates, depth and exhaustion. No third-party JSON dependency is a
  feature here.
- **Credential container design.** `PFSC` header, XChaCha20-Poly1305,
  per-write nonce, hardware-derived key, authenticated header, atomic rewrite,
  and a documented threat model. Keep the on-disk format.
- **Crypto delegation.** X25519, ChaCha20-Poly1305, BLAKE2b verify/wipe come
  from Monocypher; only BLAKE2s/HKDF is hand-written because Monocypher does
  not expose it.
- **`view/widget`, `view/text`, `theme`, `icons`** already form a real shared
  UI library used by all eight pages.
- **`model/item.c`, `poster_cache.c`, `settings.c`** are cohesive units; they
  should be extended rather than split.
- **One worker thread, one mutex, one in-flight catalogue request.** A thread
  pool or lock-free queue would add PSP risk for no benefit.
- **The end-to-end tests** (fake Jellyfin, scripted simulator) are unusually
  good for a homebrew project and should remain the integration layer while
  pure helpers gain unit tests.
