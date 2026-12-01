# Maintainability plan

Companion to [`MAINTAINABILITY-AUDIT.md`](MAINTAINABILITY-AUDIT.md), which
records the findings and evidence. This document is the proposed end state and
the order of work. It is deliberately incremental: every batch compiles, passes
the existing suite, and can ship on its own.

Guiding rules, unchanged from `docs/DEVELOPMENT.md`:

- no PSP headers outside `port/psp_*.c` and `shell/main_psp.c`;
- no per-frame heap allocation; fixed arrays and bounded queues;
- no lock held across sockets or files; the worker owns I/O;
- fixed memory model stays; no dynamic containers are introduced;
- behaviour changes come with a test that fails before the fix.

---

## 1. Target layout

```
base/      pure, no port dependency (except the store/ split below)
  result.h        PfResult + pf_result_str          (moved from base.h)
  str.h/.c        pf_strlcpy/lcat/trim, PfStr builder, pf_line_next
  fmt.h/.c        size/rate/age/ticks/clock formatting
  bytes.h/.c      LE/BE 16/32/64, 24-bit, hex, CRC32 table
  url.h/.c        encode/decode, add/get, path segment, resolve
  time.h/.c       elapsed/deadline helpers, ISO-8601, EXTINF, hms
  utf8.h/.c       validate/encode/next
  b64.h/.c        base64 encode/decode
  json.h/.c       DOM + arena (existing) + escaping/writer + iterator
  mem.h/.c        allocators + stats
  arena.h/.c      aligned arena
  jsonw.h/.c      bounded JSON writer (new)
  kv.h/.c         key=value line cursor (new)
  config.h/.c     connection parsing (pure part)
  prefs_core.h/.c preferences parse/serialize (pure part)
  secret_codec.*  seal/open (crypto part), no fs
  session.h       PfSessionInfo (new)

store/     port-backed persistence (new, thin)
  log.c           log ring + flush policy, worker-owned
  prefs.c         file load/save on top of prefs_core
  secret.c        file path + atomic write on top of secret_codec
  config_io.c     jellyfin.txt discovery/load, device id

io/
  net.c/.h        facade; includes vpn/vpn_tcp.h only
  http.c/.h       public API unchanged
  http_reader.*   buffered fd reader (new, internal)
  http_parse.*    status/header/chunk parsing (new, internal)

jelly/
  api.c           endpoint construction, one request helper
  api_http.h      internal send/result/error mapping
  parse.c         one-pass item/track parsing
  playback.c      device profile + URL bodies via jsonw
  image.c         decode/scale; precomputed x-map
  sample_ring.h   generic ring (new; videostream/audiostream become wrappers)
  isobmff.h       box reader/writer (split from mp4.c)
  mp4.c           fragment parse only; checked offsets
  hls.c           one EXTINF parser, line size == URI size
  playback_cache.c explicit LE header
  subtitle.c      CP1251/UTF-8 via base/utf8; bounded conversion

model/
  item.c          item + TrackSet + type/collection table + mark cascade
  settings.c      descriptor table for defaults/load/save; dirty version
  poster_cache.c  pack format; journaled index; CRC table
  worker.c        lifecycle + dispatch only
  nw_queue.c      queue/config application
  nw_jobs.c       catalogue/auth/mark/image jobs
  nw_stream.c     playback loop and cache eviction
  nw_stream_fetch.c  window/segment fetch + retry policy
  nw_results.c    typed result slots, post_*/nw_take_*
  nw_report.c     watch reports
  nw_vpn.c        VPN sync/maintenance/stats
  nw_internal.h   private worker interfaces

view/
  metrics.h/.c    one 3-row UiMetrics table (new)
  list.h/.c       UiList focus/scroll model (new)
  widget.*        composites + batching, built on existing primitives
  text.*          linear ellipsize, cached widths
  font.*          clock-hand glyph cache, trim on scale change

page/            one file per page (keep); drop per-page metric helpers
app/
  app.c           init/shutdown/frame/save timer only
  app_nav.c       page stack, enter/push/pop/open detail/library
  app_requests.c  job bootstrap, loaders, result handlers, retry/errors
  app_session.c   sign-in/session/connect
  app_settings.c  apply/save/UI scale
  app_playback.c  playback lifecycle, OSD pending, reports, suspend hook
  app_images.c    slot state machine + texture upload
  app_dialogs.c   toast/confirm/OSK/startup wifi
  app_input.c     input dispatch + repeat timers
  app_net.c       net poll/wifi/netconf
  app_state.h     optional phase-2 sub-structs; app.h stays the facade
  app_internal.h  private interfaces

port/
  port.h          umbrella during migration
  port_time.h port_fs.h port_net.h port_sync.h port_gfx.h
  port_video.h port_sys.h port_input.h
  vpn/vpn_tcp.h   the four vpn_tcp_* prototypes only
mk/core.mk        single source list shared by root and psp Makefiles
```

