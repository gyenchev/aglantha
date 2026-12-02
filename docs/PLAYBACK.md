# Playback

Status: **implemented and validated on a PSP-3000.** Video decodes on the Media
Engine through `sceMpeg`; audio decodes with `sceAudiocodec` and plays through
`sceAudio`.

## Pipeline

```
PlaybackInfo -> HLS transcode URL
      |
network worker: playlist, init segment, media segments (fMP4)
      |-- jelly/mp4.c      box parser: trex/trun sample lists, codec config
      |-- jelly/psmf.c     muxes AVC samples into a PSMF decode window
      |-- jelly/videostream.c   bounded sample ring -> video thread
      '-- jelly/audiostream.c   bounded AAC ring -> audio thread
                              |
              port/psp_media.c video thread: sceMpegGetAvcNalAu + sceMpegAvcDecode
                              audio thread: sceAudiocodec + sceAudio
              jelly/avclock.c   master clock, PTS pacing and seek targets
```

The decoder runs on its own thread and publishes finished frames; the UI keeps
drawing at 60 FPS while the Media Engine decodes at the stream frame rate.
Seeking restarts the decoder at the nearest keyframe and the worker continues
from the network.

## Audio-only playback

Music does not enter the video path. `api_audio_playback_info()` posts to
`/Items/{id}/PlaybackInfo` with an MP3-only audio profile, the worker downloads
the returned MP3 (direct or transcoded) into a bounded 6 MB buffer, and
`port_audio_play_file()` starts the port's audio thread. On the PSP the thread
feeds `sceMp3` and outputs with `sceAudio`; the host simulator runs a clock.
The queue, now-playing page and reporting live in `app/app_music.c`; see
`docs/MUSIC.md`.

## Stream setup and reporting

- `api_playback_info()` posts to `/Items/{id}/PlaybackInfo` with the PSP device
  profile (`jelly/playback.c`): H.264 baseline, max 480×272, AAC stereo 44.1 kHz,
  the bitrate from Settings → Playback, and the current resume position.
- The response's `TranscodingUrl` or a `static=true` direct-stream URL,
  `PlaySessionId` and `MediaSources[0].Id` reach the player through a worker job
  (`NW_JOB_PLAYBACK`).
- The player reports start, progress (every 10 s, and on pause/unpause and
  seek) and stop to `Sessions/Playing*`. Reports use the `PlaySessionId` and
  `MediaSourceId` from the latest `PlaybackInfo` response, so Jellyfin shows the
  item in “Now Playing”, updates the resume point, marks finished items played
  and stops the transcode job. Reporting is best-effort and skipped while the
  network is down.
- Quitting while a film runs sends the stop before the PSP exit callback can
  end the process (`port_exit_saved()`), and suspending reports a stop from the
  power callback before the WLAN goes down. Resuming sends a progress report,
  which restores Now Playing without counting another play.

## Buffers

| Buffer | Size |
|---|---|
| PSMF decode window | 2.5 MB when free RAM is under 13 MB, 3 MB under 20 MB, 4 MB above |
| HLS playlist scratch | 512 KB |
| Segment download | 1 MB |
| Subtitle fetch | 256 KB |
| SD playback cache | 128 MB – 2 GB setting |

The player frees the worker's image scratch buffers while it is open and
reallocates them when browsing resumes, so a 32 MB console can hold the video
window.

## Player OSD

Triangle, Start or Select raises a bottom transport deck. It shows the item
title, current/total time, the seek rail with the buffered range, −30/−10/play/
+10/+30, and two settings buttons. The deck hides after four seconds while the
film plays; pausing, seeking or an open panel keeps it visible. Left/Right seek
10 s when the deck is down and move focus when it is up; L/R always seek 30 s.

**Subtitles** lists Off, Auto (server) and every subtitle track in the active
media source. A text track is fetched as cues and switched live; Off and another
text track do not restart the stream. **Render**, size, position, outline,
background and delay apply live, except switching between local render and
server burn-in, which restarts. The player delay row uses 100 ms steps instead
of the Settings page's 500 ms steps. Square toggles text subtitles directly.

**Video & audio** stages stream quality (the transcode bitrate), audio track,
RAM/SD buffer and SD cache size. Changed restart rows turn amber; closing the
panel (Circle, Triangle, Start or Select) applies them automatically at the
current position, preserving pause. Square inside the panel discards pending
changes; the **Apply & restart at MM:SS** row applies without closing. Seek
repeat applies live. Playback info shows stream mode, resolution, bitrate,
the RAM ring and SD buffer (time ahead and card usage), audio/subtitle mode,
FPS/frame count and Wi-Fi/VPN state.

