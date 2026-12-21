#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""End-to-end integration suite against a real Jellyfin server.

Runs the host simulator (same portable app/UI as the PSP) with the opt-in
AGLANTHA_HOST_VIDEO=1 playback seam, drives it from sign-in through browsing,
real HLS playback, pause/resume, stop/cleanup, Settings and Diagnostics, and
checks state dumps, screenshots, logs and memory accounting.

Server credentials come from the environment (or a connection file):
  JELLYFIN_HOST, JELLYFIN_PORT, JELLYFIN_USER, JELLYFIN_PASSWORD
Optional: JELLYFIN_URL, JELLYFIN_CONNECTION_FILE or --connection-file PATH.
Nothing is written to the repository; artifacts stay in the output directory.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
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
]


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


class JellyfinAPI:
    def __init__(self, cfg):
        self.cfg = cfg
        self.token = None
        self.user_id = None

    def request(self, method, path, body=None, auth=True, timeout=45):
        url = self.cfg.base_url + path
        headers = {"Accept": "application/json"}
        if body is not None:
            data = json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"
        else:
            data = None
        if auth:
            if self.token:
                headers["Authorization"] = (
                    'MediaBrowser Token="%s", Client="Aglantha Integration", '
                    'Device="Host simulator", DeviceId="aglantha-integration", '
                    'Version="integration"' % self.token
                )
            else:
                headers["Authorization"] = (
                    'MediaBrowser Client="Aglantha Integration", '
                    'Device="Host simulator", DeviceId="aglantha-integration", '
                    'Version="integration"'
                )
        req = urllib.request.Request(url, data=data, headers=headers,
                                     method=method)
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                raw = resp.read()
                if not raw:
                    return None
                return json.loads(raw.decode("utf-8"))
        except urllib.error.HTTPError as exc:
            detail = exc.read(300).decode("utf-8", "replace")
            raise RuntimeError("%s %s -> HTTP %d %s" %
                               (method, path, exc.code, detail.strip()))
        except urllib.error.URLError as exc:
            raise RuntimeError("%s %s -> %s" % (method, path, exc.reason))

    def get(self, path):
        return self.request("GET", path)

    def post(self, path, body):
        return self.request("POST", path, body=body)

    def authenticate(self):
        self.user_id = None
        self.token = None
        data = self.post("/Users/AuthenticateByName",
                         {"Username": self.cfg.user, "Pw": self.cfg.password})
        if not data or not data.get("AccessToken"):
            raise RuntimeError("Jellyfin returned no access token")
        self.token = data["AccessToken"]
        user = data.get("User") or {}
        self.user_id = user.get("Id")
        if not self.user_id:
            raise RuntimeError("Jellyfin returned no user id")
        return data


def supported_view(view):
    ct = (view.get("CollectionType") or "").lower()
    if ct in ("movies", "tvshows", "boxsets", "playlists", "music", "books",
              "podcasts"):
        return True
    if ct in ("photos", "livetv"):
        return False
    name = (view.get("Name") or "").lower()
    if "live tv" in name or "recordings" in name:
        return False
    return True


def library_include(collection):
    ct = (collection or "").lower()
    if ct == "movies":
        return "Movie"
    if ct == "tvshows":
        return "Series"
    if ct == "boxsets":
        return "BoxSet"
    if ct in ("music", "books", "podcasts", "playlists"):
        return None
    return "Movie,Series,Episode,Video,BoxSet"


def has_playable_video(detail):
    if not detail:
        return False
    sources = detail.get("MediaSources") or []
    if not sources:
        return False
    for src in sources:
        streams = src.get("MediaStreams") or detail.get("MediaStreams") or []
        if any((s.get("Type") or "").lower() == "video" for s in streams):
            return True
    return False


