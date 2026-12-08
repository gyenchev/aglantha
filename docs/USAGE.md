# Using Aglantha

## First run

On the Connect screen fill in the server host, port, user and password, then
**Sign in** (Square). The settings are saved and the next launch goes straight
to Home. Servers with sign-in disabled are handled by discovering a public user
and signing in with an empty password; if the server hides `/Users/Public`, a
username is required and the app says so.

## Startup and Wi-Fi

The console does not connect to Wi-Fi by itself, so on a cold start the app
waits for the saved network instead of asking Jellyfin too early. A splash says
**Connecting to Wi-Fi...** and the home screen loads as soon as the link is up;
the first launch with no saved network opens the PSP network dialog as before.

If the link is still down after 15 seconds (or the WLAN switch is off), the wait
screen lists the steps: turn on the WLAN switch on the left side, press **X** to
choose a network, and keep the console on the same network as the server. It
keeps trying in the background:

- **X** opens the PSP Wi-Fi settings (disconnects first, so confirm).
- **Square** retries immediately and restarts the 15-second countdown.
- **Select** opens Settings.

A server that cannot be reached while Wi-Fi is up is still a Jellyfin error
(wrong address, server off, certificate): that screen names the server and
points to Settings > Network. A load that fails while the link is down never
shows a server error; the page keeps its spinner and reloads when the link
returns. Watching a film is unchanged: a dropped link shows the small Wi-Fi
mark and playback keeps its own retry.

Everything the app writes lives in `ms0:/PSP/GAME/AGLANTHA/`:

```
settings.txt          preferences only (no password or session token)
settings.txt.secrets  sealed password/token, decryptable only on this PSP
settings.txt.report.secrets  sealed GitHub report token (optional)
report.txt            GitHub report token: placeholder on first run, deleted
                      after it is sealed (see "Sending a report")
jellyfin.txt          optional connection seed (see below)
wireguard.conf        optional WireGuard config (see WIREGUARD.md)
aglantha.log            run history: kept while logging is enabled in
                        Settings or a report token is configured (64 KB cap)
capture.flag          development aid: dump capture.ppm after ~900 frames
cache/posters.pak     poster cache (one file, 4–512 MB)
cache/playback.pak    SD read-ahead buffer and seek cache for the current film
```

`.jellyfin`, `run/`, `jellyfin.txt`, logs and caches are ignored by git; never
commit real credentials.

## Connection file

`jellyfin.example.txt` shows the format:

```
host=192.168.1.10        # or http://host:8096/prefix
port=8096
user=alice
password=secret
server_name=My Jellyfin  # optional
device_name=Living Room PSP
```

`host` accepts a bare address, `host:port` or a full `http://` URL with a path
prefix. HTTPS is rejected with a clear message; use plain HTTP on the LAN. The
file is only read when no settings exist yet (then the values are imported into
`settings.txt`) or when **From file** is chosen on the Connect screen.

Host builds also accept `JELLYFIN_HOST`, `JELLYFIN_PORT`, `JELLYFIN_USER`,
`JELLYFIN_PASSWORD` and `JELLYFIN_DEVICE_NAME`, and look at
`ms0:…/jellyfin.txt`, `run/jellyfin.txt`, `.jellyfin` and `jellyfin.txt`.
`AGLANTHA_NO_AUTOCONN=1` disables that. On the PSP only the app directory is used.

## Controls

