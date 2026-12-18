# Playback

Video plays on the PSP's Media Engine: H.264 baseline at up to 480×272 with AAC
stereo. Jellyfin transcodes anything else.

## Starting and resuming

A movie or episode opens with **Play** or **Resume MM:SS**. Selecting it shows
**Resume from MM:SS** or **Start over**; with no saved position it starts
immediately. Series and seasons open with **Play Next** (or **Resume Next
MM:SS** when the next episode is partly watched).

Settings → Playback → **Autoplay next episode** keeps a series running. When an
episode ends, a *Next episode in N* panel counts down for eight seconds. Cross
starts it at once, Circle cancels. The next episode comes from the series
episode list, not from the watched state.

## Controls

| Key | Action |
|---|---|
| Triangle / Start / Select | Show or hide the control panel |
| Cross | Pause / resume |
| Left / Right | Seek −10 s / +10 s when the panel is down; move focus within the current row when it is up |
| L / R | Seek −30 s / +30 s |
| Up / Down | Move between the transport row and the Subtitles / Video row when the control panel is up; console volume with +3 dB steps in the digital boost above 100% when it is down |
| Square | Skip the intro/credits chip when shown, otherwise subtitles on/off |
| Circle | Close the panel, then the control panel, then leave the player |

The control panel hides after four seconds of inactivity while the film plays;
pausing, seeking or an open panel keeps it visible. It shows the title/status
strip, the buffered seek rail with chapter notches, the Subtitles and Video &
audio functions, and the chapter-aware outer skip buttons. When a chapter
exists in that direction they show the chapter-skip pictogram and jump to the
previous/next chapter; otherwise they show `Back 30 seconds` /
`Forward 30 seconds` and seek ±30 seconds. The inner buttons remain ±10 second
skips.

## Subtitles

The Subtitles panel lists **Auto (server)**, **Off** and every subtitle track;
image tracks are marked `(image)`. Track changes and style changes apply live;
switching between local rendering and server burn-in restarts the stream at the
same position.

- **Render** chooses server burn-in or local rendering.
- **Size** and **delay** are stored per language; position, outline and
  background are global. All apply immediately.
- **Reset subtitle style** restores the defaults.
- **Square** toggles text subtitles directly.
- Bitmap subtitles (PGS/VobSub) use server burn-in because the PSP cannot decode
  them.

## Video panel

The Video panel holds stream quality (bitrate), audio track, chapters, RAM/SD
buffer, SD cache size and playback info. Quality, audio, buffer and cache are
staged: closing the panel with Circle applies them at the current position and
keeps pause. Square inside the panel discards pending changes; there is no
separate apply row.

With the RAM buffer, the app keeps a short lead in RAM. With the SD buffer, the
worker fills `cache/playback.pak` up to the selected 128 MB–2 GB and seeks inside
it stay local. A full cache rolls forward while playback continues. Seeking
outside the cached range asks Jellyfin again.

**Playback info** shows stream mode, resolution, bitrate, buffer ahead, audio
and subtitle mode, FPS/frame count and Wi-Fi/VPN state.

## Link problems

When the link stalls for six seconds, the player drops the stream quality one
step (down to the lowest setting, at most three times per playback, with a
45-second cooldown) and restarts at the same position. Requests and segments are
retried before an error is shown. If the link drops completely, a small Wi-Fi
mark appears in the corner and playback keeps its own retry; returning to the
app or reconnecting resumes without a false “finished” mark.

## Intro, credits and chapters

Jellyfin **MediaSegments** provide intro, recap, credits and commercial ranges.
While one is on screen a **Skip** chip appears and **Square** jumps past it. Skipping the
credits finishes the episode, so the autoplay countdown follows when enabled.
Chapters appear as notches on the seek rail and as a list in Video → Chapters.

## Volume

The console volume keys and Up/Down in the player with the control panel down
are one control. At the top of the console scale, further presses apply
digital gain to the decoded PCM in +3 dB steps up to +18 dB, setting the
console to 29/30 so the next press is seen. Down removes the boost before
lowering the console volume. The overlay shows `100% +N dB`, and `Muted` when
the console is muted. High boost can clip loud material; use the smallest
value that is enough. Settings → Playback keeps the boost for the next start
only while the console is at 29/30.

## Limitations

- No playback speed control: the PSP decoder has no rate control.
- Trickplay seek previews need a tile within the PSP JPEG decoder's 512×384
  limit. Jellyfin's default 10×10 grid at 320 px is too large, so previews may
  only appear with smaller tiles.
- HEVC, VP9, AV1, 5.1 audio and bitmap subtitles are handled by server
  transcoding/burn-in, not local decoding.
- A user-mode EBOOT cannot turn the screen off during audio playback.
