#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Local WireGuard handshake/transport peer for aglantha tests.

Generates a fresh keypair and config, then acts as a WireGuard responder on a
loopback UDP port.  It verifies the initiator handshake, replies, decrypts the
first transport packet, sends one test IP packet back, and exits.
"""
import argparse
import base64
import hashlib
import os
import socket
import struct
import sys
import time

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

CONSTRUCTION = b"Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s"
IDENTIFIER = b"WireGuard v1 zx2c4 Jason@zx2c4.com"
LABEL_MAC1 = b"mac1----"


def H(*parts):
    h = hashlib.blake2s()
    for p in parts:
        h.update(p)
    return h.digest()


def MAC(key, data, n=16):
    return hashlib.blake2s(data, digest_size=n, key=key).digest()


def HMAC(key, data):
    if len(key) > 64:
        key = hashlib.blake2s(key).digest()
    key = key.ljust(64, b"\x00")
    ipad = bytes(x ^ 0x36 for x in key)
    opad = bytes(x ^ 0x5c for x in key)
    return hashlib.blake2s(opad + hashlib.blake2s(ipad + data).digest()).digest()


def KDF(key, data, counter, n=32):
    secret = HMAC(key, data)
    t = HMAC(secret, b"\x01")
    if counter >= 2:
        t = HMAC(secret, t + b"\x02")
    if counter >= 3:
        t = HMAC(secret, t + b"\x03")
    return t[:n]


def KDF2(key, data):
    secret = HMAC(key, data)
    one = HMAC(secret, b"\x01")
    two = HMAC(secret, one + b"\x02")
    return one, two


def dh(priv, pub_bytes):
    from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PublicKey
    return priv.exchange(X25519PublicKey.from_public_bytes(pub_bytes))


def aead_encrypt(key, counter, plain, ad):
    nonce = b"\x00" * 4 + struct.pack("<Q", counter)
    return ChaCha20Poly1305(key).encrypt(nonce, plain, ad)


def aead_decrypt(key, counter, data, ad):
    nonce = b"\x00" * 4 + struct.pack("<Q", counter)
    return ChaCha20Poly1305(key).decrypt(nonce, data, ad)


def b64(b):
    return base64.b64encode(b).decode()


def ip_checksum(data):
    if len(data) % 2:
        data += b"\x00"
    total = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (~total) & 0xFFFF


def tcp_segment(src_ip, dst_ip, src_port, dst_port, seq, ack, flags, payload=b""):
    offset = 5 << 12
    tcp = struct.pack("!HHIIHHHH", src_port, dst_port, seq, ack, offset | flags,
                      65535, 0, 0)
    pseudo = src_ip + dst_ip + b"\x00\x06" + struct.pack("!H", len(tcp) + len(payload))
    chk = ip_checksum(pseudo + tcp + payload)
    tcp = tcp[:16] + struct.pack("!H", chk) + tcp[18:]
    total = 20 + len(tcp) + len(payload)
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, total, 0x4242, 0x4000, 64, 6, 0,
                     src_ip, dst_ip)
    ip = ip[:10] + struct.pack("!H", ip_checksum(ip)) + ip[12:]
    return ip + tcp + payload


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=51899)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--http-port", type=int, default=80)
    ap.add_argument("--config-out", default="/tmp/wg-local.conf")
    ap.add_argument("--timeout", type=float, default=15.0)
    ap.add_argument("--idle-keepalive", action="store_true")
    args = ap.parse_args()

    srv_priv = X25519PrivateKey.generate()
    srv_pub = srv_priv.public_key().public_bytes_raw()
    cli_priv = X25519PrivateKey.generate()
    cli_pub = cli_priv.public_key().public_bytes_raw()
    psk = b"\x00" * 32

    with open(args.config_out, "w") as f:
        f.write("[Interface]\n")
        f.write("PrivateKey = %s\n" % b64(cli_priv.private_bytes_raw()))
        f.write("Address = 10.8.0.2/24\n")
        f.write("[Peer]\n")
        f.write("PublicKey = %s\n" % b64(srv_pub))
        f.write("Endpoint = 127.0.0.1:%d\n" % args.port)
        f.write("AllowedIPs = 0.0.0.0/0\n")
        f.write("PersistentKeepalive = 3\n")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((args.bind, args.port))
    sock.settimeout(args.timeout)
    print("peer: waiting on %d; config %s" % (args.port, args.config_out), flush=True)

    while True:
        msg, addr = sock.recvfrom(2048)
        if len(msg) == 148 and struct.unpack("<I", msg[:4])[0] == 1:
            break
        print("peer: ignoring packet len=%d type=%s from=%s" %
              (len(msg), struct.unpack("<I", msg[:4])[0] if len(msg) >= 4 else "?",
               addr), flush=True)
    init_idx = struct.unpack("<I", msg[4:8])[0]
    init_eph = msg[8:40]
    enc_static = msg[40:88]
    enc_ts = msg[88:116]
    h = H(CONSTRUCTION)
    c = h
    h = H(h, IDENTIFIER)
    h = H(h, srv_pub)
    h = H(h, init_eph)
    c = KDF(c, init_eph, 1)
    c, key = KDF2(c, dh(srv_priv, init_eph))
    try:
        cli_static = aead_decrypt(key, 0, enc_static, h)
    except Exception as e:
        print("peer: static decrypt failed:", e, flush=True)
        return 1
    h = H(h, enc_static)
    c, key = KDF2(c, dh(srv_priv, cli_static))
    try:
        ts = aead_decrypt(key, 0, enc_ts, h)
    except Exception as e:
        print("peer: timestamp decrypt failed:", e, flush=True)
        return 1
    h = H(h, enc_ts)
    if cli_static != cli_pub:
        print("peer: decrypted client static key mismatch", flush=True)
        return 1
    mac_key = H(LABEL_MAC1, srv_pub)
    if MAC(mac_key, msg[:116]) != msg[116:132]:
        print("peer: initiation mac1 mismatch", flush=True)
        return 1

    eph_r = X25519PrivateKey.generate()
    eph_r_pub = eph_r.public_key().public_bytes_raw()
    resp_idx = int.from_bytes(os.urandom(4), "little")
    h = H(h, eph_r_pub)
    c = KDF(c, eph_r_pub, 1)
    c, key = KDF2(c, dh(eph_r, init_eph))
    c, key = KDF2(c, dh(eph_r, cli_static))
    nc, tau, k = KDF(c, psk, 1), KDF(c, psk, 2), KDF(c, psk, 3)
    h = H(h, tau)
    empty = aead_encrypt(k, 0, b"", h)
    h = H(h, empty)
    send_key = KDF(nc, b"", 2)
    recv_key = KDF(nc, b"", 1)
    resp = bytearray()
    resp += struct.pack("<I", 2)
    resp += struct.pack("<I", resp_idx)
    resp += struct.pack("<I", init_idx)
    resp += eph_r_pub
    resp += empty
    resp += b"\x00" * 16
    resp += b"\x00" * 16
    mac_key_r = H(LABEL_MAC1, cli_static)
    resp[60:76] = MAC(mac_key_r, bytes(resp[:60]))
    sock.sendto(bytes(resp), addr)
    print("peer: handshake response sent", flush=True)

    # First transport packet should be the client's keepalive.
    msg, addr = sock.recvfrom(2048)
    if len(msg) < 32 or struct.unpack("<I", msg[:4])[0] != 4:
        print("peer: no transport packet", len(msg), flush=True)
        return 1
    ctr = struct.unpack("<Q", msg[8:16])[0]
    try:
        plain = aead_decrypt(recv_key, ctr, msg[16:], b"")
    except Exception as e:
        print("peer: transport decrypt failed:", e, flush=True)
        return 1
    print("peer: keepalive decrypted (%d bytes, counter %d)" % (len(plain), ctr), flush=True)
    if args.idle_keepalive:
        sock.settimeout(1.0)
        deadline = time.time() + args.timeout
        while time.time() < deadline:
            try:
                msg, addr = sock.recvfrom(2048)
            except socket.timeout:
                continue
            if len(msg) != 32 or struct.unpack("<I", msg[:4])[0] != 4:
                continue
            ctr = struct.unpack("<Q", msg[8:16])[0]
            try:
                plain = aead_decrypt(recv_key, ctr, msg[16:], b"")
            except Exception:
                continue
            if not plain:
                print("peer: idle keepalive decrypted", flush=True)
                return 0
        print("peer: idle keepalive missing", flush=True)
        return 1

    # Serve one HTTP request over TCP inside the tunnel.
    server_ip = bytes([10, 6, 0, 1])
    client_port = None
    client_ip = None
    client_seq = 0
    server_seq = int.from_bytes(os.urandom(4), "big")
    request = b""
    responded = False
    deadline = time.time() + 15.0
    sock.settimeout(1.0)
    tx_counter = 0

    def send_ip(ip_packet):
        nonlocal tx_counter
        pkt = struct.pack("<I", 4) + struct.pack("<I", init_idx)
        pkt += struct.pack("<Q", tx_counter)
        pkt += aead_encrypt(send_key, tx_counter, ip_packet, b"")
        tx_counter += 1
        sock.sendto(pkt, addr)

    while time.time() < deadline and not responded:
        try:
            msg, addr = sock.recvfrom(2048)
        except socket.timeout:
            continue
        if len(msg) < 32 or struct.unpack("<I", msg[:4])[0] != 4:
            continue
        ctr = struct.unpack("<Q", msg[8:16])[0]
        try:
            ip = aead_decrypt(recv_key, ctr, msg[16:], b"")
        except Exception as e:
            print("peer: transport decrypt failed:", e, flush=True)
            continue
        if len(ip) < 40 or ip[9] != 6:
            continue
        ihl = (ip[0] & 15) * 4
        src = ip[12:16]
        dst = ip[16:20]
        tcp = ip[ihl:]
        sport, dport, seq, ack, off_flags, win, chk, urg = struct.unpack("!HHIIHHHH", tcp[:20])
        flags = off_flags & 0x1FF
        toff = (off_flags >> 12) * 4
        payload = tcp[toff:]
        if dport != args.http_port:
            continue
        client_ip = src
        client_port = sport
        if flags & 0x02:  # SYN
            client_seq = seq + 1
            synack = tcp_segment(server_ip, client_ip, args.http_port, sport,
                                 server_seq, client_seq, 0x12)
            send_ip(synack)
            server_seq += 1
            print("peer: SYN-ACK", flush=True)
            continue
        if payload:
            request += payload
            client_seq = seq + len(payload)
            # ACK the data
            ackseg = tcp_segment(server_ip, client_ip, args.http_port, sport,
                                 server_seq, client_seq, 0x10)
            send_ip(ackseg)
            if b"\r\n\r\n" in request and not responded:
                body = b'{"ServerName":"VPN Peer","ProductName":"Jellyfin Server","Version":"test"}'
                resp = (b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        b"Content-Length: " + str(len(body)).encode() +
                        b"\r\nConnection: close\r\n\r\n" + body)
                seg = tcp_segment(server_ip, client_ip, args.http_port, sport,
                                  server_seq, client_seq, 0x19, resp)
                send_ip(seg)
                server_seq += len(resp) + 1
                responded = True
                print("peer: HTTP response sent (%d bytes)" % len(resp), flush=True)
    time.sleep(1.0)
    return 0 if responded else 1


if __name__ == "__main__":
    sys.exit(main())