Keep `app/app.h`, `page/page.h`, `model/worker.h` as the public surfaces
throughout; the new headers are internal until the split is stable.

---

## 2. Shared library contracts

The goal is not abstraction for its own sake — each item below deletes
existing copies. Signatures are illustrative.

### `base/str.h`
```c
typedef struct PfStr { char *buf; size_t cap, len; int overflow; } PfStr;
void pf_str_init(PfStr *s, char *buf, size_t cap);
int  pf_str_put(PfStr *s, const char *text);      /* PF_E_MEM on overflow */
int  pf_str_printf(PfStr *s, const char *fmt, ...);
int  pf_str_bytes(PfStr *s, const void *p, size_t n);
int  pf_path_join(char *dst, size_t cap, const char *a, const char *b);
const char *pf_path_basename(const char *path);
int  pf_line_next(const char **cursor, char *line, size_t cap); /* 1 line, 0 end */
```
Replaces 17 `snprintf("%s/%s")` path joins, six line splitters, and the silent
truncation in `pf_url_add`, `pf_conn_path` and `http_once`.

### `base/bytes.h`
```c
uint16_t pf_rd_be16(const uint8_t *p);  uint32_t pf_rd_be32(const uint8_t *p);
uint64_t pf_rd_be64(const uint8_t *p);  /* + le variants and writers, 24-bit */
int      pf_hex_nibble(int c);          uint32_t pf_crc32(uint32_t, const void *, size_t);
```
Replaces the per-file endian helpers in `mp4.c`, `psmf.c`, `wg.c`,
`blake2s.c`, `poster_cache.c`, and the two `hexval` copies. CRC becomes a
256-entry table with identical semantics.

### `base/url.h`
```c
size_t pf_url_encode(char *dst, size_t cap, const char *src);
int    pf_url_add(PfStr *s, const char *key, const char *value);
int    pf_url_add_int(PfStr *s, const char *key, long long value);
int    pf_url_get(const char *url, const char *key, char *out, size_t cap);
int    pf_url_get_int(const char *url, const char *key, int def);
int    pf_url_resolve(const char *base, const char *ref, char *out, size_t cap);
int    pf_url_path_segment(PfStr *s, const char *id);
```
Fixes the `SubtitleStreamIndex` off-by-one, relative redirects, and silent
query truncation. `pf_url_resolve` moves out of `jelly/hls.c`.

### `base/utf8.h`
```c
int    pf_utf8_valid(const char *s, size_t n);
size_t pf_utf8_encode(char *out, uint32_t cp);       /* never assumes room */
int    pf_utf8_next(const char *s, size_t n, uint32_t *cp);
size_t pf_cp1251_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap);
```
The last function is the safe replacement for `to_utf8` and allocates nothing;
callers provide `cap = n * 3 + 1`.

### `base/time.h`
```c
uint32_t pf_elapsed_us/ms(uint32_t start, uint32_t now);
int      pf_deadline_reached(uint32_t start, uint32_t now, uint32_t timeout_ms);
long long pf_iso8601_to_unix(const char *s);
int      pf_extinf_ms(const char *line, long long *out);
int      pf_parse_hms_ms(const char *s, long long *out);
```
Replaces four HLS parsers, two subtitle timestamp parsers, and ~20 raw
`(int32_t)(now - deadline)` idioms.