| Screen | Controls |
|---|---|
| Global | Select: settings (also closes Settings/Diagnostics/VPN). Start: search every library (from Home, Library and Detail). Home/exit: save and quit |
| Home | D-pad up/down: section. left/right: item. Cross: open. Square: refresh. Start: search |
| Library | D-pad: move through the grid/list. Cross: open. Square: sort. Triangle: filter menu, including **Search this library**. Start: search every library. L/R: jump a screen |
| Search | Type with Start/Cross. D-pad: results or recent searches. Cross: open a hit or recent query. Square: edit the query (or clear history on the recent list). Triangle: switch between all libraries and the library the screen was opened from. L/R: previous/next result page. Circle: back |
| Detail | Arrows: actions; Up again selects the description, Cross expands it. Series: Down reaches the season posters. Season: Down reaches the episode list. Square: watched. Triangle: favourite. Both act on the focused episode/season, while the Watched button marks the whole show/season. Start: search |
| Player | Triangle/Start/Select: show the deck. Cross: pause/play. Up/Down: volume boost. Left/Right: ±10 s, L/R: ±30 s. With the deck up, Left/Right pick a control and Cross opens it. Subtitles: track, render mode, size, position, outline, background and delay. Video: stream quality, audio track, chapter list, volume boost, buffer/cache and playback info. Square: skip the intro/credits while the chip is shown, otherwise subtitles on/off. Circle: close the panel, then the deck, then leave the player |
| Chapters | From Video -> Chapters: Up/Down pick a chapter or Previous/Next, Cross jumps, Left/Right step one chapter |
| Settings | Up/down: row. Left/right: change a slider or cycle a value. L/R: switch Account/Network/Library/Playback/System. Cross: advance/open (on Bandwidth test: run, then apply the suggestion). Square: rerun the bandwidth test. Circle: back |
| Connect | Up/down: field/button. Cross: edit with the PSP keyboard. Square: sign in |

The analog nub works with a dead zone and repeat. The D-pad and L/R repeat
while held; **Settings → System → Button press repeat** sets that interval, and
the same interval controls held seeking in the player.
Controller prompts are drawn as baked PSP button images in the footer.

**Settings → System → Debug overlay** draws FPS, frame time, free RAM, poster
cache usage, RX/TX network speed and CPU clock in a corner on top of every
screen, including playback.

While the player deck is up, its title row shows the console battery percentage
and a green plug when the console is on AC power.

## Search

Start opens global search from Home, Library and Detail. The query goes to every
library, and results are grouped into Movies, Shows, Episodes, Collections and
Videos; only groups with hits are drawn. The header shows the current scope and
the visible range, and L/R turn the result page. The last five queries are kept
in `settings.txt` and offered on the empty search screen; Square clears them.

Opening search from a library remembers that library. Triangle switches the
scope between **All libraries** and that library, so the old per-library search
is still one press away. The same per-library search is also in the library's
Triangle filter menu.

## Player

The deck fades out after four seconds of inactivity while the film plays and
stays put when paused. Subtitle size, position, outline, background and delay
apply immediately, and a text track can be swapped live. Stream quality, audio
track, buffer/cache and server-rendered subtitles are staged: closing the panel
with Circle applies them automatically, restarting the stream at the same
position. Triangle/Start/Select close the panel and apply too. Square inside a
panel discards pending changes, and the Video panel also has **Apply & restart
at MM:SS**.

At the end of an episode with **Autoplay next episode** enabled (Settings ->
Playback), a "Next episode in N" panel counts down for eight seconds. Cross
starts the next episode immediately and Circle cancels the countdown; playback
then stays on the finished screen. The next episode is picked from the series
episode list, so it works even when the just-finished episode has not been
marked watched yet.

Intro and credits ranges come from Jellyfin's **MediaSegments** feature. While
one is on screen a "Skip Intro"/"Skip Credits" chip appears above the deck and
**Square** jumps past it. Skipping the credits finishes the episode, so the
autoplay countdown follows when it is enabled. Chapters appear as notches on the
seek rail and as a list in Video -> Chapters.

When the link stalls for six seconds the player drops the stream quality one
step (down to the lowest setting, at most three times per playback) and restarts
at the same position. A failed request or segment is retried before any error is
shown.

