# Remote access with WireGuard

The PSP has no system-wide VPN. Aglantha contains a userspace WireGuard client
plus an lwIP TCP/IP stack; only the app's Jellyfin traffic goes through the
tunnel, not the rest of the PSP.

The client implements the WireGuard initiator protocol: Noise IKpsk2, optional
preshared key, cookie replies/MAC2, keypair rotation with a previous key, a
2048-bit replay window, per-peer AllowedIPs (including ingress filtering),
persistent keepalive, endpoint roaming, transport padding and the standard
rekey/expiry timers. The configuration parser supports multiple peers, multiple
interface addresses, multiple DNS servers, MTU, ListenPort and the wg-quick
options that make sense without a shell. The public key is shown on the VPN page
so it can be registered on the server.

## Setup

1. Export a WireGuard config from your desktop client, or create a dedicated
   peer for the PSP on the server. Use an IPv4 endpoint and a Jellyfin address
   reachable through the tunnel.
2. Save it as `ms0:/PSP/GAME/AGLANTHA/wireguard.conf` (or point `WIREGUARD_CONFIG`
   at it on the host). See `wireguard.example.conf`; never commit the real file.
3. Either set `network_profile` in `settings.txt` to the PSP APCTL profile
   number for your VPN access point (for example `network_profile=3`) to skip
   the Wi-Fi selection dialog, or leave it `0`: the dialog then appears on
   startup and the slot you pick is saved for the next launch.
4. In Settings → Network set **VPN (WireGuard)** to **On**. The **VPN** page
   (Status / Peers / Traffic / Config, Triangle opens the connection test,
   Square retries the handshake) shows the endpoint, handshake age, RX/TX
   totals and rates, per-peer state, drop counters and the public key.
5. The endpoint must be the current public IP/DDNS and UDP port of the
   WireGuard server; port forwarding must be in place. The server peer must
   contain this device's public key (shown on the VPN page) and the same PSK.

The private and preshared keys remain in clear text in `wireguard.conf` on the
Memory Stick; revoke the peer if the card is lost.

## Handshake timestamps

WireGuard rejects an initiation unless its TAI64N timestamp is strictly greater
than the last one accepted for that peer, so a client clock that goes backwards
locks the peer out until the server restarts. Aglantha therefore persists a TAI64N
*ceiling* in `vpn.state.a`/`vpn.state.b`: every timestamp sent is below the
saved value, and the ceiling is extended a few minutes ahead before a packet can
cross it. A battery pull or forced exit cannot replay a timestamp, and a reset
PSP RTC still produces a monotonic value. Failed retries step the timestamp
forward (1 h, 2 h, … up to 24 h per attempt) to repair a ceiling that is somehow
behind the server; WireGuard accepts future timestamps.

## Limits

The PSP has no user-accessible cryptographic RNG, so the client mixes the
entropy it can get and hashes it. Outer IPv6 endpoints are impossible from a
user-mode EBOOT because `sceNetInet` has no `AF_INET6`; the current lwIP build
routes IPv4 only, so inner IPv6 is not available either. Playback and stream
fetches go through the tunnel like every other request.