### `base/jsonw.h`
```c
void pf_jsonw_init(PfJsonW *w, char *buf, size_t cap);
int  pf_jsonw_raw/KV_str/KV_int/KV_bool/begin_obj/end_obj/...;
int  pf_json_escape(PfStr *out, const char *s);
```
All request bodies (`api.c`, `playback.c`) go through this instead of
`snprintf`, and every string value — including IDs and tokens — is escaped.

### `base/atomic.h`
```c
int  pf_atomic_load(const volatile int *p);
void pf_atomic_store(volatile int *p, int v);
int  pf_atomic_xchg(volatile int *p, int v);
```
A thin wrapper over C11 atomics when available and `__sync_*` on psp-gcc, with
acquire/release names. Replaces `volatile`-as-synchronization in
`worker.c`, `videostream.c`, `audiostream.c`, `vpn_net.c`.

### `jelly/sample_ring.h`
One bounded sample table (`offset, size, ms, pts_ms, flags`) with init/add/
take/end/abort/room/buffered. `PfVideoStream` and `PfAudioStream` become thin
typed wrappers; audio gains the `failed` state it lacks today.

### `view/metrics.h` and `view/list.h`
```c
typedef struct UiMetrics { int header_h, footer_h, margin, body_y, body_h;
                           int row_h, tab_h, toggle_h, list_row_h;
                           int card_w, card_h, card_gap_x, card_gap_y; } UiMetrics;
const UiMetrics *ui_metrics(void);         /* 3 rows, indexed by cfg.ui_size */

typedef struct UiList { int focus, scroll, total, visible, cols; } UiList;
int  ui_list_clamp(UiList *l);
int  ui_list_ensure(UiList *l);
int  ui_list_move(UiList *l, int rows);
```
Replaces 58 `ui_size` ternaries and eight scroll models. Existing tests that
pin library scrolling (`tests/test_app.inc:152-225`) are the contract.

---

## 3. Deduplication roadmap

Batches are independent and ordered by risk. Estimated savings are net
deletions after adding the shared helper.

| Batch | Work | Est. lines | Risk | Verification |
|---|---|---:|---|---|
| D1 | Leaf fixes: shell key map, `font_is_supported`, sort labels, sub defaults, `ui_dim` reuse, letterbox math | −40 | low | `make test`, sim screenshots |
| D2 | `base/bytes.h` + `base/hex.h`; convert `wg.c`, `mp4.c`, `psmf.c`, `json.c`, `subtitle.c`, `http.c`, `worker.c` | −90 | low | known-vector tests |
| D3 | Option tables + `find_int_index`/`cycle_index`/`choice_pos` into `model/settings` + `base/util`; table-driven `settings_*_name`; unify subtitle delay | −100 | low | settings round-trip + UI walkthrough |
| D4 | `ui_row_focus`, `ui_action`, `ui_modal_frame`; replace 5 row styles and 3 button/modal copies | −65 | low | screenshots |
| D5 | Item type/collection table; `TrackSet` shared by detail/player; one track pick/persist path | −110 | medium | track tests + UI walkthrough |
| D6 | Connection helpers: one auto-connect path, one field table, one device id, `PF_DEFAULT_PORT` | −55 | low–med | connect/settings tests |
| D7 | Image slot + key helper; `item_apply_mark` + `item_find`; reuse `poster_cache_key` | −50 | medium | cache/slot tests |
| D8 | `extinf_ms`, HTTP chunk framing, `api_fetch_*`, table-driven home sections | −85 | low–med | API/HLS tests |
| D9 | Settings descriptor table for defaults/load/save | −60 | medium | round-trip tests |
| D10 | Parameterised detail hero/actions; shared menu/tab after D4 | −100 | medium | screenshot per page |
| D11 | `jelly/sample_ring.h`; audio gains `failed`/pts | −90 | medium | ring tests, playback on device |
| D12 | Embed `WgStats` in `NwStats`; `PfSessionInfo` shared by settings/api/worker | −95 | high (mechanical) | strict compile + integration |

