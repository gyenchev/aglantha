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

## Socket and retries

The UDP socket is opened once per tunnel, not per retry. It binds `ListenPort`
when the config sets one (otherwise an ephemeral port) and is kept until the
Wi-Fi link changes or a hard UDP error occurs, like the official clients.
Retries reuse the same socket and source port. A link transition is detected
with an APCTL generation counter, so a short drop between two pump calls is
not missed. Reopening the socket replaces the path, not the session: the live
keypair keeps carrying traffic until the new handshake completes, so a
momentary blip does not reset the status to handshaking or drop the UI back to
a loading state.

## Lifecycle and lanes

The VPN pump thread owns start/stop and the handshake timers. The API lane only
observes the tunnel, so a toggle updates the desired state immediately and is
applied on the next pump pass (about 20 ms) even while a Jellyfin request is in
flight. The request path yields the tunnel lock around its waits, so a request
cannot starve the lifecycle. GitHub update checks, downloads and issue reports
run on their own lane with `no_vpn`, so they never queue behind Jellyfin and
never enter the tunnel.

## Handshake timestamps

The initiation carries the TAI64N form of the wall clock, like the official
clients. The peer keeps the greatest timestamp it has seen and rejects anything
not greater, so the PSP clock must be roughly correct: a clock reset to 2000 is
refused until it is set (or the server peer is recreated). The highest
timestamp sent is persisted in `vpn.ts` and seeds the next tunnel, so a toggle
or restart cannot reuse a value the peer already accepted. Responders accept
future timestamps, so a clock that is simply ahead is not a rejection cause by
itself. The `vpn.state.a`/`vpn.state.b` ceiling used by earlier builds is
ignored and removed on startup.

## Troubleshooting a silent handshake

When the VPN page stays at "Handshaking" and the log shows `wg: initiation
peer ...` with no `diag: rx` lines, the console is sending but nothing comes
back. After 30 s the VPN line changes to `No reply from the VPN endpoint`
instead of waiting forever. Check, in this order:

1. **UDP to the endpoint is allowed.** WireGuard is UDP only. A guest Wi-Fi or
   firewall that drops outbound UDP looks exactly like this.
2. **The peer public key on the server matches the key shown on the VPN page.**
   An unknown key is dropped silently.
3. **The endpoint address and port are the server's current ones.** A changed
   ISP address, a moved listen port or a port forward to the wrong host also
   produces silence.
4. **Same-LAN testing needs NAT loopback.** If the console and the server are on
   the same network and the endpoint is the router's public IP, the packet has
   to hairpin back in; use the server's LAN address while testing at home.
5. **Reset a stuck peer on the server.** RouterOS can hold a peer's
   `current-endpoint-address` from an old network and keep answering there;
   disabling and re-enabling the peer (or the WireGuard interface) clears it.

A timestamp does not explain silence. Every mainstream client sends the current
wall clock, every responder only rejects a timestamp that is not greater than
the last one it stored for that peer, and a future timestamp is accepted.
Aglantha now does the same; it no longer persists a timestamp across restarts.

## Limits

The PSP has no user-accessible cryptographic RNG, so the client mixes the
entropy it can get and hashes it. Outer IPv6 endpoints are impossible from a
user-mode EBOOT because `sceNetInet` has no `AF_INET6`; the current lwIP build
routes IPv4 only, so inner IPv6 is not available either. Playback and stream
fetches go through the tunnel like every other request.
