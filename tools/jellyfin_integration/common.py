# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared constants and connection configuration parsing."""
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FORBIDDEN_LOG = [
    r"out of memory",
    r"no memory for",
    r"\boom\b",
    r"cannot reserve .*decoder",
    r"allocation failed",
    r"playback failed",
    r"playback interrupted",
    r"invalid video stream",
    r"stream: .* failed",
    r"video: .* failed",
    r"video: open failed",
    r"memory: .* failed",
    r"decoder .* failed",
    r"local track unavailable",
    r"feed buffer unavailable",
    r"cache: cannot open",
    r"cache: writes failed",
]

HOME_ITEMS = 16
IMAGE_SUBTITLE_CODECS = {
    "pgs", "pgssub", "hdmv_pgs_subtitle", "dvdsub", "dvd_subtitle",
    "dvbsub", "dvb_subtitle", "vobsub", "xsub",
}

def usage_error(msg):
    print("error: %s\n" % msg, file=sys.stderr)
    print(
        "usage:\n"
        "  JELLYFIN_HOST=<host> JELLYFIN_PORT=8096 JELLYFIN_USER=<user> "
        "JELLYFIN_PASSWORD=<password> \\\n"
        "    tools/real_jellyfin_integration.py [--data DIR] [--out DIR]\n"
        "\n"
        "Optional environment: JELLYFIN_URL=http://host:port[/path], "
        "JELLYFIN_CONNECTION_FILE=path/to/jellyfin.txt.\n"
        "Do not commit credentials or connection files.",
        file=sys.stderr,
    )
    return 2


def read_connection_file(path):
    cfg = {}
    p = Path(path)
    if not p.exists():
        raise SystemExit("error: connection file not found: %s" % path)
    for raw in p.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        cfg[key.strip().lower()] = value.strip()
    return cfg


def bracket_host(host):
    return "[%s]" % host if ":" in host and not host.startswith("[") else host


def parse_host_value(value, port_override):
    """Mirrors pf_conn_set_url for bare host, host:port or http(s) URL."""
    text = (value or "").strip()
    if not text:
        raise ValueError("empty server address")
    scheme = "http"
    port = 8096
    rest = text
    if rest.startswith("https://"):
        scheme = "https"
        port = 443
        rest = rest[8:]
    elif rest.startswith("http://"):
        rest = rest[7:]
    base_path = ""
    slash = rest.find("/")
    if slash >= 0:
        base_path = rest[slash:]
        rest = rest[:slash]
    host = rest
    if rest.startswith("["):
        rb = rest.find("]")
        if rb < 0:
            raise ValueError("bad IPv6 server address")
        host = rest[1:rb]
        tail = rest[rb + 1:]
        if tail.startswith(":"):
            port = int(tail[1:])
    else:
        if rest.count(":") == 1:
            host, ptext = rest.rsplit(":", 1)
            port = int(ptext)
    if port_override not in (None, ""):
        port = int(port_override)
    if not host or port <= 0 or port > 65535:
        raise ValueError("bad server address: %s" % value)
    if base_path.endswith("/"):
        base_path = base_path.rstrip("/")
    return scheme, host, port, base_path


class Config:
    def __init__(self, host, port, base_path, scheme, user, password):
        self.host = host
        self.port = port
        self.base_path = base_path
        self.scheme = scheme
        self.user = user
        self.password = password

    @property
    def base_url(self):
        return "%s://%s:%d%s" % (
            self.scheme, bracket_host(self.host), self.port, self.base_path
        )

    @property
    def sim_host_url(self):
        return "%s://%s:%d%s" % (
            self.scheme, bracket_host(self.host), self.port, self.base_path
        )


def resolve_config(args):
    env = os.environ
    file_cfg = {}
    conn_path = args.connection_file or env.get("JELLYFIN_CONNECTION_FILE")
    if conn_path:
        file_cfg = read_connection_file(conn_path)

    def pick(*vals):
        for v in vals:
            if v is not None and v != "":
                return v
        return None

    host_value = pick(
        env.get("JELLYFIN_HOST"),
        env.get("JELLYFIN_URL"),
        file_cfg.get("host"),
        file_cfg.get("url"),
        file_cfg.get("server"),
    )
    port_value = pick(env.get("JELLYFIN_PORT"), file_cfg.get("port"))
    user = pick(env.get("JELLYFIN_USER"), file_cfg.get("user"),
                file_cfg.get("username"))
    password = pick(env.get("JELLYFIN_PASSWORD"), file_cfg.get("password"),
                    file_cfg.get("pw"))
    if not host_value:
        return None, usage_error("JELLYFIN_HOST is not set")
    if not user:
        return None, usage_error("JELLYFIN_USER is not set")
    if password is None:
        return None, usage_error("JELLYFIN_PASSWORD is not set")
    try:
        scheme, host, port, base_path = parse_host_value(host_value, port_value)
    except (ValueError, TypeError) as exc:
        return None, usage_error("invalid server address: %s" % exc)
    if scheme != "http":
        return None, usage_error(
            "the host simulator's TLS port is a stub; use plain http://"
        )
    return Config(host, port, base_path, scheme, user, password), 0