Not worth unifying (recorded so it is not revisited): `app_page_name` vs
`item_type_name`; `pf_parse_int` vs `pf_parse_ll`; platform syscall wrappers;
`post_subtitle` single-slot semantics; per-page metric values (share only the
exact `settings_tab_h`/`vpn_tab_h` duplicate); a full retained widget tree;
`theme.c`'s compile-time `RGB565` macro; `item_subtitle` vs `player_title`
(different UX wording); URL resolution vs filesystem path join.

---

## 4. Decomposition plans

### 4.1 `app/app.c` (2,678 → ~9 modules)

| New file | Current lines | Responsibility | Risk |
|---|---|---|---|
| `app.c` | 38-112, 2179-2327, 2469-2678 | init/shutdown/frame/save timer/metrics/dispatch glue | med |
| `app_nav.c` | 87-178, 695-783 | page stack, enter/push/pop/replace, open detail/library | low–med |
| `app_requests.c` | 330-636, 1631-1971 | job bootstrap, loaders, result handlers, retry/errors, mark | med |
| `app_session.c` | 638-693, 923-988 | sign-in, session event, connect, startup wifi | low–med |
| `app_settings.c` | 270-328 | apply/save/UI scale, dirty policy | low |
| `app_playback.c` | 785-921, 990-1513 | playback lifecycle, reports, suspend hook, tracks, seek | med–high |
| `app_images.c` | 1515-1629 | image slot state machine, texture upload | low |
| `app_dialogs.c` | 180-268, 1973-2109 | toast/confirm/OSK | low |
| `app_input.c` | 2329-2467 | input dispatch, repeat/analog timers | low |
| `app_net.c` | 2111-2177 | net poll, suspend check | low |

Also: replace the six page switches with one `PageVtbl {enter, leave, draw,
input, tick}` selected by `PageId`; let pages own Circle/Select so `app.c` stops
touching `desc_open`/`menu`/`video_osd`. Delete dead `App` fields and the
unused `app_settings_changed()` declaration.

### 4.2 `model/worker.c` (2,556 → ~9 modules)

| New file | Current lines | Responsibility |
|---|---|---|
| `worker.c` | 2280-2368 | `nw_start/stop`, worker main, lifecycle |
| `nw_queue.c` | 369-475, 477-760 | queue/priority, config application, request wrappers |
| `nw_jobs.c` | 220-260, 894-1071, 1933-2052 | auth/home/list/detail/play_next/playback/subtitle/mark/ping/vpn-test/browse |
| `nw_stream.c` | 1073-1364, 1366-1931 | stream loop, feed context, cache eviction, seek |
| `nw_stream_fetch.c` | 1073-1364 (fetch half) | window/segment fetch, transient classification, retry policy |
| `nw_image.c` | 787-892, 1933-2052 | image buffers, JPEG path, blit, image events |
| `nw_report.c` | 2054-2096 | report ring, `drain_reports`, wait |
| `nw_vpn.c` | 178-218, 2098-2278 | VPN sync/maintenance/stats/test, rate sampling |
| `nw_results.c` | 262-367, 2370-2556 | typed result slots, `post_*`, `nw_take_*`, stats snapshot |

`job_stream` becomes `NwStreamState` + short steps. The retry policy
(`stream_error_is_transient`, window refresh, cancel, retry caps) becomes a pure
function driven by an injected clock/fetch callback so it can be tested on the
host.

---

## 5. Port seam

Current `port.h` mixes 119 functions by syscall kind. Split by domain while
keeping `port.h` as an umbrella for one release:

