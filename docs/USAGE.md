# Using Aglantha

## First run

The Connect screen asks for the server address, port, user and password, then
**Square** signs in. Settings are saved, so later launches go straight to Home.
Servers with sign-in disabled can be used with an empty user and password.

- **Settings → Network** changes the server address and port, opens the PSP
  Wi-Fi dialog, and controls the VPN.
- **Settings → Account** changes the account, password and device name, or
  signs in again.

### Address fields

The address can be a bare host (`192.168.1.10`), a full URL
(`http://192.168.1.10:8096`), or an HTTPS URL with a path prefix
(`https://jellyfin.example.com/jellyfin`). If the address has no scheme, the
port is taken from the separate Port row.

```text
LAN server:        192.168.1.10          port 8096
Host name:         jellyfin.local        port 8096
Reverse proxy:     https://media.example.com      (port 443)
Path prefix:       https://example.com/jellyfin
Open server:       user and password left empty
```

HTTPS is only accepted when the server certificate chains to one of the roots
bundled for the updater: ISRG Root X1 (Let's Encrypt), USERTrust ECC/RSA
(Sectigo) or DigiCert Global Root G2. Self-signed certificates and certificates
from other CAs are rejected. For a home server use plain HTTP on the LAN, or a
reverse proxy with a covered certificate. When the PSP clock is unset,
certificate expiry is ignored, but the hostname and chain are still checked.

## Connection file

`jellyfin.example.txt` shows the format. Drop the file next to `EBOOT.PBP` as
`jellyfin.txt`; it is loaded automatically on the first launch, or with
**From file** on the Connect screen.

```ini
host=192.168.1.10
port=8096
user=alice
password=secret
server_name=My Jellyfin
device_name=Living Room PSP
```

For a reverse proxy, put the whole URL in `host` and omit `port`:

```ini
host=https://jellyfin.example.com/jellyfin
user=alice
password=secret
```

For a server without sign-in, leave `user` and `password` out. The file is
plain text, so keep it off shared cards. Host builds also accept
`JELLYFIN_HOST`, `JELLYFIN_PORT`, `JELLYFIN_USER`, `JELLYFIN_PASSWORD` and
`JELLYFIN_DEVICE_NAME`; `AGLANTHA_NO_AUTOCONN=1` disables auto-setup.

## Startup and Wi-Fi

The PSP does not connect to Wi-Fi by itself, so the app connects the last
network the console was connected to and waits for it before asking Jellyfin.
It shows **Connecting to `<Wi-Fi name>`...** when the console reports the
SSID/profile name (otherwise **Connecting to Wi-Fi...**) and loads Home as soon
as the link is up. If the PSP has no last connection, the app opens the PSP
network selection dialog; the console remembers the network you pick.

If the link is still down after 15 seconds, or the WLAN switch is off, the same
screen explains what to do:

- **X** opens the PSP Wi-Fi settings (disconnects first, so confirm).
- **Square** retries immediately and restarts the 15-second countdown.
- **Select** opens Settings.

A server that cannot be reached while Wi-Fi is up is a normal Jellyfin error
(wrong address, server off, certificate). A page whose load fails while the
link is down keeps its spinner and reloads when the link returns. During
playback, a dropped link shows a small Wi-Fi mark and the player keeps its own
retry.

## Controls

| Screen | Controls |
|---|---|
| Global | Select: settings (or now playing while music runs). Start: search. HOME: exit |
| Home | D-pad up/down: section. left/right: item. Cross: open. Square: refresh. Start: search |
| Library | D-pad: move through the grid/list. Cross: open. Square: sort. Triangle: filter, including **Search this library**. Start: search; on music/playlist tabs it creates or renames as labelled. L/R: jump a screen |
| Search | Start/Cross: type. D-pad: results or recent searches. Cross: open. Square: edit (or clear history). Triangle: switch all libraries / this library. L/R: page. Circle: back |
| Detail | Arrows: actions; Up again selects the description, Cross expands it. Series: Down reaches the season posters. Season: Down reaches the episode list. Square: watched. Triangle: favourite. Start: search |
| Player | Triangle/Start/Select: control panel. Cross: pause/play. With the panel down, Up/Down: console volume and Left/Right: ±10 s. With the panel up, Up/Down switch between the transport and Subtitles/Video rows, Left/Right move within the row, and Cross opens the control (outer buttons skip chapters when available, otherwise ±30 s). L/R: ±30 s. Square: skip intro/credits when shown, otherwise subtitles. Circle: close panel, then control panel, then player |
| Chapters | From Video → Chapters: Up/Down pick a chapter, Cross jumps, Left/Right step one chapter |
| Settings | Up/down: row. Left/right: change a value. L/R: switch tabs. Cross: change/open. Square: rerun the bandwidth test. Circle: back |
| Connect | Up/down: field/button. Cross: edit with the PSP keyboard. Square: sign in |

On **Home**, **Library**, **Search** and **Detail**, hold **L + R** to reload
the page from Jellyfin; the current item and scroll position stay put. The
footer shows **L+R Refresh** on these pages. Going back to any of them also
reloads it, so watched marks, resume points and new items appear without
restarting the app.

The analog nub works with a dead zone and repeat. **Settings → System → Button
press repeat** also controls held seeking and volume changes in the player.
**Debug overlay** shows FPS, frame time, RAM, cache use, network rates and CPU
clock on every screen.

## Video

The player control panel hides after four seconds while the film plays and stays while
paused. Subtitle size, position, outline, background and delay apply
immediately; a text track can be swapped live. Stream quality, audio track,
buffer and SD cache are staged: closing the panel with Circle applies them at
the current position. Square inside a panel discards pending changes.

Episodes show **Resume** when Jellyfin has a saved position, with a popup to
resume or start over. **Autoplay next episode** (Settings → Playback) shows an
eight-second countdown when an episode ends; Cross starts the next episode,
Circle cancels.

Jellyfin **MediaSegments** provide intro and credits ranges. While one is on
screen a **Skip Intro** or **Skip Credits** chip appears and **Square** jumps
past it. Chapters appear on the seek rail and in Video → Chapters. When the
link stalls, the player drops the stream quality one step and restarts at the
same position instead of failing.

## Volume

The console volume keys and the player's Up/Down with the control panel down
are the same control. At the top of the console scale the keys extend into
digital gain on the decoded audio, in +3 dB steps up to +18 dB, and drop the
console to 29/30 so the next press is seen. Down takes the boost away before
the console volume goes lower. The overlay shows `100%` plus the boost, or
`Muted` when the console is muted. High boost can clip loud material. If the
firmware does not accept the console volume write, the app logs it and Up/Down
fall back to boost only.

A `VPN` chip sits in the header when WireGuard is enabled: green when the
tunnel is up, amber while connecting, red on error.

## Music

Music, books and podcasts appear as normal libraries. A music library opens on
Artists; Triangle cycles Artists, Albums, Tracks and Playlists. Music plays in
the background while you browse: a now-playing bar sits above the footer, and
Select opens the full page.

| Key | Action |
|---|---|
| Cross | Pause / resume |
| Left / Right | Seek −10 s / +10 s |
| L / R | Previous / next track or chapter |
| Up | Lyrics |
| Down | Queue editor |
| Square | Shuffle |
| Triangle | Repeat off / all / one |
| Circle | Close the page (music continues) |

Playlist playback and editing, instant mixes, theme music and audiobooks are
supported. Long tracks are bounded by the 6 MB audio buffer. A user-mode EBOOT
cannot turn the screen off while audio continues.

## Settings

| Tab | Rows |
|---|---|
| Account | account, password, sign in/reconnect, device name |
| Network | server address, port, PSP network dialog, VPN, VPN profile/details, bandwidth test |
| Library | visible libraries, continue/next up toggles, recently added lanes, sort, filter, titles, grid/list |
| Playback | video bitrate, RAM/SD buffer, SD cache size, autoplay, audio/subtitle language, volume boost, subtitle style and delay |
| System | theme, UI size, button repeat, font, CPU clock, logging, debug overlay, poster cache, preload/clear cache, software update, diagnostics, quit |

Under **Settings → Library**, **Visible libraries** selects the libraries shown
on Home: hiding one removes its Libraries chip and its `Recently added in
<Library>` lane. **Home: recently added** chooses which visible libraries get
that Recently added lane. Both default to all shown and save per library.

Useful defaults: 1000 kbps video, 32 MB poster cache, 512 MB SD cache, subtitles
rendered by the server. The bandwidth test suggests a bitrate for your link.
Preload posters fills the cache in the background and resumes at the last
completed page if it is stopped. Clear cache removes the cache and the resume
point.

## Files on the card

Everything lives in `ms0:/PSP/GAME/AGLANTHA/`:

```text
settings.txt                  preferences, no password or token
settings.txt.secrets          sealed password/token, readable only on this PSP
settings.txt.report.secrets   sealed GitHub report token (optional)
jellyfin.txt                  optional connection seed
wireguard.conf                optional WireGuard configuration
vpn.ts                        last WireGuard handshake timestamp
aglantha.log                  recent run history (64 KB cap, optional)
cache/posters.pak             poster/backdrop cache (4–512 MB)
cache/preload.txt             poster preload resume point
cache/playback.pak            SD read-ahead and seek cache
```

Updating or replacing only `EBOOT.PBP` keeps settings, cache and credentials.
The default DejaVu Sans face is bundled in `EBOOT.PBP`, so `fonts/` is
optional. Add other `.ttf`/`.otf` faces there and choose one in
Settings → System → Font; missing optional faces fall back to the default.

## Credentials

The password and Jellyfin session token are never written to `settings.txt`.
They are sealed in `settings.txt.secrets` with XChaCha20-Poly1305, using a key
derived from the console's WLAN MAC. Copying the file to another console or a
PC makes it unreadable and the app asks you to sign in again. The message "the
PSP can always decrypt what it sealed" still applies: this protects against
casual reads of a Memory Stick, not against someone who owns the console.

`jellyfin.txt` and `wireguard.conf` are plain text and yours to edit; keep them
off shared cards. The PSP keyboard has no password-masking mode, so the password
is visible while you type it.

## Sending a report

**Settings → Diagnostics** can post the last part of the run log as a public
GitHub issue. It needs a GitHub fine-grained token limited to
`gyenchev/aglantha` with **Issues: Read and write**. On first run the app writes
`report.txt` with a placeholder; edit it on a PC, replace the token and restart.
The app seals the token and deletes `report.txt`.

The issue contains the app version, platform, CPU, RAM, VPN state, cache
counters and the run log. The server host and user name are replaced with
asterisks; IP/MAC addresses, e-mail addresses and the Wi-Fi name are
anonymized. Credentials are never logged. The Diagnostics screen shows the
issue number and URL, or GitHub's error message. Reports are public, and a
stolen card can spam issues until you revoke the token.

Once a token is configured, the log is kept even when Logging is off (64 KB
cap). **Diagnostics → L (Logs)** deletes it after confirmation.