**Volume boost** (Off, +3, +6, +9, +12, +15, +18 dB) is the one audio change
that can be made without touching the stream: the PSP output already runs at
`PSP_AUDIO_VOLUME_MAX`, so a quiet track is lifted by scaling the decoded 16-bit
PCM in the port before it reaches the audio channel. While a film is playing,
**Up/Down** change it by 3 dB and the deck shows `Volume +N dB` for a moment,
raising the deck if it was hidden. The same setting lives in Settings → Playback
and persists; the player row is the live control. At high settings loud material
can clip (the port counts and logs clipped samples at the end of the stream), so
use the smallest boost that is enough.

## Autoplay, skip ranges and chapters

**Settings -> Playback -> Autoplay next episode** keeps a series running. When
an episode finishes the player asks the worker for the next episode after the
current one (from the series episode list, not from the watched state) and shows
a **"Next episode in N"** panel. Cross plays immediately, Circle cancels, and an
eight-second countdown starts it automatically. The countdown and the skip chip
sit above the deck and follow the same fade rules.

Jellyfin **MediaSegments** (`GET /MediaSegments/{itemId}`) provide `Intro`,
`Outro`, `Recap`, `Preview` and `Commercial` ranges. While an intro, recap or
credits range is on screen the player draws a **Skip** chip and Square seeks to
the end of that range. Skipping the credits finishes the item, so the autoplay
countdown follows when enabled. Segment failures are non-fatal: the film plays
without skip buttons.

Chapters (`Fields=Chapters` on the detail request, and a small extras fetch when
the player is opened from a rail) are drawn as notches on the seek rail and
listed under **Video -> Chapters**. That panel has Previous/Next rows and the
chapter list; Cross jumps to the selected chapter.

The extras request is one worker job per item. Old servers without
`/MediaSegments` answer 404, which simply means no skip chip.

## Seek previews (trickplay)

When the server has trickplay images, PlaybackInfo carries a `Trickplay` object
with a width, tile grid and interval. A seek asks the worker for the tile that
contains the target position; the worker fetches
`/Videos/{id}/Trickplay/{width}/{index}.jpg`, decodes the JPEG, crops the one
still and scales it to a 160x90 preview drawn above the deck. Previews are
cached in `cache/posters.pak` under a `tp:` key, so a second seek over the same
region is local.

The PSP JPEG decoder accepts at most 512x384, while Jellyfin's default tile grid
(10x10 at 320 px) is much larger. On a PSP the preview therefore only appears
when the server's trickplay resolution and tile grid keep one tile within that
limit; otherwise the request fails quietly after a few tries and playback is
unaffected. The host simulator has no such limit and shows the preview.

## Adaptive quality and retry

If the decoder is starved for six seconds after playback started, the player
lowers the stream quality one step (never below the lowest setting, at most
three steps per playback, 45 s apart) and restarts at the same position. It
never raises the quality on its own.

Transient failures are retried before the UI shows an error: GET requests retry
once, PlaybackInfo retries once, and segment/playlist fetches keep retrying
while the network is down or the server answers 5xx/408/429. A playlist 404
still refreshes the playlist as before.

## Playback speed

Settings store a preferred speed (0.5x to 2.0x) and the Video panel shows it,
but the PSP Media Engine has no rate control: `sceMpeg` decodes at the stream's
PTS pace and `sceAudiocodec`/`sceAudio` run in real time. The player therefore
always runs at **1.0x** and the row says "PSP fixed" instead of pretending
otherwise. A platform with a resampler can honour the stored value later.

## Playback buffer

Settings → Playback exposes **Seek repeat** (Off, 100–500 ms), controlling how
quickly a held seek button adds another 10/30 s step. The stream still waits for
release plus a short delay before repositioning.

Settings → Playback exposes a **Playback buffer** choice:

- **RAM** (default): the decode window and the normal Jellyfin seek path.
- **SD card**: the worker downloads ahead into `cache/playback.pak` and feeds
  the decoder's 30 s ring from the card, so the network can keep filling the
  buffer instead of stopping at 30 s. The file grows to the **Buffer size**
  setting; when it is full the oldest already-played segments are dropped, so
  it becomes a rolling window. A seek inside that window replays the cached
  segments locally, restarts the decoder at the nearest segment keyframe and
  fast-forwards to the requested position. A seek outside the window falls
  back to a fresh `PlaybackInfo` request.

The cache belongs to the current playback session and is removed when the
stream ends or the next title starts. It does not backfill content from before
the initial `PlaybackInfo` position. SD writes are opt-in because of card wear
and latency; the default RAM mode is unchanged.

A cached seek still sends a progress report and keeps the same Jellyfin
`PlaySessionId`; only the stream job and decoder are repositioned.

## Subtitles