| Header | Contents | Count |
|---|---|---:|
| `port_time.h` | now, wall, random, sleep, cpu | 9 |
| `port_fs.h` | open/read/write/seek/close/mkdir/remove/rename/stat/exists/read_file/atomic/list | 13 |
| `port_net.h` | net init/state/profiles/WLAN/netconf/DNS/TCP/UDP/hook | 25 |
| `port_sync.h` | mutex/sema/thread/count | 12 |
| `port_gfx.h` | input poll + gfx begin/end/present/clear/rect/clip/textures/rgb | 20 |
| `port_video.h` | video/jpeg/deferred audio/decode/boost | 18 |
| `port_sys.h` | lifecycle, OSK, log, diagnostics, large memory | 22 |

Migration order: time+sync → fs → sys (fixes the guard bug) → net → gfx →
video → remove umbrella.

Contract fixes to land with the split:

- `port_fs_mkdir` idempotent on both ports (host currently errors on `EEXIST`);
- document and, where possible, fix `port_fs_write_file_atomic` on FAT so a
  power cut cannot lose the destination;
- `port_fs_stat` rejects sizes beyond the 32-bit range instead of truncating;
- `port_fs_read_file` has one short-read contract on both ports;
- `port_tex_upload` ownership is either always-copy or always-alias, documented;
- `port_net_state` can simulate offline on the host so retry paths are testable;
- `port_image_rgb565` documented as platform-native (BGR on PSP, RGB on host),
  or renamed to make the order explicit;
- remove the 8 truly dead functions; keep the deferred `port_audio_*` /
  `port_decode_*` with their "must stay unused until playback phase" test;
- implement or delete `port_log_write`; move the two large-memory declarations
  inside the include guard; declare `port_jpeg_shutdown`.

Business logic to move out of `psp_port.c` (~1,000 lines):

| Move | To |
|---|---|
| master clock / PTS pacing / seek state (`psp_port.c:2276-2431`) | `jelly/avclock.c` |
| audio decode loop policy + gain/clipping (`:2177-2268`) | `jelly/avclock.c` + existing `pf_pcm_gain` |
| APCTL profile selection/match (`:979-1104`) | `app/app_net.c` (policy), port keeps syscalls |
| UTF-8 ↔ UTF-16 (`:1738-1771`) | `base/utf8.h` |
| JPEG dimension scan (`:1591-1623`) | `jelly/jpegdim.c` |
| PPM writer (`:232-257`) | `base/ppm.c` using `port_fs_*` |
| path join / mkdir-p / read-file / atomic write, input edges | `base/str.h`, `base/fsutil.c`, `base/input.c` |
| `a`/`b`/`c` image conversion | `base/color.c` with explicit pixel order |

Target: `psp_port.c` ≈ 1,600–1,800 lines containing only PSP API calls.

---

## 6. Build and CI

### 6.1 Makefile

Add `mk/core.mk` with `CORE_SRC`, `THIRD_PARTY_SRC`, `TEST_ONLY_SRC`
(`jelly/psmf.c`), and `PLATFORM_SRC` per target. Root and `psp/Makefile`
include it. Compile into `build/$(CONFIG)/obj` with `-MMD -MP`; never write
objects beside sources.

Targets:

| Target | Behaviour |
|---|---|
| `test` | host tests (hermetic by default) |
| `test-asan` | `-fsanitize=address,undefined`, no recover |
| `strict` | first-party compile with strict warnings, `-Werror` |
| `analyze` | `-fanalyzer` (GCC) or `clang --analyze` |
| `format-check` | `clang-format --dry-run --Werror` |
| `sim` | scripted simulator |
| `psp`, `dist` | unchanged |
| `check` | `strict test test-asan analyze format-check` |
| `clean` | remove `build/` and `psp/obj/` only |

Strict host flags (first-party only):

```
-Wconversion -Wsign-conversion -Wshadow -Wcast-align -Wstrict-prototypes
-Wvla -Wdouble-promotion -Wpedantic -Wformat=2 -Wundef -Wpointer-arith
-Wmissing-prototypes -Wmissing-declarations -Werror
```

