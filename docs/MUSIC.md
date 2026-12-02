# Music

Status: browsing, queueing and audio-only playback are implemented. The host
simulator drives the real UI and worker; the PSP audio path uses `sceMp3`.
Long tracks and audiobooks are bounded by the 6 MB audio buffer (see below).

## Libraries and pages

Music, books and podcasts libraries are no longer filtered out. A music library
opens on Artists; Triangle cycles Artists, Albums, Tracks and Playlists. Books
and podcasts open on Tracks. The same library grid/list, sort menu and artwork
cache are used.

- **Artist** — poster/backdrop, overview, Play all, Shuffle, Instant mix and
  Favourite; albums and top tracks in two focused sections.
- **Album** — poster/backdrop, artist, year and runtime, Play all, Shuffle,
  Instant mix and Favourite, then the track list with disc/track number,
  duration, play count and favourite mark.
- **Track** — plays directly from a list; the detail model also carries the
  album/artist names and artwork id.

Album and artist artwork uses Primary, Backdrop and `AlbumPrimaryImageTag`;
tracks borrow the album image. The existing 128×192 poster and 480×256
backdrop cache is shared with video.

## Audio-only playback

`api_audio_playback_info()` asks Jellyfin for an **MP3** rendition using a
second, audio-only device profile (`jelly/playback.c`). This avoids the video
pipeline entirely: the worker downloads the MP3 into a bounded 6 MB buffer and
the UI owns no pixels for it.

```
PlaybackInfo (audio profile, mp3)
      |
network worker: GET /Audio/{id}/stream.mp3 (direct or server transcode)
      |
port_audio_play_file()  host: simulated clock
                        PSP: sceMp3 + sceAudio on its own thread
```

The PSP path prefers the original MP3 when the server already has one and lets
Jellyfin transcode FLAC, Opus, AAC and other sources to MP3. The MP3 decoder
runs on a separate thread; the UI never blocks and only reads the position.

The player state lives in `App`, not in a page. A compact now-playing bar is
drawn above the footer on every browsing page, and Select opens the full
now-playing page. Closing the page does not stop the music, so audio keeps
playing while the user browses (MUS-7).

Controls on the now-playing page:

| Key | Action |
|---|---|
| Cross | Pause / resume |
| Left / Right | Seek −10 s / +10 s |
| L / R | Previous / next track, or previous / next chapter |
| Up | Timed or plain lyrics |
| Down | Queue editor (play, remove, reorder) |
| Square | Shuffle on/off |
| Triangle | Repeat off / all / one |
| Circle | Close the page (music continues) |

Reports use the normal `Sessions/Playing*` endpoints, so Jellyfin shows the
track in Now Playing and updates resume points.

## Queue

`App.music_queue` is a fixed 96-item array. Albums, artists, playlists, tracks
and instant mixes replace it; Next/Previous, shuffle, repeat one/all and queue
reorder/remove all operate on it without allocating.

## Playlists

The Playlists tab lists Jellyfin playlists and opens their entries. Playlist
artwork is fetched like any other Primary image.

- Tracks tab: Square adds the currently playing track to a playlist.
- Playlist page: Square adds the current track, Triangle removes the focused
  entry, Start renames.
- Playlists tab: Start creates a playlist (with the current track when one is
  playing), Triangle renames the focused playlist, and the delete action uses
  the normal confirmation overlay.

The API is `GET /Items?IncludeItemTypes=Playlist`,
`GET /Playlists/{id}/Items`, `POST /Playlists`,
`POST /Playlists/{id}`, `DELETE /Playlists/{id}`,
`POST /Playlists/{id}/Items?Ids=…` and
`DELETE /Playlists/{id}/Items?EntryIds=…`.

## Instant mix, lyrics and theme music

- **Instant mix** — the album/artist/track action calls
  `/Items/{id}/InstantMix` and replaces the queue with the reply.
- **Lyrics** — `/Audio/{id}/Lyrics` accepts timed `Lyrics` entries (`Start`,
  `Text`) and `PlainText`; timed lines are highlighted against the playback
  position.
- **Theme music** — detail pages fetch `/Items/{id}/ThemeMedia`; press R to play
  the theme. It never interrupts a queue automatically.

## Audiobooks and podcasts

Books and podcast libraries are accepted, use the same resume points and the
audio path, and chapter markers from `Chapters` are shown in the now-playing
page; L/R jump between chapters. Podcast-specific features (per-episode feed
dates, played-state sync between podcast clients, variable speed, skip
intro/outro) are not implemented and are listed as follow-ups.

## Limitations

- A user-mode PSP EBOOT cannot turn the screen off while audio continues.
  Background playback works while the app is open and browsing; the screen
  stays on. This is a platform restriction, not a decoder issue.
- The worker keeps the MP3 rendition in one 6 MB partition buffer. Tracks that
  do not fit are rejected with a clear message; long audiobooks should be
  fetched in windows in a future change.
- Crossfade needs two live decoders and mixed PCM, which the PSP `sceMp3` path
  does not provide. Gapless queue transitions start the next track as soon as
  the previous one finishes, but the network load can leave a small gap.
- Podcast-specific behaviour and variable-speed playback are follow-ups.
