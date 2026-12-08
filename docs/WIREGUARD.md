# Remote access with WireGuard

The PSP has no system-wide VPN. Aglantha contains a userspace WireGuard client
and a small TCP/IP stack, so only the app's Jellyfin traffic goes through the
tunnel; the rest of the console is unaffected.

## What you need

- A WireGuard server or router, with a peer for the PSP and UDP reachable from
  the internet.
- The server peer's public key, endpoint (`host:port`) and, optionally, a
  preshared key.
- An IPv4 endpoint. The PSP socket API cannot use IPv6.
- A Jellyfin address that is reachable through the tunnel.

## Setup

1. Create a peer for the PSP on the server, or export a config from a desktop
   WireGuard client and change its keys.
2. Save the config as `ms0:/PSP/GAME/AGLANTHA/wireguard.conf`. On the host,
   set `WIREGUARD_CONFIG` instead. Never commit the real file.
3. Connect Wi-Fi once. The app remembers the access point and its PSP profile
   number; later boots connect it directly. If you want to force a profile, set
   `network_profile=<number>` in `settings.txt` (0 means “ask/remember”).
4. Open **Settings → Network → VPN (WireGuard)** and turn it **On**.
5. Open **VPN details** and check the public key. Add that key to the server
   peer, with the same preshared key if you use one.

A minimal `wireguard.conf`:

```ini
[Interface]
PrivateKey = <PSP private key>
Address = 10.8.0.2/24
DNS = 10.8.0.1

[Peer]
PublicKey = <server public key>
Endpoint = vpn.example.net:51820
AllowedIPs = 0.0.0.0/0
PersistentKeepalive = 25
```

A peer with a preshared key and a restricted route:

```ini
[Peer]
PublicKey = <server public key>
PresharedKey = <shared key>
Endpoint = 203.0.113.10:51820
AllowedIPs = 10.8.0.0/24, 192.168.88.0/24
PersistentKeepalive = 25
```

Multiple `[Peer]` sections, several `Address`/`DNS` values, `MTU`,
`ListenPort` and the usual wg-quick keys are accepted. Endpoint host names are
resolved through the PSP's normal DNS before the tunnel comes up. `AllowedIPs`
controls which addresses use the tunnel.

## The VPN page

**Settings → Network → VPN details** shows the connection state, endpoint,
handshake age, RX/TX totals and rates, per-peer state, drop counters and the
public key.

- **Triangle** runs a real HTTP connection test through the tunnel.
- **Square** retries the handshake.
- The config is read at startup and when the VPN is turned on.

## Troubleshooting a silent handshake

If the page stays at “Handshaking” and nothing arrives back:

1. **UDP is allowed.** WireGuard uses UDP only; guest Wi-Fi and firewalls often
   drop it.
2. **The public key matches.** A server silently ignores an unknown key.
3. **The endpoint is current.** Check the server's address, port and port
   forwarding.
4. **Same-LAN tests need NAT loopback.** Use the server's LAN address while
   testing at home.
5. **Reset a stuck peer.** Some routers keep an old endpoint; disable and
   re-enable the peer or interface.

A PSP clock reset to 2000 can also be rejected by a peer until the clock is set
or the server peer is recreated. Aglantha persists the highest handshake
timestamp in `vpn.ts`, so restarts stay ahead even when the clock is wrong.

## Security and limits

The private key and preshared key are stored in clear text in
`wireguard.conf` on the Memory Stick. Use a dedicated peer and revoke it if the
card is lost. The tunnel carries only Aglantha; it cannot protect other PSP
apps. Outer IPv6 is not available from a user-mode EBOOT, and the client routes
IPv4 only.
