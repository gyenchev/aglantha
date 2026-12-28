# Hardware validation checklist

This checklist covers the browsing/config phase and playback. Run it on a real
PSP with ARK-4 (6.60/6.61) and repeat on PPSSPP for UI/net comparison. Record
the `aglantha.log` (enable logging first) and a framebuffer capture where useful
(`capture.flag` next to the EBOOT).

## Boot and exit

- [ ] PSP-1000 (32 MB), PSP-2000, PSP-3000 boot to the connect/home screen
- [ ] HOME exits cleanly; settings and token are saved
- [ ] Settings → Quit returns to the XMB (no black screen)
- [ ] Exit still returns within a few seconds while a network request is in flight
- [ ] CPU clock is restored to the firmware value after exit (log `CPU`) 
- [ ] No crash when the Memory Stick is removed while idle (error surface only)

## Network

- [ ] First boot with no last PSP Wi-Fi connection opens PSP network selection
- [ ] Cold boot with a last PSP connection shows “Connecting to Wi-Fi...” and reaches
      Home without a “Cannot reach Jellyfin” error
- [ ] WLAN switch off shows the instructions immediately, not after 15 s
- [ ] A network picked in the startup dialog is remembered: the log shows
      `net: startup profile N from last PSP connection` and the next boot skips the dialog
- [ ] WLAN switch off shows a prompt and makes no background connection attempt
- [ ] Saved WPA2 access point connects via the PSP network settings dialog
- [ ] WEP/TKIP access point works on stock firmware
- [ ] Sign-in with correct and wrong password
- [ ] Sign-in with an empty username/password on a no-sign-in server
- [ ] Kill Wi-Fi mid-browse → the page keeps its loader and reloads when the
      link returns; no server error
- [ ] Suspend/resume → home refreshes, no crash, no false watched mark
- [ ] IP-literal host and DNS host both reach the server
- [ ] HTTP base path behind a reverse proxy works

## WireGuard

- [ ] `wireguard.conf` copied to the app directory with the current endpoint
- [ ] VPN On in Settings → Network → status Ready → Connecting → Connected
- [ ] VPN details → Status shows endpoint, address, MTU, DNS, handshake and rekey
- [ ] VPN details → Peers shows peer state and the public-key prefix
- [ ] VPN details → Traffic shows RX/TX totals, rates and the 60 s sparkline
- [ ] VPN details → Config shows the profile, AllowedIPs and the public key
- [ ] VPN details → Test performs a real HTTP request through the tunnel
- [ ] Remote Jellyfin home loads through the tunnel (no LAN route)
- [ ] Wrong/missing config fails closed with a clear error, never LAN fallback
- [ ] Server unreachable → handshake timeout error; Retry after the server returns
- [ ] Multi-peer config, PSK and AllowedIPs are accepted; ingress spoofing drops
- [ ] VPN handshake waits for Wi-Fi; rekey recovers after Wi-Fi reconnects
- [ ] Remove Wi-Fi → VPN status error; reconnect → recovers
- [ ] Suspend/resume → tunnel resets and reconnects without a stale session
- [ ] PSP clock set back after a handshake → handshake is refused until the
      clock is corrected or the server peer is recreated (official behaviour)
- [ ] Kill/exit the app without a clean VPN close → next launch reconnects;
      `vpn.ts` keeps the next handshake timestamp ahead
- [ ] Private key/PSK never appear in logs; config survives restart
- [ ] Playback still starts and runs while the VPN is up
- [ ] Drop the VPN mid-playback → corner link glyph, playback resumes after the
      handshake, never "Playback finished"

## Browsing

- [x] Home shows libraries, Continue Watching, Next Up, Recently Added
- [ ] Rails scroll horizontally and vertically; no clipped focus
- [ ] Library grid: sort menu, filter menu, L/R screen jump, range header
- [x] Library tab → Library view switches Grid/List and reloads the current library
- [x] List mode shows one item per row with poster, title, metadata and marks
- [ ] List mode is readable at Default/Small/Extra small
- [ ] Grid/list scroll one row at a time with the 120 ms slide; no page jump
- [ ] Holding the d-pad keeps scrolling smoothly; released input settles
- [ ] Scrolling to the window edge fetches the next slice without a jump
- [ ] Scrolling back up fetches the previous window without a jump
- [ ] First and last items stop the viewport instead of wrapping
- [x] Series → seasons → episodes; episode detail shows series art
- [x] Detail: title, year, rating, runtime, progress, overview
- [x] Arrow keys move between Play/Watched/Favourite and Audio/Subtitles,
      skipping unavailable tiles
