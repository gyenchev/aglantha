# Using Aglantha

## First run

On the Connect screen fill in the server host, port, user and password, then
**Sign in** (Square). The settings are saved and the next launch goes straight
to Home. Servers with sign-in disabled are handled by discovering a public user
and signing in with an empty password; if the server hides `/Users/Public`, a
username is required and the app says so.

Everything the app writes lives in `ms0:/PSP/GAME/AGLANTHA/`:

```
settings.txt          preferences only (no password or session token)
settings.txt.secrets  sealed password/token, decryptable only on this PSP
jellyfin.txt          optional connection seed (see below)
wireguard.conf        optional WireGuard config (see WIREGUARD.md)
update.txt            optional plain-HTTP update manifest (see UPDATE.md)
aglantha-support.txt  support bundle written by Diagnostics -> Export
EBOOT.PBP.new         downloaded update; the running EBOOT is not replaced
aglantha-psp.zip      downloaded release zip, if the manifest points at one
aglantha.log            only while logging is enabled in Settings
capture.flag          development aid: dump capture.ppm after ~900 frames
cache/posters.pak     poster cache (one file, 4–128 MB, 2048 entries)
cache/playback.pak    SD read-ahead buffer and seek cache for the current film
vpn.state.a/b         persisted WireGuard TAI64N ceiling (do not edit)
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
| Global | Select: settings (also closes Settings/Diagnostics/VPN). Start: refresh. Home/exit: save and quit |
| Home | D-pad up/down: section. left/right: item. Cross: open. Start: refresh |
| Library | D-pad: move through the grid/list. Cross: open. Square: sort. Triangle: filter. Start: text search. L/R: jump a screen |
| Detail | Arrows: actions; Up again selects the description, Cross expands it. Series: Down reaches the season posters. Season: Down reaches the episode list. Square: watched. Triangle: favourite. Both act on the focused episode/season, while the Watched button marks the whole show/season |
| Player | Triangle/Start/Select: show the deck. Cross: pause/play. Up/Down: volume boost. Left/Right: ±10 s, L/R: ±30 s. With the deck up, Left/Right pick a control and Cross opens it. Subtitles: track, render mode, size, position, outline, background and delay. Video: stream quality, audio track, volume boost, buffer/cache, seek repeat, playback info and Apply & restart. Square: subtitles on/off. Circle: close the panel, then the deck, then leave the player |
| Settings | Up/down: row. Left/right: change a slider or cycle a value. L/R: switch Account/Network/Library/Playback/System. Cross: advance/open. Circle: back |
| Update | Square: check again. Up/down: scroll release notes. Cross: download the newer build (asks first). Circle: back |
| Diagnostics | Up/down: scroll. Square: save a support bundle (asks first). Triangle: VPN. Circle: back |
| Connect | Up/down: field/button. Cross: edit with the PSP keyboard. Square: sign in |

The analog nub works with a dead zone and repeat; the D-pad always works.
Controller prompts are drawn as baked PSP button images in the footer.

## Player

The deck fades out after four seconds of inactivity while the film plays and
stays put when paused. Subtitle size, position, outline, background and delay
apply immediately, and a text track can be swapped live. Stream quality, audio
track, buffer/cache and server-rendered subtitles are staged: closing the panel
with Circle applies them automatically, restarting the stream at the same
position. Triangle/Start/Select close the panel and apply too. Square inside a
panel discards pending changes, and the Video panel also has **Apply & restart
at MM:SS**.

**Volume boost** is live and persisted: the PSP output already runs at the
hardware volume ceiling, so this adds digital gain to the decoded PCM (high
settings can clip loud material). While a film plays, Up/Down change it by 3 dB
up to +18 dB and the deck shows the new level.

When WireGuard is enabled the header carries a small `VPN` chip: green dot when
the tunnel is up, amber while connecting or down, red on error. It is hidden
when the VPN is off. A dropped link during playback shows a small Wi-Fi glyph in
the top-right corner instead of covering the picture.

A series opens with **Play Next** (the next-up episode, or the first episode
when nothing is unwatched) and a row of season posters; picking a season opens
that season's page with its episodes listed underneath. Long descriptions open
in a full-height popup; up/down scroll when they do not fit.

When the episode Play Next would start is partly watched, **Start over** sits
beside it and begins from the beginning. Movies and episodes show the same pair:
**Resume** is the default, **Start over** ignores the saved position. Start over
only appears while there is a position to skip, and the selection stays on
Resume.

## Update check

Settings → System → **Software update** compares the installed version with a
plain-HTTP manifest (`update.txt` next to the EBOOT, or the `update_url`
setting). A newer build shows its release notes and downloads to
`EBOOT.PBP.new` or `aglantha-psp.zip`; the running EBOOT is never replaced.
GitHub's releases API is HTTPS-only and cannot be used until TLS (ACC-1) exists.
See [`UPDATE.md`](UPDATE.md) for the manifest format and install steps.

## Support bundle

Settings → System → **Export support bundle**, or Square on the Diagnostics
page, writes `aglantha-support.txt` next to the EBOOT. It contains the app and
server versions, platform and build information, the random install device id
(not the WLAN MAC), free/largest RAM, heap peak, frame statistics, network and
VPN state, poster/playback cache sizes and the selected preferences. Passwords,
the session token, the MAC and authenticated URLs are never written. The log
tail is attached only when logging is enabled. The file is written by the
network worker, so the UI keeps running while the card is busy.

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