Third-party compiles with `-w` (or the conversion warnings disabled). PSP keeps
`-G0`, adds `-Wshadow -Wvla -Wstrict-prototypes -Wdouble-promotion`, keeps
`-Wno-unused-parameter`, stops suppressing `-Wformat-truncation`, and adds
`-ffunction-sections -fdata-sections` + `-Wl,--gc-sections`; LTO is opt-in and
measured. Sanitizers and `_FORTIFY_SOURCE` are host-only.

### 6.2 CI

New `.github/workflows/ci.yml` on `pull_request` and `push`:

1. **host** — Ubuntu, install build deps, `make check`.
2. **strict** — `make strict`.
3. **psp** — `pspdev/pspdev` pinned by digest, `make psp`, upload `EBOOT.PBP`
   and the zip.

`daily-release.yml`: add `make test` (or `needs: host`), pin the container
digest, set `SOURCE_DATE_EPOCH`, stop embedding the token in the push URL
(credential helper or `http.extraHeader`), replace `git add -A` with an explicit
file list, and add checksums.

### 6.3 Formatting and analysis
Add `.clang-format` matching the current style (4 spaces, 80 columns, braces on
the same line for control flow) and enforce it on first-party directories.
`clang-tidy` is optional; `-fanalyzer` in `make analyze` is the baseline.

---

## 7. Tests

### 7.1 Make the suite hermetic
- Integration runs only when `AGLANTHA_RUN_INTEGRATION=1`; presence of
  `.jellyfin` alone must not trigger it.
- All test paths under a per-run temp directory (`build/test-<pid>`), no
  `system("rm -rf")`.
- Replace fixed sleeps with a poll helper that fails with elapsed time.

### 7.2 New groups, in priority order

1. `test_port` — fs contracts (mkdir exists, rename failure, stat clamp,
   partial read/write, list_dir, atomic-write crash window), time wrap,
   sema/thread timeout, UDP timeout, DNS failure, net-state transitions.
2. `test_boundaries` — exact-`cap` HTTP body, `Content-Length > INT_MAX`,
   oversized/truncated JSON/subtitle/HLS, negative `trun` offsets, MP4/PSMF
   malformed boxes, 4 GiB stat.
3. `test_model` — `pf_req_next` wrap, `item_apply_mark` cascade,
   `track_pick` text/bitmap/language/`-2`, `image_slot_acquire` retry/cooldown/
   LRU, `stream_retry_decision` with injected clock, `settings_sanitize`.
4. `test_ui_pure` — `UiList` clamp/ensure/move, metrics selection, ellipsize
   cap-aware UTF-8, scrollbar positioning.
5. `test_security` — CP1251 worst-case conversion, sealed secret tamper (exists),
   header/JSON injection via token and ids, WG cookie MAC2.

### 7.3 Fuzzing without a framework
```
tests/corpus/<parser>/...        valid, truncated, bit-flipped seeds
tests/fuzz_<parser>.c            main() reads files, calls one parser, exits
make fuzz                        builds and runs the corpus
```
Targets: `fuzz_json`, `fuzz_wg_config`, `fuzz_hls`, `fuzz_mp4`, `fuzz_psmf`,
`fuzz_subtitle`. Name them `fuzz_*` so they do not collide with
`TEST_SRC := tests/test_*.c`. Build with ASan/UBSan; if clang is present,
optionally link `-fsanitize=fuzzer`.

---

## 8. Execution phases

Each phase ends with `make test` (plus `make sim` and a screenshot check for UI
work), and a commit that is independently reviewable.

### Phase 0 — Safety and the worst bugs (1–3 days)
1. §1.1 CP1251 allocation, §1.2 MP4 offsets, §1.3 DNS lifetime.
2. §1.4 log-ring terminator, §1.5 arena alignment.
3. §1.6 subtitle index, §1.7 poster retry, §1.8 credential preservation.
4. §1.9 player reset/generation, §1.10 subtitle ownership, §1.13 mark request
   matching.
5. Season sort order, live-subtitle failure path, `-2` sentinel, audio ring
   failure parity.
6. Correct the documentation drift in §6 of the audit, or implement the
   documented behaviour.