- [ ] Cross on Audio/Subtitles opens the track popup; Up/Down selects,
      Cross applies, Circle closes
- [ ] Track selection persists after restart
- [ ] Empty library and empty filter show the empty state
- [ ] Slow server shows the loading screen and stays responsive
- [x] Pressing Play opens the player and starts the stream
- [ ] After Play → back, the resume point reflects the reported position and the
  item is only marked played when Jellyfin's threshold is reached

## Marks

- [ ] Watched/unwatched toggles; survives navigation and restart
- [ ] Favourite/unfavourite toggles; survives navigation and restart
- [ ] Failed mark shows an error and does not corrupt local state

## Artwork and cache

- [x] Posters appear for movies and series; placeholders otherwise
- [x] Backdrop appears on detail pages
- [x] `cache/posters.pak` grows in one file (no hundreds of small files)
- [x] Account, Network, Library, Playback and System are separate tabs
- [ ] Header `VPN` chip is hidden when off, amber while connecting, green when up
- [ ] Sign-in survives a full power cycle with `settings.txt.secrets` present
- [x] `settings.txt` holds no password or token after signing in
- [ ] Copying `settings.txt.secrets` to another PSP asks for the password again
- [ ] Deleting `settings.txt.secrets` falls back to a normal sign-in
- [x] Rounded/gradient panels, focus glow and tab/menu transitions render correctly
- [x] Button prompts show coloured PSP-style Cross/Circle/Square/Triangle and keycaps
- [x] Raised footer bar and larger labelled Start/Select ovals are not clipped
- [ ] Series page: Play Next starts the next-up episode, or the first episode
- [ ] Series page: Down reaches the season row; Left/Right scrolls past 8 seasons
- [ ] Season page: episode list scrolls and Cross opens the episode
- [ ] Square in the episode list marks only that episode; Watched marks the season
- [ ] Square on a season in the show row marks only that season; Watched marks the show
- [ ] Long descriptions open with Up + Cross and scroll in the popup
- [ ] Focus slides and page fades stay at 60 FPS on the real PSP
- [ ] Default/Small/Extra small UI size in System; text and rows shrink together
- [ ] Library titles toggle shows/hides one-line titles under posters
- [ ] Library grid shows 12 (Default), 16 (Small) or 27 (Extra small) thumbnails
- [ ] Start opens the search keyboard; results narrow and clearing restores the list
- [x] Home poster titles wrap to two lines, then clip cleanly
- [x] Rail labels sit close to their cards and are separated from the row above
- [ ] Detail buttons and track popups stay aligned at every UI size
- [ ] Cache size can be set to 4/8/16/24/32/64/128/256/512 MB and survives restart
- [ ] Restart reuses cached posters (no re-download for unchanged tags)
- [ ] Preload posters fills the pack for the whole library and can be stopped
- [ ] Browsing stays responsive and image jobs still run during a preload
- [ ] Forced exit still leaves a valid index (flushed per put)
- [ ] Cache size setting respected after restart; Clear cache empties the pack
- [ ] Full cache keeps existing posters and leaves new misses uncached
- [ ] Corrupt/truncated pack remains untouched until Clear cache; app keeps running

## Keyboard and settings

- [ ] `sceUtilityOsk` edits host, port, user, password and device name
- [ ] Cancel/unchanged text does not wipe the password
- [ ] "From file" reads `ms0:/PSP/GAME/AGLANTHA/jellyfin.txt`
- [ ] Theme, rails, sort/filter, bitrate, CPU, logging and cache settings persist
- [ ] Logging off by default; enabling writes a bounded log, never passwords/tokens
- [x] Diagnostics shows RAM, largest block, FPS, frame time, cache, counters
- [ ] Network dialog opens from Settings/Connect; when already online it asks
      first and reconnects the old profile if the dialog is cancelled