Jellyfin can only **burn** a subtitle track into the transcode. Its burn-in uses
the subtitle file's own styles and server fonts; there is no client option for
font, size or position. Aglantha therefore supports two modes in Settings →
Playback → **Subtitle render**:

- **Server burn-in** (default): the selected track is sent as
  `SubtitleStreamIndex`, and Jellyfin renders it into the picture. Appearance is
  whatever the server produces.
- **Local render**: text tracks (SRT/ASS/WebVTT/mov_text) are fetched as SRT
  from `/Videos/{item}/{mediaSourceId}/Subtitles/{index}/Stream.srt` and drawn
  as an overlay. The server transcode is asked for `SubtitleStreamIndex=-1` so
  the same text is not shown twice. Reports still name the real track.

Local appearance is configurable: **size** (Small/Medium/Large/Huge),
**position** (Bottom/Middle/Top), **outline**, **background** and **delay**
(-2.0 s to +2.0 s in 0.5 s steps in Settings, 100 ms steps in the player OSD).
Delay is applied when choosing the active cue, so it also corrects track timing
without a server request.

Aglantha renders all text from a TrueType face loaded at runtime. The zip ships
DejaVu Sans, Noto Sans, Roboto and Open Sans in `fonts/`; Settings → System →
**Font** switches between them. DejaVu Sans is always the fallback, so missing
glyphs in another face still draw. The covered scripts are whatever the face
provides: DejaVu covers Latin, Greek, Cyrillic, Armenian, Hebrew and most text
symbols (♪ ♫ ☺ ☻ ♥ ✓, arrows, math, box drawing, dingbats). CJK works if a
subset CJK TTF is dropped into `fonts/`. Arabic, Indic and Thai need shaping and
bidi, which the renderer does not do.

`Stream.srt` is UTF-8 on current Jellyfin; if a server returns an older
Windows-1251 SRT, the parser detects the invalid UTF-8 and transcodes it.
Inline colors are read from ASS `{\c&HBBGGRR&}` / `{\1c...}` tags and SRT
`<font color="#RRGGBB">`, because Jellyfin keeps both in its SRT output.
ASS `\b`, `\i`, `\u` and `\anN` (and the matching HTML `<b>/<i>/<u>` tags)
are applied too: bold is a one-pixel second pass, italic draws three slightly
offset slices of the glyph, underline is a rule under the word, and `\an7..9`
overrides the user's subtitle position for that cue. The parser stores the
attributes in the same per-byte style map as colours (`base/textstyle.h`).

Subtitle delay and size are remembered **per language**: changing them while a
track is active stores them under the track's language (or `und`), and the
values are restored when a track in that language is opened or selected. Up to
eight languages fit in `settings.txt` (`sub_profile0..7`).
Colors defined only in an ASS style table are not in that output, so those
lines use the normal subtitle color. Bitmap formats and complex scripts stay
on the server burn-in path when the local face cannot draw them.

Local rendering needs a concrete track. Choose a subtitle language on the detail
page (or set Preferred subtitles to that language); *Off* sends no subtitles, and
*Default* stays on the server path because the server's choice is not known to
the client. Bitmap formats (PGS, VobSub, DVBSub) and tracks that cannot be
converted to SRT also stay on the server burn-in path. If the preferred language
is missing from the file, the server default is left alone so subtitles still
appear.

Local rendering uses the track chosen on the item's detail page. Starting an
episode from “Play next” without opening its detail page first begins on the
server path, but the player OSD lists the tracks from PlaybackInfo and can pick
a text track once the stream is running. Bitmap tracks stay on the server.

## What the real server returns (verified against Jellyfin 12.4.0)

Requesting a movie with the PSP profile produced:

```
/videos/<id>/stream.mp4?DeviceId=…&VideoCodec=h264&AudioCodec=aac
  &AudioStreamIndex=…&VideoBitrate=1200000&…
```

- `Content-Type: video/mp4`, chunked, `Accept-Ranges: none`, ~2 MB/s.
- The body is **fragmented MP4**: `ftyp` (isom/iso6/avc1), a small `moov`,
  then repeated `moof`+`mdat` fragments.
- Sources are HEVC in MKV/MP4, so transcoding is required for the PSP; the
  server picks the H.264/AAC output from our profile.

The profile asks for 0.3–3.5 Mbps depending on the Playback bitrate setting
(default 2.8 Mbps); the Wi-Fi link and the server decide what is practical.

## Not supported

- PPSSPP cannot run the Media Engine path, so video playback is hardware-only.
- Bitmap subtitle formats require the server burn-in path.
- No HDR, HEVC or 5.1 output: the profile keeps the server on H.264 baseline
  and AAC stereo.