**Volume** is one control. The console's own volume keys and Up/Down while a
film plays both move the console volume; the top of the console scale extends
into digital gain on the decoded PCM (+3 dB per press, up to +18 dB) and drops
the console back to 29/30 so the next press is seen. **−** takes the boost back
down before the console volume goes lower. The overlay shows `100%` plus the
boost (e.g. `+6 dB`), and `Muted` when the console is muted. High boost values
can clip loud material. The saved boost is kept across starts only when the
console volume is at 29/30 — starting lower clears it.

When WireGuard is enabled the header carries a small `VPN` chip: green dot when
the tunnel is up, amber while connecting or down, red on error. It is hidden
when the VPN is off. A dropped link during playback shows a small Wi-Fi glyph in
the top-right corner instead of covering the picture.

A series opens with **Play Next** (the next-up episode, or the first episode
when nothing is unwatched) and a row of season posters; picking a season opens
that season's page with its episodes listed underneath. Long descriptions open
in a full-height popup; up/down scroll when they do not fit.

When the episode Play Next would start is partly watched, the series or season
button reads **Resume Next MM:SS**; movies and episodes read **Resume MM:SS**.
Selecting it opens a small popup with **Resume from MM:SS** (the default) and
**Start over**, which ignores the saved position. With no saved position the
button is simply **Play Next** or **Play** and starts immediately.

## Credentials

The password and Jellyfin session token are never written to `settings.txt`.
They go to `settings.txt.secrets`, a binary container encrypted with
XChaCha20-Poly1305 (Monocypher) under a BLAKE2b key derived from the console's
WLAN MAC. The 8-byte header is authenticated as associated data, so editing the
file or copying it to another console or a PC makes decryption fail and the app
asks you to sign in again. Upgrading from an older build migrates plain-text
values automatically and rewrites `settings.txt` without them.

The MAC is read in user mode with `sceWlanGetEtherAddr` (the network modules are
loaded on demand), so it works on a stock CFW setup and in PPSSPP. When a
console exposes no hardware identity the app keeps going but does not persist
credentials.

This protects against casual reads of the Memory Stick and file copies, not
against someone who has the console: anything the PSP can decrypt, its owner
can decrypt too. Turn off "remember password" to keep the password out of the
file entirely (the session token is still sealed). `jellyfin.txt` and
`wireguard.conf` are yours to edit and stay plain text; keep them off shared
cards. The PSP on-screen keyboard has no password masking mode.

## Sending a report

Diagnostics can post the last ~4 KB of the current run's log as a new issue on
the project's GitHub page. It needs a GitHub fine-grained personal access token
limited to `gyenchev/aglantha` with **Issues: Read and write**. On first run
Aglantha writes `report.txt` on the card with a placeholder:

```
# Aglantha GitHub issue report.
# ... create the token ...
token=PASTE_TOKEN_HERE
```

Edit the file on a PC, replace the placeholder with the token and restart.
Aglantha imports it into `settings.txt.report.secrets` (the same sealed
container as the Jellyfin credentials) and deletes `report.txt`. Then open
**Settings → Diagnostics** and press Cross: type a short title (for example
`psp-01 vpn drops`) and confirm. The issue is titled
`Aglantha report: <your title>`.

The issue body carries the app version, platform, CPU, RAM, VPN state, cache
counters and the run log. The Jellyfin host and user name are replaced with
asterisks, and IP/MAC addresses, e-mail addresses and the Wi-Fi network name
are anonymized. Credentials are never logged. The Diagnostics screen shows the
created issue number and URL, or GitHub's error message if the request failed.
Reports are public issues; anyone can read them, and a stolen card can be used
to spam issues until you revoke the token on GitHub.

Once a token is configured, Aglantha keeps `aglantha.log` even when the Logging
setting is off (the file is capped at 64 KB). A report includes the newest
16 KB, which usually covers several runs, so a run that broke the VPN or Wi-Fi
can be sent after a reconnect or restart. **Diagnostics → L (Logs)** deletes
the stored log and the in-memory tail after a confirmation; subsequent reports
only contain lines written after that point.