## Budgets

- [x] Free RAM at boot and after browsing (log `memory:`), largest block
- [x] Peak heap under ~2 MB beyond static data
- [ ] 60 FPS idle; no frame over 100 ms (log `perf:`)
- [ ] Poster cache writes do not stall the UI
- [ ] Thread count returns to zero after exit; worker stops within 8 s

## PPSSPP (UI/network only)

- [x] Boots, signs in to a real server, renders real artwork
- [x] 60 FPS, ~15-16 ms frame time, 66 ms worst observed (image decode)
- [x] 15.2 MB free, 15.1 MB largest block, 980 KB heap peak
- [x] Token reused on restart; cache pack reused
- [ ] Video playback is explicitly **not** a PPSSPP target

## Playback

- [x] Stream starts after the first segment (not the whole 30 s window)
- [x] H.264 picture and 48 kHz AAC audio run together on a real PSP
- [x] Resume starts at the server's saved position (log `stream: resume at`)
- [x] Subtitles Off is sent as `SubtitleStreamIndex=-1`; a language sends that
      item's server stream index
- [x] Audio defaults to the server-synced track; a language sends its index
- [x] Media deck: title, clock, buffered seek rail, rewind/play/forward glyphs
- [x] Cross pauses/resumes; Triangle/Start/Select opens the deck; Left/Right
      selects, Cross confirms, Circle hides; Up/Down moves the console volume
- [x] Deck hidden: Left/Right seeks 10 s, L/R seeks 30 s
- [x] Seek keeps the player page and the last frame, with a "Seeking…" panel
- [ ] Deck auto-hides after 4 s while playing, stays while paused/panel open
- [ ] Subtitles panel opens with the new button; text track switch is live
- [ ] Subtitle size/position/outline/background/delay update over the film
- [ ] Square toggles subtitles; the player delay row steps by 100 ms
- [ ] Video panel stages quality/audio/buffer; closing the panel applies
      automatically and resumes at the same position, keeping pause
- [ ] Square in a player settings panel discards pending changes
- [ ] Up/Down and the console keys change volume live; above 100% they add
      +3 dB steps (up to +18 dB) and the overlay shows the level; the boost
      survives a restart only from 29/30
- [ ] Playback starts with extra memory off (PSP-1000 / 32 MB profile)
- [ ] Player frees image buffers; posters still load after returning
- [ ] Playback info shows stream, audio, subtitles, buffer, network and player
- [ ] Seeking while paused resumes playing at the new position
- [ ] Playback keeps 60 FPS; the picture does not fall back to the details page
- [ ] Turn Wi-Fi off mid-playback → buffered video finishes, then the corner link
      glyph; turning it back on resumes, never "Playback finished"
- [ ] A feature-length title streams past 40 minutes (playlist is not capped)
- [ ] Resume position is reported back to Jellyfin after stopping
- [ ] Playback survives a sleep/resume cycle
- [ ] Settings → System → Button press repeat changes the held-button rate
      for menus and seeking
- [ ] Settings → Playback → Playback buffer = RAM uses the server seek path
- [ ] Playback buffer = SD caches segments and a short rewind stays local
- [ ] SD buffer grows past 30 s while the film plays (fill rate vs. network)
- [ ] A full SD cache rolls: playback continues and the window keeps moving
- [ ] A local SD seek lands on the requested position with audio in sync
- [ ] A seek outside the SD cache range falls back to Jellyfin playback info
- [ ] Subtitle render = Server burns the selected text track into the picture
- [ ] Subtitle render = Local draws the text track without a second copy
- [ ] Subtitle size/position/outline/background/delay change the local overlay
- [ ] Bitmap subtitles (PGS/VobSub) still use server burn-in
- [ ] Local subtitles stay in sync through pause and seek
- [ ] Cyrillic item names and descriptions render instead of `?`
- [ ] Cyrillic local subtitles render, wrap and outline correctly

## Validation history

- `docs/VALIDATION.md` — current host, PPSSPP and hardware results.