def discover(api, cfg):
    public = api.get("/System/Info/Public")
    if not public or not public.get("ServerName"):
        raise RuntimeError("not a Jellyfin public-info response")
    server_name = public.get("ServerName", "")
    server_version = public.get("Version", "")
    auth = api.authenticate()
    auth_user = (auth.get("User") or {}).get("Name") or cfg.user

    views = (api.get("/Users/%s/Views?EnableTotalRecordCount=false" %
                     api.user_id) or {}).get("Items") or []
    libraries = [v for v in views if supported_view(v)]
    if not libraries:
        raise RuntimeError("server has no supported libraries for this user")
    libraries = libraries[:16]

    chosen = None
    for lib_index, lib in enumerate(libraries):
        include = library_include(lib.get("CollectionType"))
        if not include:
            continue
        params = urllib.parse.urlencode([
            ("ParentId", lib.get("Id", "")),
            ("Recursive", "true"),
            ("IncludeItemTypes", include),
            ("Fields", "Overview,DateCreated,PrimaryImageAspectRatio"),
            ("ImageTypeLimit", "1"),
            ("EnableImageTypes", "Primary"),
            ("EnableUserData", "true"),
            ("EnableTotalRecordCount", "true"),
            ("StartIndex", "0"),
            ("Limit", "96"),
            ("SortBy", "SortName"),
            ("SortOrder", "Ascending"),
        ])
        listing = api.get("/Users/%s/Items?%s" % (api.user_id, params)) or {}
        items = listing.get("Items") or []
        total = listing.get("TotalRecordCount", len(items))
        for item_index, item in enumerate(items):
            if item.get("Type") not in ("Movie", "Episode", "Video"):
                continue
            detail_path = "/Users/%s/Items/%s?Fields=%s" % (
                api.user_id,
                urllib.parse.quote(item.get("Id", "")),
                urllib.parse.quote("Overview,MediaSources,MediaStreams,Chapters"),
            )
            detail = api.get(detail_path)
            if not has_playable_video(detail):
                continue
            user_data = detail.get("UserData") or item.get("UserData") or {}
            chosen = {
                "library_index": lib_index,
                "library": lib,
                "include": include,
                "item_index": item_index,
                "item_id": item.get("Id", ""),
                "item_name": detail.get("Name") or item.get("Name", ""),
                "item_total": total,
                "resume_ticks": int(user_data.get("PlaybackPositionTicks") or 0),
                "item_count": len(items),
            }
            break
        if chosen:
            break
    if not chosen:
        raise RuntimeError(
            "no playable Movie/Episode/Video was found in the first 96 items "
            "of the supported libraries"
        )
    return {
        "server_name": server_name,
        "server_version": server_version,
        "auth_user": auth_user,
        "libraries": libraries,
        "chosen": chosen,
    }