Exit: regression tests for each fixed item; no behaviour changes elsewhere.

### Phase 1 — Build and CI (1 day)
`mk/core.mk`, object dirs, `-MMD`, strict/asan/analyze/format targets, `ci.yml`,
hermetic tests, release gate. Exit: PR CI green on the existing tree; strict
warning count is a tracked number (start at 48, target 0 in Phase 2–3).

### Phase 2 — Shared primitives (3–5 days)
`base/str`, `bytes`, `url`, `time`, `utf8`, `b64`, `kv`, `jsonw`, `atomic`.
Convert call sites batch by batch (D2, D3, D8). Exit: duplicate helpers deleted,
new unit tests, strict warnings down.

### Phase 3 — UI consolidation (3–5 days)
`metrics.h`, `list.h`, `ui_row_focus`, `ui_action`, `ui_modal_frame`, batching
API, linear ellipsize, font cache. Exit: 58 scale ternaries and 8 scroll models
gone; UI walkthrough screenshots unchanged at Default/Small/Extra small; frame
time not worse.

### Phase 4 — God-file extraction (5–8 days)
`app_*` and `nw_*` modules in the low-risk order (images, dialogs, input, net,
results, report, vpn; then nav, requests, session, settings, playback; finally
the stream split). `App` and `NetWorker` layouts stay unchanged until the move
is done. Exit: every new file under ~700 lines; only `Makefile` lists change
plus `static` removal.

### Phase 5 — Port cleanup (3–5 days)
Header split, contract fixes, move clock/pacing/APCTL policy and pure parsers
into core, delete dead seam functions. Exit: `psp_port.c` ≈ 1,700 lines; the
moved policy has host tests.

### Phase 6 — Model hardening (3–5 days)
Settings descriptor table, `TrackSet`, item type table, `WgStats` embedding,
`PfSessionInfo`, poster cache index journal, playback cache header. Exit:
D5, D7, D9, D12 done; settings and cache round-trip tests.

### Phase 7 — Performance and polish (optional, 2–4 days)
CRC table, JSON integer path, image x-map, VPN stats off the packet path,
subtitle layout-once, poster UV inset, `owns_screen`, font prewarm at the
active scale, PSP `--gc-sections`/LTO measurement. Exit: measured frame time
and poster-heavy scroll improve; binary size recorded.

Total estimate: ~20–30 focused days. Phases 0–2 deliver most of the safety and
maintainability value; Phases 3–6 are the structural payoff.

---

## 9. Risk register

| Change | Risk | Mitigation |
|---|---|---|
| Arena alignment | low | explicit contract + misaligned-buffer unit test |
| Atomic flags | medium | one wrapper, TSAN host build, shutdown soak test |
| Subtitle ownership | medium | owned buffer + release function, ASan |
| Player generation reset | medium | test leave-during-PlaybackInfo with the fake server delay |
| God-file split | medium | mechanical moves only, `static`→internal header, no logic edits |
| Stream-ring merge | medium–high | keep the sample layout, run video/audio ring tests + on-device playback |
| `WgStats`/`PfSessionInfo` | high but mechanical | do last, strict compile catches field drift |
| Port FAT atomic write | medium | write temp, flush, rename; `.bak` fallback; test both ports |
| Widget batching | medium | screenshot comparison, frame-time measurement |
| CI pinning | low | digest pin, reproducible zip, checksums |

## 10. Definition of done

- `make check` green in PR CI (strict, tests, ASan/UBSan, analyzer, format).
- No P1 item from the audit remains open; each has a regression test.
- `base/` has no `port/` include except in `store/`.
- No page implements its own scroll/clamp model or UI-scale metric table.
- No hand-rolled endian/UTF-8/base64/CRC/URL/JSON-escape helper outside `base/`.
- `psp_port.c` contains platform calls and no playback policy.
- `docs/ARCHITECTURE.md` and `docs/PLAYBACK.md` match the code (PSMF status,
  cache eviction, retry behaviour, UI-thread I/O).
- Strict warning count is zero for first-party code.
