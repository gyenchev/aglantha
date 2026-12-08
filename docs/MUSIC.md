# Music

Music, audiobooks and podcasts use their own audio path: Jellyfin serves MP3
(direct or transcoded), the worker buffers it and the PSP decodes it with
`sceMp3`. Browsing stays responsive and audio keeps playing while you use other
pages.

## Browsing

Music, books and podcast libraries are accepted in the normal library grid and
list, with the same sort menu and artwork cache.

- **Music library** opens on Artists. Triangle cycles Artists, Albums, Tracks
  and Playlists.
- **Artist** shows a poster, overview, albums and top tracks, with Play all,
  Shuffle, Instant mix and Favourite.
- **Album** shows the artist, year, runtime, the same actions and the track list
  with disc/track numbers, duration, play count and favourite marks.
- **Track** plays directly from any list.

Books and podcasts open on Tracks and keep normal resume points and chapters.

## Playing

A compact now-playing bar sits above the footer on every browsing page; Select
opens the full page. Closing the full page does not stop the music.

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

The queue holds up to 96 items. Albums, artists, playlists, tracks and instant
mixes replace it; next/previous, shuffle, repeat and reordering work without
allocating.

## Playlists

The Playlists tab lists Jellyfin playlists and opens their entries.

- In the Playlists tab, Start creates a playlist.
- On a playlist page, Square adds the currently playing track, Triangle removes
  the focused entry and Start renames the playlist.
- Playlist artwork uses the normal image cache. Deleting a playlist from the
  console is not wired up yet.

## Extras

- **Instant mix** replaces the queue with Jellyfin's `/InstantMix` reply.
- **Lyrics** accepts timed or plain lyrics; timed lines follow the playback
  position.
- **Theme music** plays an item's theme from its detail page with R; it never
  interrupts the current queue automatically.

## Limitations

- The audio buffer is 6 MB, so very long audiobooks must fit that window; this
  is a follow-up.
- A user-mode EBOOT cannot turn the screen off while audio continues; playback
  works while the app is open and browsing.
- Gapless transitions start the next track as soon as the previous one ends,
  but the network load can leave a small gap. Crossfade is not supported.
- Podcast-specific features (feed dates, cross-client played sync, variable
  speed, skip intro/outro) are follow-ups.