def build_script(meta):
    chosen = meta["chosen"]
    lines = [
        "# generated by tools/real_jellyfin_integration.py",
        "waitfor home.loaded=1 60000",
        "assert auth.loaded=1",
        "assert connection.token=1",
        "assert home.libraries>0",
        "assert home.sections>0",
        "shot 01-home.ppm",
        "state state-home.txt",
    ]
    for _ in range(chosen["library_index"]):
        lines.append("tap right")
    lines += [
        "tap cross",
        "waitfor library.loaded=1 30000",
        "assert library.items>0",
        "shot 02-library.ppm",
        "state state-library.txt",
    ]
    item_index = chosen["item_index"]
    for _ in range(item_index % 6):
        lines.append("tap right")
    for _ in range(item_index // 6):
        lines.append("tap down")
    lines += [
        "tap cross",
        "waitfor detail.loaded=1 30000",
        "assert detail.tracks>0",
        "assert detail.actions>0",
        "shot 03-detail.ppm",
        "state state-detail.txt",
        "tap cross",
    ]
    if chosen["resume_ticks"] > 0:
        lines += [
            "wait 5",
            "tap down",
            "wait 2",
            "tap cross",
        ]
    lines += [
        "waitfor playback=playing 120000",
        "waitfor player.frames>0 30000",
        "assert decoder.reserved=1",
        "assert decoder.active=1",
        "assert large.decoder>0",
        "assert large.decoder<=limit.decoder",
        "assert large.video>0",
        "assert large.video<=limit.video",
        "assert large.total>0",
        "state state-player.txt",
        "shot 04-player.ppm",
        "tap triangle",
        "wait 2",
        "assert player.osd=1",
        "shot 05-player-osd.ppm",
        "tap cross",
        "wait 2",
        "assert player.paused=1",
        "state state-paused.txt",
        "wait 30",
        "assert player.paused=1",
        "state state-paused-late.txt",
        "tap cross",
        "wait 2",
        "assert player.paused=0",
        "tap circle",
        "wait 2",
        "assert player.osd=0",
        "wait 60",
        "state state-resumed.txt",
        "shot 06-player-resumed.ppm",
        "tap circle",
        "waitfor page=detail 5000",
        "waitfor detail.loaded=1 20000",
        "waitfor decoder.reserved=0 10000",
        "assert decoder.active=0",
        "waitfor large.video=0 20000",
        "assert large.decoder=0",
        "assert large.total=0",
        "state state-stopped.txt",
        "shot 07-detail-stopped.ppm",
        "tap select",
        "waitfor page=settings 5000",
        "assert settings.tab=0",
        "state state-settings-account.txt",
        "shot 08-settings-account.ppm",
        "tap r",
        "wait 3",
        "assert settings.tab=1",
        "state state-settings-network.txt",
        "tap r",
        "wait 3",
        "assert settings.tab=2",
        "state state-settings-library.txt",
        "tap r",
        "wait 3",
        "assert settings.tab=3",
        "state state-settings-playback.txt",
        "shot 09-settings-playback.ppm",
        "tap r",
        "wait 3",
        "assert settings.tab=4",
        "state state-settings-system.txt",
        "shot 10-settings-system.ppm",
    ]
    for _ in range(11):
        lines.append("tap down")
    lines += [
        "wait 2",
        "assert settings.focus=11",
        "tap cross",
        "waitfor page=diagnostics 5000",
        "wait 10",
        "state state-diagnostics.txt",
        "shot 11-diagnostics.ppm",
        "tap circle",
        "wait 5",
        "assert page=settings",
        "assert settings.focus=11",
        "tap down",
        "wait 2",
        "assert settings.focus=12",
        "tap cross",
        "wait 5",
    ]
    return "\n".join(lines) + "\n"


def read_state(path):
    data = {}
    in_log = False
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if raw.startswith("[recent log]"):
            in_log = True
            continue
        if in_log or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        data[key.strip()] = value.strip()
    return data


def read_ppm_info(path):
    data = path.read_bytes()
    if not data.startswith(b"P6"):
        raise ValueError("not a binary P6 PPM")
    fields = []
    i = 2
    while len(fields) < 3:
        while i < len(data) and data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b"#":
            while i < len(data) and data[i:i + 1] not in (b"\n", b""):
                i += 1
            continue
        j = i
        while j < len(data) and not data[j:j + 1].isspace():
            j += 1
        fields.append(int(data[i:j]))
        i = j
    i += 1
    w, h, maxval = fields
    pix = data[i:i + w * h * 3]
    if maxval != 255 or len(pix) != w * h * 3:
        raise ValueError("bad PPM payload")
    colors = set()
    step = max(1, len(pix) // 6000)
    for k in range(0, len(pix) - 2, step * 3):
        colors.add(pix[k:k + 3])
        if len(colors) > 8:
            break
    return w, h, len(colors)


class Checks:
    def __init__(self):
        self.passed = 0
        self.failed = []

    def ok(self, name, cond, detail=""):
        if cond:
            self.passed += 1
            print("  ok   %s" % name)
        else:
            self.failed.append((name, detail))
            print("  FAIL %s%s" % (name, (": " + detail) if detail else ""))

    def eq(self, states, state_name, key, expected, label=None):
        actual = states.get(state_name, {}).get(key)
        name = label or "%s.%s == %r" % (state_name, key, expected)
        self.ok(name, actual == str(expected),
                "expected %r, got %r" % (str(expected), actual))

    def nonempty(self, states, state_name, key):
        actual = states.get(state_name, {}).get(key)
        self.ok("%s.%s is set" % (state_name, key),
                bool(actual), "got %r" % (actual,))

    def empty(self, states, state_name, key):
        actual = states.get(state_name, {}).get(key)
        self.ok("%s.%s is empty" % (state_name, key),
                actual == "", "got %r" % (actual,))

    def gt(self, states, state_name, key, value):
        actual = states.get(state_name, {}).get(key)
        try:
            cond = int(actual) > int(value)
        except (TypeError, ValueError):
            cond = False
        self.ok("%s.%s > %s" % (state_name, key, value), cond,
                "got %r" % (actual,))

    def le(self, states, state_name, key, value):
        actual = states.get(state_name, {}).get(key)
        try:
            cond = int(actual) <= int(value)
        except (TypeError, ValueError):
            cond = False
        self.ok("%s.%s <= %s" % (state_name, key, value), cond,
                "got %r" % (actual,))

    def between(self, states, state_name, key, lo, hi):
        actual = states.get(state_name, {}).get(key)
        try:
            v = int(actual)
            cond = lo <= v <= hi
        except (TypeError, ValueError):
            cond = False
        self.ok("%s <= %s.%s <= %s" % (lo, state_name, key, hi), cond,
                "got %r" % (actual,))


def check_all(cfg, meta, states, out_dir, log_text, script_text,
              sim_stdout, sim_stderr):
    c = Checks()
    chosen = meta["chosen"]
    lib = chosen["library"]
    item_id = chosen["item_id"]
    item_name = chosen["item_name"]
    expected_libs = len(meta["libraries"])
    expected_include = chosen["include"]

    print("\n[session / home]")
    c.eq(states, "home", "page", "home")
    c.eq(states, "home", "page.load", "loaded")
    c.eq(states, "home", "auth", "loaded")
    c.eq(states, "home", "auth.loaded", "1")
    c.eq(states, "home", "connection.token", "1")
    c.empty(states, "home", "auth.error")
    c.eq(states, "home", "connection.host", cfg.host)
    c.eq(states, "home", "connection.port", cfg.port)
    c.eq(states, "home", "connection.user", cfg.user)
    c.eq(states, "home", "connection.server", meta["server_name"])
    c.eq(states, "home", "connection.version", meta["server_version"])
    c.eq(states, "home", "home.libraries", expected_libs)
    c.gt(states, "home", "home.sections", 0)
    c.eq(states, "home", "decoder.active", "0")
    c.eq(states, "home", "large.total", "0")

    print("\n[library / detail]")
    c.eq(states, "library", "page", "library")
    c.eq(states, "library", "page.load", "loaded")
    c.eq(states, "library", "page.title", lib.get("Name", ""))
    c.eq(states, "library", "library.loaded", "1")
    c.gt(states, "library", "library.items", 0)
    c.eq(states, "library", "library.total", chosen["item_total"])
    c.eq(states, "library", "detail.loaded", "0")
    c.eq(states, "detail", "page", "detail")
    c.eq(states, "detail", "page.load", "loaded")
    c.eq(states, "detail", "detail.loaded", "1")
    c.eq(states, "detail", "detail.id", item_id)
    detail_name = states["detail"].get("detail.name", "")
    c.ok("detail.name matches server item",
         bool(detail_name) and (detail_name == item_name or
                                item_name.startswith(detail_name)),
         "server=%r state=%r" % (item_name, detail_name))
    c.gt(states, "detail", "detail.tracks", 0)
    c.gt(states, "detail", "detail.actions", 0)

    print("\n[real playback]")
    c.eq(states, "player", "page", "player")
    c.eq(states, "player", "playback", "playing")
    c.eq(states, "player", "playback.load", "loaded")
    c.empty(states, "player", "playback.error")
    c.eq(states, "player", "player.item", item_id)
    c.eq(states, "player", "player.paused", "0")
    c.eq(states, "player", "player.report_active", "1")
    c.eq(states, "player", "player.report_started", "1")
    session = states["player"].get("player.session", "")
    c.ok("playback session id is real", bool(session) and session != "sim-session",
         "session=%r" % (session,))
    c.nonempty(states, "player", "player.media_source")
    c.gt(states, "player", "player.frames", 0)
    c.gt(states, "player", "player.position_ticks", 0)
    c.between(states, "player", "player.width", 1, 480)
    c.between(states, "player", "player.height", 1, 272)
    c.eq(states, "player", "decoder.reserved", "1")
    c.eq(states, "player", "decoder.active", "1")
    c.gt(states, "player", "large.decoder", 0)
    c.le(states, "player", "large.decoder", states["player"].get("limit.decoder"))
    c.gt(states, "player", "large.video", 0)
    c.le(states, "player", "large.video", states["player"].get("limit.video"))
    c.gt(states, "player", "large.total", 0)
    try:
        total = int(states["player"].get("large.total", "0"))
        parts = (int(states["player"].get("large.decoder", "0")) +
                 int(states["player"].get("large.video", "0")) +
                 int(states["player"].get("large.feed", "0")) +
                 int(states["player"].get("large.subtitle", "0")) +
                 int(states["player"].get("large.music", "0")))
        c.ok("large.total equals block sums", total == parts,
             "total=%d sum=%d" % (total, parts))
    except ValueError:
        c.ok("large.total equals block sums", False, "non-numeric")
    c.ok("server transcode/direct log matches session",
         bool(session) and ("session %s" % session) in log_text,
         "session=%r" % (session,))
    c.ok("log shows real playback request for item",
         ("item %s" % item_id) in log_text or ("playback: req" in log_text),
         "missing item %s in log" % item_id)
    c.ok("host video seam opened real stream",
         "video: host stream" in log_text and "video: playing" in log_text)

    print("\n[pause / resume]")
    c.eq(states, "paused", "player.paused", "1")
    c.eq(states, "paused", "player.osd", "1")
    c.eq(states, "paused", "playback", "playing")
    c.eq(states, "paused", "decoder.active", "1")
    c.eq(states, "paused-late", "player.paused", "1")
    c.eq(states, "paused-late", "player.frames",
         states["paused"].get("player.frames"))
    c.eq(states, "paused-late", "player.position_ms",
         states["paused"].get("player.position_ms"))
    c.eq(states, "resumed", "player.paused", "0")
    c.eq(states, "resumed", "player.osd", "0")
    c.eq(states, "resumed", "playback", "playing")
    c.eq(states, "resumed", "decoder.active", "1")
    try:
        f0 = int(states["paused"].get("player.frames", "0"))
        f1 = int(states["resumed"].get("player.frames", "0"))
        p0 = int(states["paused"].get("player.position_ticks", "0"))
        p1 = int(states["resumed"].get("player.position_ticks", "0"))
        c.ok("resume advances frames", f1 > f0, "%d -> %d" % (f0, f1))
        c.ok("resume advances position", p1 > p0, "%d -> %d" % (p0, p1))
    except ValueError:
        c.ok("resume advances playback", False, "non-numeric frames/ticks")

    print("\n[stop / memory cleanup]")
    c.eq(states, "stopped", "page", "detail")
    c.eq(states, "stopped", "detail.loaded", "1")
    c.eq(states, "stopped", "playback", "idle")
    c.empty(states, "stopped", "playback.error")
    c.eq(states, "stopped", "decoder.reserved", "0")
    c.eq(states, "stopped", "decoder.active", "0")
    c.eq(states, "stopped", "large.decoder", "0")
    c.eq(states, "stopped", "large.video", "0")
    c.eq(states, "stopped", "large.total", "0")
    c.eq(states, "stopped", "large.blocks", "0")
    c.eq(states, "stopped", "large.summary", "large 0 B")
    try:
        live_home = int(states["home"]["memory.heap.allocs"]) - int(
            states["home"]["memory.heap.frees"])
        live_stop = int(states["stopped"]["memory.heap.allocs"]) - int(
            states["stopped"]["memory.heap.frees"])
        c.ok("heap live allocations return to browsing baseline",
             live_stop <= live_home + 2,
             "home_live=%d stopped_live=%d" % (live_home, live_stop))
        c.gt(states, "stopped", "memory.heap.frees", 0)
    except (KeyError, ValueError):
        c.ok("heap accounting readable", False, "missing heap fields")

    print("\n[settings / diagnostics]")
    c.eq(states, "settings-account", "page", "settings")
    c.eq(states, "settings-account", "settings.tab", "0")
    c.eq(states, "settings-account", "connection.host", cfg.host)
    c.eq(states, "settings-account", "connection.port", cfg.port)
    c.eq(states, "settings-account", "connection.user", cfg.user)
    c.eq(states, "settings-account", "connection.server", meta["server_name"])
    c.eq(states, "settings-network", "settings.tab", "1")
    c.eq(states, "settings-library", "settings.tab", "2")
    c.eq(states, "settings-playback", "settings.tab", "3")
    c.eq(states, "settings-playback", "settings.bitrate", "1000")
    c.eq(states, "settings-playback", "settings.video_buffer", "ram")
    c.eq(states, "settings-playback", "settings.sub_render", "server")
    c.eq(states, "settings-playback", "settings.autoplay", "off")
    c.eq(states, "settings-playback", "settings.video_cache", "512")
    c.eq(states, "settings-system", "settings.tab", "4")
    c.eq(states, "settings-system", "settings.logging", "1")
    c.eq(states, "settings-system", "settings.cpu", "222")
    c.eq(states, "settings-system", "settings.debug_overlay", "0")
    c.eq(states, "settings-system", "settings.theme", "0")
    c.eq(states, "diagnostics", "page", "diagnostics")
    c.eq(states, "diagnostics", "page.title", "Diagnostics")
    c.eq(states, "diagnostics", "memory.free", 16 * 1024 * 1024)
    c.eq(states, "diagnostics", "memory.largest", 8 * 1024 * 1024)
    c.eq(states, "diagnostics", "memory.static", "0")
    c.gt(states, "diagnostics", "memory.heap.peak", 0)
    c.gt(states, "diagnostics", "memory.heap.current", 0)
    c.eq(states, "diagnostics", "large.total", "0")
    c.ok("diagnostics large-block summary present",
         states["diagnostics"].get("large.summary", "").startswith("large "),
         "summary=%r" % states["diagnostics"].get("large.summary"))
    c.eq(states, "diagnostics", "connection.host", cfg.host)
    c.eq(states, "diagnostics", "connection.user", cfg.user)
    c.eq(states, "diagnostics", "connection.server", meta["server_name"])

    print("\n[log / artifacts]")
    for state_name, state in states.items():
        c.empty(states, state_name, "page.error")
        c.empty(states, state_name, "playback.error")
        c.empty(states, state_name, "auth.error")
    bad_lines = []
    for pattern in FORBIDDEN_LOG:
        for m in re.finditer(pattern, log_text, re.IGNORECASE):
            start = log_text.rfind("\n", 0, m.start()) + 1
            end = log_text.find("\n", m.end())
            if end < 0:
                end = len(log_text)
            bad_lines.append(log_text[start:end].strip())
    bad_lines = sorted(set(bad_lines))
    c.ok("no allocation/playback failure strings in log",
         not bad_lines, "; ".join(bad_lines[:4]))
    c.ok("simulator exited cleanly",
         not sim_stderr.strip(), sim_stderr.strip()[:200])
    expected_shots = [
        "01-home.ppm", "02-library.ppm", "03-detail.ppm", "04-player.ppm",
        "05-player-osd.ppm", "06-player-resumed.ppm",
        "07-detail-stopped.ppm", "08-settings-account.ppm",
        "09-settings-playback.ppm", "10-settings-system.ppm",
        "11-diagnostics.ppm",
    ]
    for shot in expected_shots:
        path = out_dir / shot
        try:
            w, h, colors = read_ppm_info(path)
            ok = w == 480 and h == 272 and colors >= 1
            detail = "size=%dx%d colors=%d" % (w, h, colors)
        except Exception as exc:  # noqa: BLE001 - report any artifact error
            ok = False
            detail = str(exc)
        c.ok("screenshot %s valid" % shot, ok, detail)
    c.nonempty(states, "diagnostics", "log.enabled")
    c.eq(states, "diagnostics", "log.enabled", "1")
    return c


def save_logs(out_dir, data_dir, stdout_text, stderr_text, script_text):
    (out_dir / "script.txt").write_text(script_text, encoding="utf-8")
    (out_dir / "sim-stdout.log").write_text(stdout_text or "", encoding="utf-8")
    (out_dir / "sim-stderr.log").write_text(stderr_text or "", encoding="utf-8")
    src = data_dir / "aglantha.log"
    log_path = out_dir / "aglantha.log"
    if src.exists():
        shutil.copyfile(src, log_path)
    return log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""


def main():
    parser = argparse.ArgumentParser(
        description="Real Jellyfin integration suite via the host simulator")
    parser.add_argument("--data", help="disposable simulator data directory")
    parser.add_argument("--out", help="artifact directory for logs/screenshots")
    parser.add_argument("--connection-file",
                        help="jellyfin.txt connection file (credentials not committed)")
    parser.add_argument("--keep-data", action="store_true",
                        help="keep the temporary simulator data directory")
    args = parser.parse_args()

    cfg, rc = resolve_config(args)
    if cfg is None:
        return rc
    tmp_root = Path("/tmp/opencode")
    if not tmp_root.is_dir():
        tmp_root = Path(tempfile.gettempdir())
    auto_data = args.data is None
    auto_out = args.out is None
    data_dir = Path(args.data) if args.data else Path(tempfile.mkdtemp(
        prefix="aglantha-int-data-", dir=str(tmp_root)))
    out_dir = Path(args.out) if args.out else Path(tempfile.mkdtemp(
        prefix="aglantha-int-out-", dir=str(tmp_root)))
    data_dir.mkdir(parents=True, exist_ok=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    print("real Jellyfin integration")
    print("  server: %s" % cfg.base_url)
    print("  user:   %s" % cfg.user)
    print("  data:   %s" % data_dir)
    print("  out:    %s" % out_dir)

    try:
        print("building host simulator...")
        build = subprocess.run(["make", "sim"], cwd=str(ROOT),
                               text=True, capture_output=True)
        if build.returncode != 0:
            sys.stderr.write(build.stdout)
            sys.stderr.write(build.stderr)
            print("FAILED: make sim exited %d" % build.returncode, file=sys.stderr)
            return 1
        sim_bin = ROOT / "build" / "aglantha-sim"
        if not sim_bin.exists():
            print("FAILED: %s was not built" % sim_bin, file=sys.stderr)
            return 1

        print("discovering server, libraries and a playable item...")
        api = JellyfinAPI(cfg)
        meta = discover(api, cfg)
        chosen = meta["chosen"]
        print("  server:   %s %s" % (meta["server_name"], meta["server_version"]))
        print("  libraries: %d" % len(meta["libraries"]))
        print("  library:  [%d] %s (%s)" % (
            chosen["library_index"], chosen["library"].get("Name", ""),
            chosen["include"]))
        print("  item:     %s (%s) at index %d, resume ticks %d" % (
            chosen["item_name"], chosen["item_id"], chosen["item_index"],
            chosen["resume_ticks"]))

        script_text = build_script(meta)
        script_path = out_dir / "script.txt"
        script_path.write_text(script_text, encoding="utf-8")

        sim_env = os.environ.copy()
        for key in ("AGLANTHA_NO_AUTOCONN", "AGLANTHA_OSK_TEXT",
                    "AGLANTHA_FORCE_LOGGING"):
            sim_env.pop(key, None)
        sim_env["JELLYFIN_HOST"] = cfg.sim_host_url
        sim_env["JELLYFIN_PORT"] = str(cfg.port)
        sim_env["JELLYFIN_USER"] = cfg.user
        sim_env["JELLYFIN_PASSWORD"] = cfg.password
        sim_env["JELLYFIN_DEVICE_NAME"] = "Aglantha Integration"
        sim_env["AGLANTHA_HOST_VIDEO"] = "1"
        sim_env["AGLANTHA_DATA"] = str(data_dir)

        print("running simulator script...")
        started = time.monotonic()
        try:
            proc = subprocess.run(
                [str(sim_bin), "--data", str(data_dir),
                 "--script", str(script_path), "--logging"],
                cwd=str(out_dir), env=sim_env, text=True,
                capture_output=True, timeout=240)
            stdout_text = proc.stdout
            stderr_text = proc.stderr
            sim_rc = proc.returncode
        except subprocess.TimeoutExpired as exc:
            stdout_text = (exc.stdout or "") if isinstance(exc.stdout, str) else ""
            stderr_text = (exc.stderr or "") if isinstance(exc.stderr, str) else ""
            stderr_text += "\nsimulator timed out after 240 s\n"
            sim_rc = 124
        elapsed = time.monotonic() - started
        print("  simulator finished in %.1f s, rc=%d" % (elapsed, sim_rc))
        log_text = save_logs(out_dir, data_dir, stdout_text, stderr_text,
                             script_text)
        if stdout_text.strip():
            print("\n--- simulator stdout ---")
            print(stdout_text.rstrip())
        if stderr_text.strip():
            print("\n--- simulator stderr ---", file=sys.stderr)
            print(stderr_text.rstrip(), file=sys.stderr)
        if sim_rc != 0:
            if log_text:
                print("\n--- aglantha.log tail ---", file=sys.stderr)
                print("\n".join(log_text.splitlines()[-40:]), file=sys.stderr)
            print("FAILED: simulator exited %d; artifacts kept in %s" %
                  (sim_rc, out_dir), file=sys.stderr)
            return 1

        state_files = {
            "home": "state-home.txt",
            "library": "state-library.txt",
            "detail": "state-detail.txt",
            "player": "state-player.txt",
            "paused": "state-paused.txt",
            "paused-late": "state-paused-late.txt",
            "resumed": "state-resumed.txt",
            "stopped": "state-stopped.txt",
            "settings-account": "state-settings-account.txt",
            "settings-network": "state-settings-network.txt",
            "settings-library": "state-settings-library.txt",
            "settings-playback": "state-settings-playback.txt",
            "settings-system": "state-settings-system.txt",
            "diagnostics": "state-diagnostics.txt",
        }
        states = {}
        missing_states = []
        for name, filename in state_files.items():
            path = out_dir / filename
            if not path.exists():
                missing_states.append(filename)
                states[name] = {}
            else:
                states[name] = read_state(path)
        if missing_states:
            print("FAILED: missing state dumps: %s" %
                  ", ".join(missing_states), file=sys.stderr)
            print("artifacts kept in %s" % out_dir, file=sys.stderr)
            return 1

        checks = check_all(cfg, meta, states, out_dir, log_text, script_text,
                           stdout_text, stderr_text)
        print("\n%d checks passed, %d failed" %
              (checks.passed, len(checks.failed)))
        if checks.failed:
            for name, detail in checks.failed:
                print("  FAILED: %s%s" % (name, (": " + detail) if detail else ""))
            print("artifacts kept in %s" % out_dir)
            return 1
        print("PASS: real Jellyfin integration suite")
        print("artifacts: %s" % out_dir)
        return 0
    except Exception as exc:  # noqa: BLE001 - report discovery/setup failures
        print("FAILED: %s" % exc, file=sys.stderr)
        print("artifacts kept in %s" % out_dir)
        return 1
    finally:
        if auto_data and not args.keep_data:
            shutil.rmtree(data_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
