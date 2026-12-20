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
                "item_type": item.get("Type", ""),
                "runtime_ticks": int(detail.get("RunTimeTicks") or
                                     item.get("RunTimeTicks") or 0),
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


def query_items_list(api, path):
    data = api.get(path)
    if isinstance(data, list):
        return data
    if isinstance(data, dict):
        items = data.get("Items")
        return items if isinstance(items, list) else []
    return []


def parse_subtitle_streams(detail):
    sources = (detail or {}).get("MediaSources") or []
    if not sources:
        return []
    streams = sources[0].get("MediaStreams") or []
    subs = []
    for st in streams:
        if (st.get("Type") or "").lower() != "subtitle":
            continue
        codec = (st.get("Codec") or "").lower()
        subs.append({
            "index": int(st.get("Index", -1)),
            "codec": codec,
            "language": st.get("Language") or "",
            "display": st.get("DisplayTitle") or st.get("Title") or "",
            "is_text": codec not in IMAGE_SUBTITLE_CODECS,
        })
    return subs


def item_detail(api, item_id):
    fields = urllib.parse.quote("Overview,MediaSources,MediaStreams,Chapters")
    return api.get("/Users/%s/Items/%s?Fields=%s" %
                   (api.user_id, urllib.parse.quote(item_id), fields))


def discover_subtitle(api, cfg, meta):
    """Find a playable item with at least one text subtitle track.

    The already chosen item is checked first; if it has no text track, up to
    24 items per supported library are inspected.  None means the bounded
    search found no usable text subtitle, and the pass is skipped.
    """
    chosen = meta["chosen"]
    candidates = [(chosen["library_index"], chosen["library"],
                   chosen["item_id"], chosen["item_index"],
                   chosen["item_count"], chosen["item_total"])]
    for lib_index, lib in enumerate(meta["libraries"]):
        include = library_include(lib.get("CollectionType"))
        if not include:
            continue
        params = urllib.parse.urlencode([
            ("ParentId", lib.get("Id", "")), ("Recursive", "true"),
            ("IncludeItemTypes", include),
            ("Fields", "Overview,DateCreated,PrimaryImageAspectRatio"),
            ("ImageTypeLimit", "1"), ("EnableImageTypes", "Primary"),
            ("EnableUserData", "true"), ("EnableTotalRecordCount", "true"),
            ("StartIndex", "0"), ("Limit", "96"),
            ("SortBy", "SortName"), ("SortOrder", "Ascending"),
        ])
        listing = api.get("/Users/%s/Items?%s" % (api.user_id, params)) or {}
        items = listing.get("Items") or []
        total = int(listing.get("TotalRecordCount", len(items)) or len(items))
        for item_index, item in enumerate(items[:24]):
            if item.get("Type") not in ("Movie", "Episode", "Video"):
                continue
            item_id = item.get("Id", "")
            if lib_index == chosen["library_index"] and \
                    item_id == chosen["item_id"]:
                continue
            candidates.append((lib_index, lib, item_id, item_index,
                               len(items), total))
    seen = set()
    for lib_index, lib, item_id, item_index, item_count, total in candidates:
        if not item_id or item_id in seen:
            continue
        seen.add(item_id)
        detail = item_detail(api, item_id)
        if not has_playable_video(detail):
            continue
        subs = parse_subtitle_streams(detail)
        texts = [sub for sub in subs if sub["is_text"]]
        if not texts:
            continue
        user_data = detail.get("UserData") or {}
        return {
            "library_index": lib_index,
            "library": lib,
            "include": library_include(lib.get("CollectionType")),
            "item_index": item_index,
            "item_id": item_id,
            "item_name": detail.get("Name") or "",
            "item_total": total,
            "item_count": item_count,
            "resume_ticks": int(user_data.get("PlaybackPositionTicks") or 0),
            "item_type": detail.get("Type", ""),
            "runtime_ticks": int(detail.get("RunTimeTicks") or 0),
            "subtitle_detail": detail,
            "all_subtitles": subs,
            "text_subtitles": texts,
        }
    return None

def seek_target_ticks(runtime_ticks):
    """Pick a position past Jellyfin's resume threshold, well before the end."""
    if not runtime_ticks or runtime_ticks <= 0:
        return 360 * 10_000_000
    target = max(runtime_ticks // 10, 330 * 10_000_000)
    cap = runtime_ticks * 8 // 10
    if target > cap:
        target = cap
    return max(0, target)


def seed_settings_file(data_dir, cfg, extra=None, token=None):
    """Write a disposable settings.txt with plain credentials for migration.

    The app seals the credentials into settings.txt.secrets and erases them
    from settings.txt on first load.  This file stays in the temporary data
    directory, never in the repository or artifact directory.
    """
    data_dir.mkdir(parents=True, exist_ok=True)
    lines = [
        "server_host=%s" % cfg.host,
        "server_port=%d" % cfg.port,
        "server_tls=0",
        "server_base=%s" % cfg.base_path,
        "user=%s" % cfg.user,
        "password=%s" % cfg.password,
        "device_name=Aglantha Integration",
        "remember_password=1",
        "logging=1",
        "setup_done=1",
    ]
    if token:
        lines.append("token=%s" % token)
    for key, value in (extra or {}).items():
        lines.append("%s=%s" % (key, value))
    (data_dir / "settings.txt").write_text("\n".join(lines) + "\n",
                                          encoding="utf-8")


def item_position(api, item_id):
    detail = api.get("/Users/%s/Items/%s" %
                     (api.user_id, urllib.parse.quote(item_id)))
    data = (detail or {}).get("UserData") or {}
    return int(data.get("PlaybackPositionTicks") or 0)


def wait_item_position(api, item_id, check, timeout=10.0):
    deadline = time.monotonic() + timeout
    last = item_position(api, item_id)
    while True:
        if check(last):
            return last
        if time.monotonic() >= deadline:
            return last
        time.sleep(0.25)
        last = item_position(api, item_id)


def active_sessions_for_device(api, device_id, item_id=None):
    sessions = api.get("/Sessions") or []
    active = []
    for sess in sessions:
        if sess.get("DeviceId") != device_id:
            continue
        item = sess.get("NowPlayingItem")
        if not item:
            continue
        if item_id and item.get("Id") != item_id:
            continue
        active.append(sess)
    return active


def wait_no_active_session(api, device_id, item_id=None, timeout=10.0):
    deadline = time.monotonic() + timeout
    while True:
        active = active_sessions_for_device(api, device_id, item_id)
        if not active:
            return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.25)


def expected_home(api, meta, hidden_libraries=None, hidden_recent=None):
    hidden_libraries = set(hidden_libraries or [])
    hidden_recent = set(hidden_recent or [])
    libs = meta["libraries"]
    nlib = len(libs)
    latest_counts = {}
    for i, lib in enumerate(libs):
        lib_id = lib.get("Id", "")
        lim = HOME_ITEMS // nlib + (1 if nlib and i < HOME_ITEMS % nlib else 0)
        params = [
            ("UserId", api.user_id), ("ParentId", lib_id),
            ("Limit", str(HOME_ITEMS)),
            ("Fields", "PrimaryImageAspectRatio,Overview,DateCreated,"
                       "DateLastMediaAdded"),
            ("ImageTypeLimit", "1"), ("EnableImageTypes", "Primary"),
        ]
        items = query_items_list(api, "/Items/Latest?%s" %
                                 urllib.parse.urlencode(params))
        latest_counts[lib_id] = min(len(items), lim)
    resume_params = [
        ("userId", api.user_id), ("Limit", str(HOME_ITEMS)),
        ("MediaTypes", "Video"),
        ("Fields", "PrimaryImageAspectRatio,Overview"),
        ("ImageTypeLimit", "1"), ("EnableImageTypes", "Primary"),
        ("EnableTotalRecordCount", "false"),
    ]
    resume_items = query_items_list(api, "/UserItems/Resume?%s" %
                                    urllib.parse.urlencode(resume_params))
    nextup_params = [
        ("UserId", api.user_id), ("Limit", str(HOME_ITEMS)),
        ("Fields", "PrimaryImageAspectRatio,Overview"),
        ("ImageTypeLimit", "1"), ("EnableImageTypes", "Primary"),
        ("EnableTotalRecordCount", "false"),
    ]
    nextup_items = query_items_list(api, "/Shows/NextUp?%s" %
                                    urllib.parse.urlencode(nextup_params))
    resume_count = min(len(resume_items), HOME_ITEMS)
    nextup_count = min(len(nextup_items), HOME_ITEMS)
    sections = []
    visible = [lib for lib in libs if lib.get("Id", "") not in hidden_libraries]
    if visible:
        sections.append(("Libraries", len(visible)))
    if resume_count > 0:
        sections.append(("Continue watching", resume_count))
    if nextup_count > 0:
        sections.append(("Next up", nextup_count))
    for lib in libs:
        lib_id = lib.get("Id", "")
        count = latest_counts.get(lib_id, 0)
        if count > 0 and lib_id not in hidden_recent:
            sections.append(("Recently added in %s" %
                             (lib.get("Name") or ""), count))
    return {
        "libraries": nlib,
        "resume": resume_count,
        "nextup": nextup_count,
        "latest": sum(latest_counts.values()),
        "sections": sections,
    }


def state_home_sections(state):
    n = int(state.get("home.sections", "0") or 0)
    out = []
    for i in range(n):
        label = state.get("home.section.%d.label" % i, "")
        count = int(state.get("home.section.%d.count" % i, "0") or 0)
        out.append((label, count))
    return out


def detail_nav_lines(chosen, library_index=None, item_index=None,
                     wait_library=True):
    lib_idx = chosen["library_index"] if library_index is None else library_index
    item_idx = chosen["item_index"] if item_index is None else item_index
    lines = []
    for _ in range(lib_idx):
        lines.append("tap right")
    lines.append("tap cross")
    if wait_library:
        lines.append("waitfor library.loaded=1 30000")
    for _ in range(item_idx % 6):
        lines.append("tap right")
    for _ in range(item_idx // 6):
        lines.append("tap down")
    lines += ["tap cross", "waitfor detail.loaded=1 30000"]
    return lines


def start_play_lines(chosen, wait_playing=True, timeout=120000):
    lines = ["tap cross"]
    if chosen["resume_ticks"] > 0:
        lines += ["wait 5", "tap down", "wait 2", "tap cross"]
    if wait_playing:
        lines += ["waitfor playback=playing %d" % timeout,
                  "waitfor player.frames>0 30000"]
    return lines


MAIN_VOLUME = 20


def build_script(meta):
    chosen = meta["chosen"]
    target_ticks = seek_target_ticks(chosen.get("runtime_ticks", 0))
    target_taps = int(target_ticks // (30 * 10_000_000)) + 2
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
        "assert player.osd_sel=play",
        "assert player.osd_panel=none",
        "shot 05-player-osd.ppm",
        "tap up",
        "wait 1",
        "assert player.osd_sel=subs",
        "tap right",
        "wait 1",
        "assert player.osd_sel=video",
        "tap left",
        "wait 1",
        "assert player.osd_sel=subs",
        "tap down",
        "wait 1",
        "assert player.osd_sel=rew10",
        "tap right",
        "wait 1",
        "assert player.osd_sel=play",
        "tap right",
        "wait 1",
        "assert player.osd_sel=fwd10",
        "assert player.osd_panel=none",
        "state state-osd-nav.txt",
        "tap cross",
        "wait 2",
        "assert player.seek_pending=1",
        "wait 90",
        "waitfor player.seeking=0 30000",
        "waitfor player.frames>0 30000",
        "state state-osd-seeked.txt",
        "waitfor player.osd=0 5000",
        "tap triangle",
        "wait 2",
        "assert player.osd=1",
        "assert player.osd_sel=play",
        "assert player.osd_panel=none",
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
        "state state-pre-suspend.txt",
        "suspend",
        "wait 10",
        "assert playback=playing",
        "state state-suspended.txt",
        "resume",
        "wait 20",
        "assert playback=playing",
        "state state-resumed-suspend.txt",
        "state state-volume-before.txt",
        "hold down 240",
        "wait 5",
        "assert volume.boost=0",
        "state state-volume-after.txt",
        "wait 2",
        "state state-before-target-seek.txt",
    ]
    for _ in range(target_taps):
        lines.append("tap r")
    lines += [
        "wait 2",
        "assert player.seek_pending=1",
        "wait 100",
        "waitfor player.seeking=0 30000",
        "waitfor player.frames>0 30000",
        "assert player.position_ticks>=%d" % target_ticks,
        "state state-seeked.txt",
        "tap circle",
        "waitfor page=detail 5000",
        "waitfor detail.loaded=1 20000",
        "waitfor decoder.reserved=0 10000",
        "assert decoder.active=0",
        "waitfor large.video=0 20000",
        "assert large.decoder=0",
        "assert large.total=0",
        "assert large.feed=0",
        "assert large.subtitle=0",
        "assert large.music=0",
        "assert large.blocks=0",
        "state state-stopped.txt",
        "shot 07-detail-stopped.ppm",
        "# second playback: resume from the saved position, then stop",
        "wait 160",
        "chord l r",
        "wait 2",
        "waitfor detail.loaded=1 20000",
        "waitfor detail.position_ticks>0 10000",
        "state state-detail-reloaded.txt",
        "tap cross",
        "wait 2",
        "assert detail.resume_prompt=1",
        "state state-resume-prompt.txt",
        "tap cross",
        "waitfor playback=playing 120000",
        "waitfor player.frames>0 30000",
        "assert decoder.reserved=1",
        "assert decoder.active=1",
        "assert large.decoder>0",
        "assert large.decoder<=limit.decoder",
        "assert large.video>0",
        "assert large.video<=limit.video",
        "state state-player2.txt",
        "wait 20",
        "tap circle",
        "waitfor page=detail 5000",
        "waitfor detail.loaded=1 20000",
        "waitfor decoder.reserved=0 10000",
        "assert decoder.active=0",
        "assert large.decoder=0",
        "waitfor large.total=0 20000",
        "assert large.feed=0",
        "assert large.subtitle=0",
        "assert large.music=0",
        "assert large.blocks=0",
        "state state-stopped2.txt",
        "shot 12-player2-stopped.ppm",
        "# third playback: stop immediately while preparing/buffering",
        "wait 160",
        "chord l r",
        "wait 2",
        "waitfor detail.loaded=1 20000",
        "waitfor detail.position_ticks>0 10000",
        "tap cross",
        "wait 2",
        "assert detail.resume_prompt=1",
        "tap cross",
        "waitfor page=player 5000",
        "wait 1",
        "state state-early-before-stop.txt",
        "tap circle",
        "waitfor page=detail 5000",
        "waitfor detail.loaded=1 20000",
        "waitfor decoder.reserved=0 10000",
        "assert decoder.active=0",
        "waitfor large.total=0 20000",
        "assert large.feed=0",
        "assert large.subtitle=0",
        "assert large.music=0",
        "assert large.blocks=0",
        "assert large.decoder=0",
        "assert large.video=0",
        "state state-stopped3.txt",
        "shot 13-early-stopped.ppm",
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
        "state state-diag-bottom.txt",
        "assert diag.follow=1",
        "tap up",
        "wait 2",
        "assert diag.follow=0",
        "state state-diag-paused.txt",
        "tap square",
        "wait 20",
        "assert diag.follow=0",
        "state state-diag-paused-log.txt",
        "tap down",
        "tap down",
        "wait 2",
        "assert diag.follow=1",
        "state state-diag-follow.txt",
        "tap square",
        "wait 20",
        "assert diag.follow=1",
        "state state-diag-follow-log.txt",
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



def live_heap(state):
    return int(state.get("memory.heap.allocs", "0")) - int(
        state.get("memory.heap.frees", "0"))


def check_stopped_clean(c, states, state_name, baseline_state="home",
                        tolerance=4):
    c.eq(states, state_name, "decoder.reserved", "0")
    c.eq(states, state_name, "decoder.active", "0")
    for key in ("large.decoder", "large.video", "large.feed",
                "large.subtitle", "large.music", "large.total",
                "large.blocks"):
        c.eq(states, state_name, key, "0")
    c.eq(states, state_name, "large.summary", "large 0 B")
    try:
        base = live_heap(states[baseline_state])
        stopped = live_heap(states[state_name])
        c.ok("%s heap live allocations near browsing baseline" % state_name,
             stopped <= base + tolerance,
             "baseline=%d stopped=%d tolerance=%d" %
             (base, stopped, tolerance))
    except (KeyError, ValueError):
        c.ok("%s heap accounting readable" % state_name, False,
             "missing heap fields")

def check_all(cfg, meta, states, out_dir, log_text, script_text,
              sim_stdout, sim_stderr, home_expected=None):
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
    if home_expected:
        c.eq(states, "home", "home.resume", home_expected["resume"])
        c.eq(states, "home", "home.nextup", home_expected["nextup"])
        c.eq(states, "home", "home.latest", home_expected["latest"])
        c.ok("home sections match server API",
             state_home_sections(states["home"]) == home_expected["sections"],
             "expected=%r got=%r" % (home_expected["sections"],
                                     state_home_sections(states["home"])))
    c.eq(states, "home", "decoder.active", "0")
    c.eq(states, "home", "large.total", "0")

    print("\n[library / detail]")
    c.eq(states, "library", "page", "library")
    c.eq(states, "library", "page.load", "loaded")
    c.eq(states, "library", "page.title", lib.get("Name", ""))
    c.eq(states, "library", "library.loaded", "1")
    c.gt(states, "library", "library.items", 0)
    c.eq(states, "library", "library.total", chosen["item_total"])
    c.eq(states, "library", "library.items", min(96, chosen["item_total"]))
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

    print("\n[osd controls / volume / lifecycle / seek]")
    c.eq(states, "osd-nav", "player.osd", "1")
    c.eq(states, "osd-nav", "player.osd_sel", "fwd10")
    c.eq(states, "osd-nav", "player.osd_panel", "none")
    c.eq(states, "osd-nav", "volume.level",
         states["player"].get("volume.level"))
    c.eq(states, "osd-nav", "volume.boost",
         states["player"].get("volume.boost"))
    try:
        p0 = int(states["player"].get("player.position_ticks", "0"))
        ps = int(states["osd-seeked"].get("player.position_ticks", "0"))
        osd_frames = int(states["osd-seeked"].get("player.frames", "0"))
        c.ok("OSD Fwd10 seek advances position",
             ps > p0 + 5 * 10_000_000,
             "before=%d after=%d" % (p0, ps))
        c.ok("OSD Fwd10 seek resumes frames", osd_frames > 0,
             "frames=%d" % osd_frames)
        c.ok("OSD navigation did not change console volume",
             states["osd-nav"].get("volume.level") ==
             states["player"].get("volume.level") and
             states["osd-nav"].get("volume.boost") ==
             states["player"].get("volume.boost"),
             "player=%s/%s osd=%s/%s" % (
                 states["player"].get("volume.level"),
                 states["player"].get("volume.boost"),
                 states["osd-nav"].get("volume.level"),
                 states["osd-nav"].get("volume.boost")))
        c.eq(states, "osd-seeked", "player.seeking", "0")
    except ValueError:
        c.ok("OSD seek state numeric", False, "non-numeric")
    c.ok("log shows OSD seek", "playback: seek queued to" in log_text)
    before_vol = int(states["volume-before"].get("volume.level", "0"))
    after_vol = int(states["volume-after"].get("volume.level", "0"))
    c.ok("held Down repeats volume steps with OSD closed",
         after_vol <= before_vol - 2,
         "before=%d after=%d" % (before_vol, after_vol))
    c.eq(states, "volume-after", "volume.boost", "0")
    resume_at = log_text.find("lifecycle: resumed")
    pre = log_text[:resume_at] if resume_at >= 0 else log_text
    post = log_text[resume_at:] if resume_at >= 0 else ""
    c.ok("OSD navigation produced no volume pad steps",
         "volume: pad" not in pre)
    c.ok("held Down produced repeated volume pad log lines",
         post.count("volume: pad") >= 2,
         "count=%d" % post.count("volume: pad"))
    c.eq(states, "pre-suspend", "playback", "playing")
    c.eq(states, "suspended", "playback", "playing")
    c.eq(states, "resumed-suspend", "playback", "playing")
    c.ok("suspend stop hook logged",
         "report: suspend stop seq" in log_text)
    c.ok("resume progress report logged", "lifecycle: resumed" in log_text)
    try:
        f_pre = int(states["pre-suspend"].get("player.frames", "0"))
        f_res = int(states["resumed-suspend"].get("player.frames", "0"))
        c.ok("playback continues across suspend/resume", f_res > f_pre,
             "%d -> %d" % (f_pre, f_res))
        b = int(states["before-target-seek"].get("player.position_ticks", "0"))
        a = int(states["seeked"].get("player.position_ticks", "0"))
        c.ok("repeated R seek advances to target", a > b + 30 * 10_000_000,
             "before=%d after=%d" % (b, a))
    except ValueError:
        c.ok("seek frames/ticks numeric", False, "non-numeric")
    c.eq(states, "seeked", "player.seeking", "0")

    print("\n[stop / memory cleanup]")
    c.eq(states, "stopped", "page", "detail")
    c.eq(states, "stopped", "detail.loaded", "1")
    c.eq(states, "stopped", "playback", "idle")
    c.empty(states, "stopped", "playback.error")
    c.eq(states, "stopped", "decoder.reserved", "0")
    c.eq(states, "stopped", "decoder.active", "0")
    c.eq(states, "stopped", "large.decoder", "0")
    c.eq(states, "stopped", "large.video", "0")
    c.eq(states, "stopped", "large.feed", "0")
    c.eq(states, "stopped", "large.subtitle", "0")
    c.eq(states, "stopped", "large.music", "0")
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

    print("\n[repeated playback / early stop]")
    c.eq(states, "detail-reloaded", "detail.loaded", "1")
    c.gt(states, "detail-reloaded", "detail.position_ticks", 0)
    c.eq(states, "resume-prompt", "detail.resume_prompt", "1")
    c.eq(states, "player2", "playback", "playing")
    c.eq(states, "player2", "decoder.reserved", "1")
    c.eq(states, "player2", "decoder.active", "1")
    c.gt(states, "player2", "large.decoder", 0)
    c.le(states, "player2", "large.decoder",
         states["player2"].get("limit.decoder"))
    c.gt(states, "player2", "large.video", 0)
    c.le(states, "player2", "large.video",
         states["player2"].get("limit.video"))
    c.gt(states, "player2", "player.frames", 0)
    check_stopped_clean(c, states, "stopped2", "home", tolerance=4)
    c.eq(states, "early-before-stop", "page", "player")
    check_stopped_clean(c, states, "stopped3", "home", tolerance=4)
    c.ok("repeated playback queued multiple start requests",
         log_text.count("playback: req ") >= 3,
         "count=%d" % log_text.count("playback: req "))
    c.ok("playback decoder was reserved repeatedly",
         log_text.count("video: decoder block ") >= 2,
         "count=%d" % log_text.count("video: decoder block "))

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
    c.eq(states, "diag-bottom", "diag.follow", "1")
    c.eq(states, "diag-bottom", "diag.scroll",
         states["diag-bottom"].get("diag.max_scroll"))
    c.eq(states, "diag-paused", "diag.follow", "0")
    try:
        bottom = int(states["diag-bottom"].get("diag.scroll", "0"))
        paused = int(states["diag-paused"].get("diag.scroll", "0"))
        c.ok("Diagnostics Up scrolls one line and pauses follow",
             paused == max(0, bottom - 1),
             "bottom=%d paused=%d" % (bottom, paused))
        c.eq(states, "diag-paused-log", "diag.follow", "0")
        c.eq(states, "diag-paused-log", "diag.scroll",
             states["diag-paused"].get("diag.scroll"))
        c.ok("Diagnostics new log line did not move paused scroll",
             states["diag-paused-log"].get("diag.scroll") ==
             states["diag-paused"].get("diag.scroll"))
    except ValueError:
        c.ok("Diagnostics scroll numeric", False, "non-numeric")
    c.eq(states, "diag-follow", "diag.follow", "1")
    c.eq(states, "diag-follow", "diag.scroll",
         states["diag-follow"].get("diag.max_scroll"))
    c.eq(states, "diag-follow-log", "diag.follow", "1")
    c.eq(states, "diag-follow-log", "diag.scroll",
         states["diag-follow-log"].get("diag.max_scroll"))
    c.ok("Diagnostics cache clear logged", "poster cache cleared" in log_text)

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
        "11-diagnostics.ppm", "12-player2-stopped.ppm",
        "13-early-stopped.ppm",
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



def sim_env_for(cfg, data_dir):
    env = os.environ.copy()
    for key in ("AGLANTHA_NO_AUTOCONN", "AGLANTHA_OSK_TEXT",
                "AGLANTHA_FORCE_LOGGING"):
        env.pop(key, None)
    env["JELLYFIN_HOST"] = cfg.sim_host_url
    env["JELLYFIN_PORT"] = str(cfg.port)
    env["JELLYFIN_USER"] = cfg.user
    env["JELLYFIN_PASSWORD"] = cfg.password
    env["JELLYFIN_DEVICE_NAME"] = "Aglantha Integration"
    env["AGLANTHA_HOST_VIDEO"] = "1"
    env["AGLANTHA_DATA"] = str(data_dir)
    return env


def run_simulation(sim_bin, cfg, data_dir, out_dir, script_text,
                   extra_args=None, timeout=240):
    out_dir.mkdir(parents=True, exist_ok=True)
    script_path = out_dir / "script.txt"
    script_path.write_text(script_text, encoding="utf-8")
    env = sim_env_for(cfg, data_dir)
    cmd = [str(sim_bin), "--data", str(data_dir),
           "--script", str(script_path), "--logging"]
    if extra_args:
        cmd += list(extra_args)
    started = time.monotonic()
    try:
        proc = subprocess.run(cmd, cwd=str(out_dir), env=env, text=True,
                              capture_output=True, timeout=timeout)
        stdout_text = proc.stdout
        stderr_text = proc.stderr
        rc = proc.returncode
    except subprocess.TimeoutExpired as exc:
        stdout_text = (exc.stdout or "") if isinstance(exc.stdout, str) else ""
        stderr_text = (exc.stderr or "") if isinstance(exc.stderr, str) else ""
        stderr_text += "\nsimulator timed out after %d s\n" % timeout
        rc = 124
    elapsed = time.monotonic() - started
    log_text = save_logs(out_dir, data_dir, stdout_text, stderr_text,
                         script_text)
    return {
        "rc": rc,
        "stdout": stdout_text,
        "stderr": stderr_text,
        "log": log_text,
        "elapsed": elapsed,
        "script": script_text,
        "out_dir": out_dir,
    }


def load_named_states(out_dir, mapping):
    states = {}
    missing = []
    for name, filename in mapping.items():
        path = out_dir / filename
        if not path.exists():
            missing.append(filename)
            states[name] = {}
        else:
            states[name] = read_state(path)
    return states, missing


def check_forbidden_log(c, pass_name, log_text, stderr_text):
    bad_lines = []
    for pattern in FORBIDDEN_LOG:
        for m in re.finditer(pattern, log_text, re.IGNORECASE):
            start = log_text.rfind("\n", 0, m.start()) + 1
            end = log_text.find("\n", m.end())
            if end < 0:
                end = len(log_text)
            bad_lines.append(log_text[start:end].strip())
    bad_lines = sorted(set(bad_lines))
    c.ok("[%s] no allocation/playback failure strings in log" % pass_name,
         not bad_lines, "; ".join(bad_lines[:4]))
    c.ok("[%s] simulator exited cleanly" % pass_name,
         not stderr_text.strip(), stderr_text.strip()[:200])


def check_state_errors(c, pass_name, states):
    for state_name, state in states.items():
        for key in ("page.error", "playback.error", "auth.error"):
            c.ok("[%s] %s.%s is empty" % (pass_name, state_name, key),
                 state.get(key, "") == "", "got %r" % state.get(key, ""))


def check_shots(c, pass_name, out_dir, names):
    for shot in names:
        path = out_dir / shot
        try:
            w, h, colors = read_ppm_info(path)
            ok = w == 480 and h == 272 and colors >= 1
            detail = "size=%dx%d colors=%d" % (w, h, colors)
        except Exception as exc:  # noqa: BLE001 - report any artifact error
            ok = False
            detail = str(exc)
        c.ok("[%s] screenshot %s valid" % (pass_name, shot), ok, detail)


def raised_pass_result(res, pass_name):
    if res["rc"] == 0:
        return None
    print("\n--- %s simulator stdout ---" % pass_name)
    print(res["stdout"].rstrip())
    print("\n--- %s simulator stderr ---" % pass_name, file=sys.stderr)
    print(res["stderr"].rstrip(), file=sys.stderr)
    if res["log"]:
        print("\n--- %s aglantha.log tail ---" % pass_name, file=sys.stderr)
        print("\n".join(res["log"].splitlines()[-40:]), file=sys.stderr)
    return "pass %s: simulator exited %d" % (pass_name, res["rc"])


def run_exit_pass(c, api, cfg, meta, sim_bin, data_dir, out_dir):
    chosen = dict(meta["chosen"])
    item_id = chosen["item_id"]
    pre_pos = item_position(api, item_id)
    chosen["resume_ticks"] = pre_pos
    lines = [
        "waitfor home.loaded=1 60000",
        "assert connection.token=1",
        "assert home.libraries>0",
    ]
    lines += detail_nav_lines(chosen)
    lines.append("tap cross")
    if pre_pos > 0:
        lines += ["wait 2", "assert detail.resume_prompt=1", "tap cross"]
    lines += [
        "waitfor playback=playing 120000",
        "waitfor player.frames>0 30000",
        "wait 120",
        "state state-exit-player.txt",
        "quit",
    ]
    script_text = "\n".join(lines) + "\n"
    log_path = data_dir / "aglantha.log"
    if log_path.exists():
        log_path.unlink()
    res = run_simulation(sim_bin, cfg, data_dir, out_dir / "exit-playing",
                         script_text)
    err = raised_pass_result(res, "exit-playing")
    if err:
        raise RuntimeError(err)
    states, missing = load_named_states(
        out_dir / "exit-playing", {"player": "state-exit-player.txt"})
    if missing:
        raise RuntimeError("exit pass missing state dumps: %s" %
                           ", ".join(missing))
    log_text = res["log"]
    player = states["player"]
    c.eq(states, "player", "page", "player")
    c.eq(states, "player", "playback", "playing")
    c.eq(states, "player", "player.report_active", "1")
    c.eq(states, "player", "decoder.active", "1")
    c.gt(states, "player", "large.total", 0)
    device_id = player.get("connection.device_id", "")
    c.ok("[exit-playing] device id captured", bool(device_id),
         "device_id=%r" % (device_id,))
    state_pos = int(player.get("player.position_ticks", "0") or 0)
    c.gt(states, "player", "player.position_ticks", pre_pos)
    server_pos = wait_item_position(
        api, item_id, lambda p: p > pre_pos and p >= state_pos - 10_000_000,
        timeout=10.0)
    c.ok("[exit-playing] server position advanced after process exit",
         server_pos > pre_pos and server_pos >= state_pos - 10_000_000,
         "before=%d state=%d server=%d" %
         (pre_pos, state_pos, server_pos))
    stop_reports = re.findall(r"report: stop seq \d+ at (\d+) ticks",
                              log_text)
    c.ok("[exit-playing] exit stop report logged",
         bool(stop_reports))
    if stop_reports:
        reported = int(stop_reports[-1])
        c.ok("[exit-playing] server position matches exit stop report",
             abs(server_pos - reported) <= 10_000_000,
             "reported=%d server=%d" % (reported, server_pos))
    if "report: stop seq" in log_text and "exit: worker stopped" in log_text:
        c.ok("[exit-playing] stop report logged before worker stop",
             log_text.find("report: stop seq") <
             log_text.find("exit: worker stopped"))
    if device_id:
        active_gone = wait_no_active_session(api, device_id, item_id,
                                             timeout=10.0)
        c.ok("[exit-playing] no active server session after exit",
             active_gone,
             "sessions still playing %r" %
             active_sessions_for_device(api, device_id, item_id))
    c.ok("[exit-playing] log ordering includes exit video stop",
         "exit: stopping video" in log_text)
    check_forbidden_log(c, "exit-playing", log_text, res["stderr"])
    check_state_errors(c, "exit-playing", states)
    c.ok("[exit-playing] credentials absent from artifacts",
         cfg.password not in log_text and
         cfg.password not in res["script"] and
         cfg.password not in res["stdout"] and
         cfg.password not in res["stderr"])


def run_sd_pass(c, api, cfg, meta, sim_bin, tmp_root, out_dir):
    pass_out = out_dir / "sd-buffer"
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-sd-", dir=str(tmp_root)))
    try:
        seed_settings_file(data_dir, cfg, extra={
            "video_buffer": 1,
            "video_cache_mb": 128,
        })
        chosen = dict(meta["chosen"])
        chosen["resume_ticks"] = item_position(api, chosen["item_id"])
        lines = [
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert connection.token=1",
            "assert settings.video_buffer=sd",
            "assert settings.video_cache=128",
            "assert home.libraries>0",
            "state state-home.txt",
        ]
        lines += detail_nav_lines(chosen)
        lines += ["state state-detail.txt"]
        lines += start_play_lines(chosen)
        lines += [
            "assert decoder.reserved=1",
            "assert decoder.active=1",
            "assert large.decoder>0",
            "assert large.decoder<=limit.decoder",
            "assert large.video>0",
            "assert large.video<=limit.video",
            "assert large.feed>0",
            "assert large.feed<=limit.feed",
            "state state-playing.txt",
            "shot sd-playing.ppm",
            "waitfor cache.used>2097152 30000",
            "state state-cached.txt",
            "tap right",
            "wait 2",
            "assert player.seek_pending=1",
            "wait 90",
            "waitfor player.seeking=0 30000",
            "waitfor player.frames>0 30000",
            "state state-seeked.txt",
            "tap circle",
            "waitfor page=detail 5000",
            "waitfor detail.loaded=1 20000",
            "waitfor decoder.reserved=0 10000",
            "assert decoder.active=0",
            "waitfor large.total=0 20000",
            "assert large.feed=0",
            "assert large.subtitle=0",
            "assert large.music=0",
            "assert large.blocks=0",
            "assert large.decoder=0",
            "assert large.video=0",
            "wait 30",
            "state state-stopped.txt",
            "shot sd-stopped.ppm",
            "quit",
        ]
        res = run_simulation(sim_bin, cfg, data_dir, pass_out,
                             "\n".join(lines) + "\n")
        err = raised_pass_result(res, "sd-buffer")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out, {
            "home": "state-home.txt",
            "detail": "state-detail.txt",
            "playing": "state-playing.txt",
            "cached": "state-cached.txt",
            "seeked": "state-seeked.txt",
            "stopped": "state-stopped.txt",
        })
        if missing:
            raise RuntimeError("sd pass missing state dumps: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        c.eq(states, "home", "page", "home")
        c.eq(states, "home", "page.load", "loaded")
        c.eq(states, "home", "settings.video_buffer", "sd")
        c.eq(states, "home", "settings.video_cache", "128")
        c.eq(states, "playing", "page", "player")
        c.eq(states, "playing", "playback", "playing")
        c.eq(states, "playing", "settings.video_buffer", "sd")
        c.eq(states, "playing", "decoder.reserved", "1")
        c.eq(states, "playing", "decoder.active", "1")
        c.gt(states, "playing", "large.decoder", 0)
        c.le(states, "playing", "large.decoder",
             states["playing"].get("limit.decoder"))
        c.gt(states, "playing", "large.video", 0)
        c.le(states, "playing", "large.video",
             states["playing"].get("limit.video"))
        c.gt(states, "playing", "large.feed", 0)
        c.le(states, "playing", "large.feed",
             states["playing"].get("limit.feed"))
        c.eq(states, "playing", "large.feed", 1024 * 1024)
        c.ok("[sd-buffer] cache cap is 128 MB",
             states["playing"].get("cache.cap") == str(128 * 1024 * 1024),
             "cache.cap=%r" % states["playing"].get("cache.cap"))
        c.gt(states, "cached", "cache.used", 0)
        c.ok("[sd-buffer] log opens playback cache on card",
             "cache: 128 MB at " in log_text and
             "playback.pak" in log_text,
             "missing cache open line")
        c.ok("[sd-buffer] log reserves SD feeder",
             "stream: 1024 KB feed buffer reserved" in log_text)
        c.ok("[sd-buffer] seek advanced position",
             int(states["seeked"].get("player.position_ticks", "0")) >
             int(states["cached"].get("player.position_ticks", "0")) +
             5 * 10_000_000,
             "cached=%r seeked=%r" % (
                 states["cached"].get("player.position_ticks"),
                 states["seeked"].get("player.position_ticks")))
        cached_seek = "cache: seek to " in log_text
        network_seek = "playback: seeking to " in log_text
        c.ok("[sd-buffer] seek within card or fallback stream logged",
             cached_seek or network_seek)
        c.ok("[sd-buffer] cached seek exercised when available",
             cached_seek, "log lacks cache: seek to " +
             ("(stream fallback used)" if network_seek else ""))
        check_stopped_clean(c, states, "stopped", "home", tolerance=4)
        cache_file = data_dir / "cache" / "playback.pak"
        c.ok("[sd-buffer] playback.pak removed after stop",
             not cache_file.exists())
        check_forbidden_log(c, "sd-buffer", log_text, res["stderr"])
        check_state_errors(c, "sd-buffer", states)
        check_shots(c, "sd-buffer", pass_out,
                    ["sd-playing.ppm", "sd-stopped.ppm"])
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)


def run_subtitle_pass(c, api, cfg, meta, sim_bin, tmp_root, out_dir,
                      skipped):
    pass_out = out_dir / "subtitles"
    sub_chosen = discover_subtitle(api, cfg, meta)
    if not sub_chosen:
        msg = ("subtitle pass skipped: server has no playable item with a "
               "text subtitle track in the scanned libraries")
        print("  SKIP " + msg)
        skipped.append(msg)
        return
    all_subs = sub_chosen["all_subtitles"]
    texts = sub_chosen["text_subtitles"]
    active = texts[0]
    for t in texts:
        if t["language"]:
            active = t
            break
    active_pos = next((i for i, sub in enumerate(all_subs)
                       if sub["index"] == active["index"]), -1)
    other = None
    if len(texts) >= 2:
        other = texts[1] if texts[0]["index"] == active["index"] else texts[0]
    other_pos = -1 if other is None else next(
        (i for i, sub in enumerate(all_subs)
         if sub["index"] == other["index"]), -1)
    seed_lang = active["language"] if active["language"] else "off"
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-sub-", dir=str(tmp_root)))
    try:
        seed_settings_file(data_dir, cfg, extra={
            "sub_render": 1,
            "sub_lang": seed_lang,
        })
        sub_chosen = dict(sub_chosen)
        sub_chosen["resume_ticks"] = item_position(api, sub_chosen["item_id"])
        lines = [
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert connection.token=1",
            "assert settings.sub_render=local",
            "assert home.libraries>0",
            "state state-home.txt",
        ]
        lines += detail_nav_lines(sub_chosen)
        lines += start_play_lines(sub_chosen)
        if seed_lang == "off":
            lines += [
                "tap square",
                "wait 2",
            ]
        lines += [
            "waitfor player.sub_loaded=1 30000",
            "waitfor player.sub_cues>0 30000",
            "assert playback=playing",
            "assert player.sub_local=1",
            "assert player.sub_index=%d" % active["index"],
            "assert player.sub_loaded_index=%d" % active["index"],
            "assert player.sub_cues>0",
            "assert large.subtitle=0",
            "assert large.total>0",
            "state state-playing.txt",
            "shot sub-playing.ppm",
        ]
        if other is not None and active_pos >= 0 and other_pos >= 0:
            delta = other_pos - active_pos
            direction = "tap right" if delta > 0 else "tap left"
            lines += [
                "tap triangle",
                "wait 2",
                "assert player.osd=1",
                "assert player.osd_sel=play",
                "tap up",
                "wait 1",
                "assert player.osd_sel=subs",
                "tap cross",
                "wait 2",
                "assert player.osd_panel=subs",
            ]
            for _ in range(abs(delta)):
                lines += [direction, "wait 1"]
            lines += [
                "tap circle",
                "wait 2",
                "waitfor player.sub_loaded_index=%d 30000" % other["index"],
                "waitfor player.sub_cues>0 30000",
                "assert playback=playing",
                "assert player.sub_local=1",
                "assert player.sub_index=%d" % other["index"],
                "assert large.subtitle=0",
                "state state-switched.txt",
                "shot sub-switched.ppm",
                "tap circle",
                "wait 2",
                "assert player.osd=0",
            ]
        else:
            lines += [
                "state state-switched.txt",
            ]
        lines += [
            "tap square",
            "wait 2",
            "assert playback=playing",
            "assert player.sub_local=0",
            "assert player.sub_index=-1",
            "state state-off.txt",
            "tap square",
            "wait 2",
            "waitfor player.sub_local=1 10000",
            "assert playback=playing",
            "assert player.sub_loaded=1",
            "assert player.sub_cues>0",
            "state state-on.txt",
            "tap circle",
            "waitfor page=detail 5000",
            "waitfor detail.loaded=1 20000",
            "waitfor decoder.reserved=0 10000",
            "assert decoder.active=0",
            "waitfor large.total=0 20000",
            "assert large.feed=0",
            "assert large.subtitle=0",
            "assert large.music=0",
            "assert large.blocks=0",
            "assert large.decoder=0",
            "assert large.video=0",
            "wait 30",
            "state state-stopped.txt",
            "shot sub-stopped.ppm",
            "quit",
        ]
        res = run_simulation(sim_bin, cfg, data_dir, pass_out,
                             "\n".join(lines) + "\n")
        err = raised_pass_result(res, "subtitles")
        if err:
            raise RuntimeError(err)
        states_map = {
            "home": "state-home.txt",
            "playing": "state-playing.txt",
            "switched": "state-switched.txt",
            "off": "state-off.txt",
            "on": "state-on.txt",
            "stopped": "state-stopped.txt",
        }
        states, missing = load_named_states(pass_out, states_map)
        if missing:
            raise RuntimeError("subtitle pass missing state dumps: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        c.eq(states, "home", "settings.sub_render", "local")
        c.eq(states, "playing", "page", "player")
        c.eq(states, "playing", "playback", "playing")
        c.eq(states, "playing", "player.sub_local", "1")
        c.eq(states, "playing", "player.sub_index", active["index"])
        c.eq(states, "playing", "player.sub_loaded_index", active["index"])
        c.gt(states, "playing", "player.sub_cues", 0)
        c.eq(states, "playing", "player.sub_loaded", "1")
        c.eq(states, "playing", "large.subtitle", "0")
        c.gt(states, "playing", "player.frames", 0)
        c.ok("[subtitles] log fetches active track",
             ("subtitles: GET /Videos/" in log_text and
              "Stream.srt" in log_text and
              ("subtitles: track %d fetched" % active["index"]) in log_text),
             "missing fetch for track %d" % active["index"])
        c.ok("[subtitles] log parses active cues",
             re.search(r"subtitles: \d+ cues loaded for track %d" %
                       active["index"], log_text) is not None)
        c.ok("[subtitles] subtitle large block released after fetch",
             states["playing"].get("large.subtitle") == "0")
        if other is not None and active_pos >= 0 and other_pos >= 0:
            c.eq(states, "switched", "player.sub_index", other["index"])
            c.eq(states, "switched", "player.sub_loaded_index", other["index"])
            c.eq(states, "switched", "player.sub_local", "1")
            c.eq(states, "switched", "large.subtitle", "0")
            c.eq(states, "switched", "playback", "playing")
            c.ok("[subtitles] log fetches switched track while streaming",
                 ("subtitles: track %d fetched" % other["index"]) in log_text,
                 "missing fetch for track %d" % other["index"])
            c.ok("[subtitles] log parses switched cues",
                 re.search(r"subtitles: \d+ cues loaded for track %d" %
                           other["index"], log_text) is not None)
            try:
                f0 = int(states["playing"].get("player.frames", "0"))
                f1 = int(states["switched"].get("player.frames", "0"))
                c.ok("[subtitles] playback continues through track switch",
                     f1 >= f0, "%d -> %d" % (f0, f1))
            except ValueError:
                c.ok("[subtitles] switch frames numeric", False, "non-numeric")
        c.eq(states, "off", "player.sub_local", "0")
        c.eq(states, "off", "player.sub_index", "-1")
        c.eq(states, "off", "playback", "playing")
        c.eq(states, "on", "player.sub_local", "1")
        c.eq(states, "on", "player.sub_loaded", "1")
        c.eq(states, "on", "playback", "playing")
        try:
            fo = int(states["off"].get("player.frames", "0"))
            fn = int(states["on"].get("player.frames", "0"))
            c.ok("[subtitles] playback continues through off/on toggle",
                 fn >= fo, "%d -> %d" % (fo, fn))
        except ValueError:
            c.ok("[subtitles] toggle frames numeric", False, "non-numeric")
        c.ok("[subtitles] no unavailable local track lines",
             "local track unavailable" not in log_text)
        c.ok("[subtitles] no subtitle fetch/parse failure lines",
             "fetch failed" not in log_text and
             "parse failed" not in log_text and
             "no memory for" not in log_text.lower())
        c.ok("[subtitles] subtitle rendering used local fetch path",
             "subtitles: fetching track" in log_text or
             "subtitles: local rendering" in log_text)
        check_stopped_clean(c, states, "stopped", "home", tolerance=6)
        check_forbidden_log(c, "subtitles", log_text, res["stderr"])
        check_state_errors(c, "subtitles", states)
        check_shots(c, "subtitles", pass_out,
                    ["sub-playing.ppm", "sub-stopped.ppm"])
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)


def all_artifacts_text(*texts):
    return "\n".join(t or "" for t in texts)


def check_no_secret_leak(c, pass_name, texts, secrets):
    joined = all_artifacts_text(*texts)
    for i, sec in enumerate(secrets):
        if not sec:
            continue
        c.ok("[%s] secret %d not present in artifacts" % (pass_name, i + 1),
             sec not in joined)
    c.ok("[%s] no credential headers or query tokens in artifacts" %
         pass_name,
         "Authorization:" not in joined and "api_key=" not in joined and
         'Token="' not in joined)


def run_auth_pass(c, api, cfg, meta, sim_bin, tmp_root, out_dir):
    pass_out = out_dir / "auth-stale-token"
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-auth-", dir=str(tmp_root)))
    stale = "stale-token-%d-%d" % (os.getpid(), int(time.time() * 1000))
    try:
        seed_settings_file(data_dir, cfg, extra={
            "user_id": api.user_id,
            "server_name": meta["server_name"],
            "server_version": meta["server_version"],
            "device_id": "aglantha-integration-auth",
        }, token=stale)
        script1 = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert connection.token=1",
            "assert home.libraries>0",
            "assert auth.loaded=1",
            "state state-home.txt",
            "quit",
        ]) + "\n"
        script2 = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert connection.token=1",
            "assert home.libraries>0",
            "state state-home.txt",
            "quit",
        ]) + "\n"
        res1 = run_simulation(sim_bin, cfg, data_dir,
                              pass_out / "first-run", script1)
        err = raised_pass_result(res1, "auth-stale")
        if err:
            raise RuntimeError(err)
        states1, missing = load_named_states(
            pass_out / "first-run", {"home": "state-home.txt"})
        if missing:
            raise RuntimeError("auth first run missing state: %s" %
                               ", ".join(missing))
        log1 = res1["log"]
        home1 = states1["home"]
        c.eq(states1, "home", "page", "home")
        c.eq(states1, "home", "page.load", "loaded")
        c.eq(states1, "home", "connection.token", "1")
        c.eq(states1, "home", "auth.loaded", "1")
        c.gt(states1, "home", "home.libraries", 0)
        c.empty(states1, "home", "auth.error")
        c.empty(states1, "home", "page.error")
        c.eq(states1, "home", "page.error", "")
        reauth_count = log1.count("api: got 401, re-authenticating once")
        c.ok("[auth-stale] stale token triggers exactly one transparent 401 re-auth",
             reauth_count == 1, "count=%d" % reauth_count)
        c.ok("[auth-stale] re-auth established a session",
             "auth: session established" in log1)
        c.ok("[auth-stale] log shows home load after re-auth",
             "home: loaded" in log1)
        settings_text = (data_dir / "settings.txt").read_text(
            encoding="utf-8", errors="replace")
        sec_path = data_dir / "settings.txt.secrets"
        sec_bytes = sec_path.read_bytes() if sec_path.exists() else b""
        c.ok("[auth-stale] saved settings use sealed credentials file",
             sec_path.exists())
        c.ok("[auth-stale] plaintext password/token removed from settings.txt",
             cfg.password not in settings_text and
             stale not in settings_text and
             "\npassword=" not in "\n" + settings_text and
             "\ntoken=" not in "\n" + settings_text)
        c.ok("[auth-stale] sealed file does not expose plaintext secrets",
             cfg.password.encode() not in sec_bytes and
             stale.encode() not in sec_bytes)
        check_no_secret_leak(c, "auth-stale", [
            log1, script1, res1["stdout"], res1["stderr"],
            "\n".join(home1.values()),
        ], [cfg.password, stale])
        check_forbidden_log(c, "auth-stale", log1, res1["stderr"])
        check_state_errors(c, "auth-stale", states1)

        log_path = data_dir / "aglantha.log"
        if log_path.exists():
            log_path.unlink()
        res2 = run_simulation(sim_bin, cfg, data_dir,
                              pass_out / "second-run", script2)
        err = raised_pass_result(res2, "auth-reuse")
        if err:
            raise RuntimeError(err)
        states2, missing = load_named_states(
            pass_out / "second-run", {"home": "state-home.txt"})
        if missing:
            raise RuntimeError("auth second run missing state: %s" %
                               ", ".join(missing))
        log2 = res2["log"]
        home2 = states2["home"]
        c.eq(states2, "home", "page", "home")
        c.eq(states2, "home", "page.load", "loaded")
        c.eq(states2, "home", "connection.token", "1")
        c.gt(states2, "home", "home.libraries", 0)
        c.empty(states2, "home", "auth.error")
        c.empty(states2, "home", "page.error")
        c.ok("[auth-reuse] saved token loads Home without 401 or re-auth",
             "api: got 401" not in log2 and
             "re-authenticating" not in log2 and
             "api: signed in as" not in log2 and
             "auth: session established" not in log2,
             "found auth activity in second-run log")
        c.ok("[auth-reuse] log shows direct home load",
             "home: loaded" in log2)
        check_no_secret_leak(c, "auth-reuse", [
            log2, script2, res2["stdout"], res2["stderr"],
            "\n".join(home2.values()),
        ], [cfg.password, stale])
        check_forbidden_log(c, "auth-reuse", log2, res2["stderr"])
        check_state_errors(c, "auth-reuse", states2)
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)


def run_nav_refresh_pass(c, api, cfg, meta, sim_bin, tmp_root, out_dir):
    pass_out = out_dir / "navigation-refresh"
    chosen = dict(meta["chosen"])
    item_id = chosen["item_id"]
    chosen_lib_id = chosen["library"].get("Id", "")
    other_libs = [lib for lib in meta["libraries"]
                  if lib.get("Id", "") != chosen_lib_id]
    hidden_valid = [other_libs[0].get("Id", "")] if other_libs else []
    hidden_recent = list(hidden_valid)
    extra = {
        "hidden_library_0": "stale-library-id",
        "hidden_recent_0": "stale-recent-id",
    }
    if hidden_valid:
        extra["hidden_library_1"] = hidden_valid[0]
        extra["hidden_recent_1"] = hidden_recent[0]
    visible_libs = [lib for lib in meta["libraries"]
                    if lib.get("Id", "") not in hidden_valid]
    chosen_visible_index = next(
        (i for i, lib in enumerate(visible_libs)
         if lib.get("Id", "") == chosen_lib_id), 0)
    home_expected = expected_home(api, meta, hidden_valid, hidden_recent)
    chosen["resume_ticks"] = item_position(api, item_id)
    expected_items = min(96, chosen["item_total"])
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-nav-", dir=str(tmp_root)))
    try:
        seed_settings_file(data_dir, cfg, extra=extra)
        lines = [
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert connection.token=1",
            "assert home.libraries=%d" % home_expected["libraries"],
            "assert home.sections=%d" % len(home_expected["sections"]),
            "assert settings.hidden_count=%d" % len(hidden_valid),
            "assert settings.hidden_recent_count=%d" % len(hidden_recent),
            "state state-home.txt",
            "shot nav-home.ppm",
            "chord l r",
            "wait 2",
            "waitfor home.loaded=1 30000",
            "state state-home-refreshed.txt",
        ]
        for _ in range(4):
            lines.append("tap left")
        for _ in range(chosen_visible_index):
            lines.append("tap right")
        lines += [
            "tap cross",
            "waitfor library.loaded=1 30000",
            "assert library.items=%d" % expected_items,
            "assert library.total=%d" % chosen["item_total"],
            "state state-library.txt",
            "chord l r",
            "wait 2",
            "waitfor library.loaded=1 30000",
            "assert library.items=%d" % expected_items,
            "assert library.total=%d" % chosen["item_total"],
            "state state-library-refreshed.txt",
        ]
        item_index = chosen["item_index"]
        for _ in range(item_index % 6):
            lines.append("tap right")
        for _ in range(item_index // 6):
            lines.append("tap down")
        lines += [
            "tap cross",
            "waitfor detail.loaded=1 30000",
            "assert detail.id=%s" % item_id,
            "state state-detail.txt",
            "shot nav-detail.ppm",
            "chord l r",
            "wait 2",
            "waitfor detail.loaded=1 30000",
            "assert detail.id=%s" % item_id,
            "state state-detail-refreshed.txt",
            "tap circle",
            "waitfor library.loaded=1 30000",
            "assert library.items=%d" % expected_items,
            "assert library.total=%d" % chosen["item_total"],
            "state state-library-return.txt",
            "tap circle",
            "waitfor home.loaded=1 30000",
            "assert home.sections=%d" % len(home_expected["sections"]),
            "state state-home-return.txt",
            "shot nav-home-return.ppm",
        ]
        # Second re-open cycle checks that section labels survive repeated
        # navigation and back refreshes.
        for _ in range(4):
            lines.append("tap left")
        for _ in range(chosen_visible_index):
            lines.append("tap right")
        lines += ["tap cross", "waitfor library.loaded=1 30000"]
        for _ in range(item_index % 6):
            lines.append("tap right")
        for _ in range(item_index // 6):
            lines.append("tap down")
        lines += [
            "tap cross",
            "waitfor detail.loaded=1 30000",
            "assert detail.id=%s" % item_id,
            "tap circle",
            "waitfor library.loaded=1 30000",
            "tap circle",
            "waitfor home.loaded=1 30000",
            "state state-home-return2.txt",
            "shot nav-home-return2.ppm",
            "quit",
        ]
        res = run_simulation(sim_bin, cfg, data_dir, pass_out,
                             "\n".join(lines) + "\n")
        err = raised_pass_result(res, "navigation-refresh")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out, {
            "home": "state-home.txt",
            "home-refreshed": "state-home-refreshed.txt",
            "library": "state-library.txt",
            "library-refreshed": "state-library-refreshed.txt",
            "detail": "state-detail.txt",
            "detail-refreshed": "state-detail-refreshed.txt",
            "library-return": "state-library-return.txt",
            "home-return": "state-home-return.txt",
            "home-return2": "state-home-return2.txt",
        })
        if missing:
            raise RuntimeError("navigation pass missing state dumps: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        for name in ("home", "home-refreshed", "home-return",
                     "home-return2"):
            c.eq(states, name, "page", "home")
            c.eq(states, name, "page.load", "loaded")
            c.eq(states, name, "connection.token", "1")
            c.eq(states, name, "home.libraries",
                 home_expected["libraries"])
            c.eq(states, name, "home.resume", home_expected["resume"])
            c.eq(states, name, "home.nextup", home_expected["nextup"])
            c.eq(states, name, "home.latest", home_expected["latest"])
            got_sections = state_home_sections(states[name])
            c.ok("[%s] %s section labels/counts match server" %
                 ("nav-refresh", name),
                 got_sections == home_expected["sections"],
                 "expected=%r got=%r" %
                 (home_expected["sections"], got_sections))
            c.eq(states, name, "settings.hidden_count", len(hidden_valid))
            c.eq(states, name, "settings.hidden_recent_count",
                 len(hidden_recent))
            if hidden_valid:
                c.eq(states, name, "settings.hidden.0", hidden_valid[0])
                c.eq(states, name, "settings.hidden_recent.0",
                     hidden_recent[0])
            all_hidden = [states[name].get("settings.hidden.%d" % i, "")
                          for i in range(16)]
            all_recent = [states[name].get("settings.hidden_recent.%d" % i, "")
                          for i in range(16)]
            c.ok("[%s] stale hidden ids pruned" % ("nav-refresh"),
                 "stale-library-id" not in all_hidden and
                 "stale-recent-id" not in all_recent)
        for name in ("library", "library-refreshed", "library-return"):
            c.eq(states, name, "page", "library")
            c.eq(states, name, "library.loaded", "1")
            c.eq(states, name, "library.items", expected_items)
            c.eq(states, name, "library.total", chosen["item_total"])
        for name in ("detail", "detail-refreshed"):
            c.eq(states, name, "page", "detail")
            c.eq(states, name, "detail.loaded", "1")
            c.eq(states, name, "detail.id", item_id)
            c.gt(states, name, "detail.tracks", 0)
        c.ok("[nav-refresh] L+R reloaded home/library/detail",
             log_text.count("home: request ") >= 2 and
             log_text.count("list: req ") >= 2 and
             log_text.count("detail: req ") >= 3,
             "home=%d list=%d detail=%d" % (
                 log_text.count("home: request "),
                 log_text.count("list: req "),
                 log_text.count("detail: req ")))
        check_forbidden_log(c, "nav-refresh", log_text, res["stderr"])
        check_state_errors(c, "nav-refresh", states)
        check_shots(c, "nav-refresh", pass_out,
                    ["nav-home.ppm", "nav-detail.ppm",
                     "nav-home-return.ppm", "nav-home-return2.ppm"])
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)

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

        home_expected = expected_home(api, meta)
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
                 "--script", str(script_path), "--logging",
                 "--mock-volume", str(MAIN_VOLUME)],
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
            "osd-nav": "state-osd-nav.txt",
            "osd-seeked": "state-osd-seeked.txt",
            "pre-suspend": "state-pre-suspend.txt",
            "suspended": "state-suspended.txt",
            "resumed-suspend": "state-resumed-suspend.txt",
            "volume-before": "state-volume-before.txt",
            "volume-after": "state-volume-after.txt",
            "before-target-seek": "state-before-target-seek.txt",
            "seeked": "state-seeked.txt",
            "stopped": "state-stopped.txt",
            "detail-reloaded": "state-detail-reloaded.txt",
            "resume-prompt": "state-resume-prompt.txt",
            "player2": "state-player2.txt",
            "stopped2": "state-stopped2.txt",
            "early-before-stop": "state-early-before-stop.txt",
            "stopped3": "state-stopped3.txt",
            "settings-account": "state-settings-account.txt",
            "settings-network": "state-settings-network.txt",
            "settings-library": "state-settings-library.txt",
            "settings-playback": "state-settings-playback.txt",
            "settings-system": "state-settings-system.txt",
            "diagnostics": "state-diagnostics.txt",
            "diag-bottom": "state-diag-bottom.txt",
            "diag-paused": "state-diag-paused.txt",
            "diag-paused-log": "state-diag-paused-log.txt",
            "diag-follow": "state-diag-follow.txt",
            "diag-follow-log": "state-diag-follow-log.txt",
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
                           stdout_text, stderr_text, home_expected)
        main_item_id = chosen["item_id"]
        try:
            reported2 = int(states["stopped2"].get("player.position_ticks", "0"))
            seeked_pos = int(states["seeked"].get("player.position_ticks", "0"))
            server_pos = wait_item_position(
                api, main_item_id,
                lambda p: abs(p - reported2) <= 10_000_000, timeout=10.0)
            checks.ok("server UserData position matches reported stop",
                      abs(server_pos - reported2) <= 10_000_000,
                      "reported=%d server=%d" % (reported2, server_pos))
            checks.ok("server UserData position advanced past seeked point",
                      server_pos >= seeked_pos - 10_000_000,
                      "seeked=%d server=%d" % (seeked_pos, server_pos))
            device_id = states["home"].get("connection.device_id", "")
            checks.ok("integration device id captured", bool(device_id),
                      "device_id=%r" % (device_id,))
            if device_id:
                gone = wait_no_active_session(api, device_id, main_item_id,
                                              timeout=10.0)
                checks.ok("no active server session after main stop", gone,
                          "still playing %r" %
                          active_sessions_for_device(api, device_id,
                                                     main_item_id))
            checks.ok("credentials absent from main artifacts",
                      cfg.password not in log_text and
                      cfg.password not in script_text and
                      cfg.password not in stdout_text and
                      cfg.password not in stderr_text)
        except Exception as exc:  # noqa: BLE001 - report server query errors
            checks.ok("server playback state query", False, str(exc))
        print("\n%d checks passed, %d failed" %
              (checks.passed, len(checks.failed)))
        if checks.failed:
            for name, detail in checks.failed:
                print("  FAILED: %s%s" % (name, (": " + detail) if detail else ""))
            print("artifacts kept in %s" % out_dir)
            return 1

        skipped = []
        print("\nrunning exit-while-playing pass...")
        run_exit_pass(checks, api, cfg, meta, sim_bin, data_dir, out_dir)
        print("running SD buffer / playback cache pass...")
        run_sd_pass(checks, api, cfg, meta, sim_bin, tmp_root, out_dir)
        print("running local subtitle pass...")
        run_subtitle_pass(checks, api, cfg, meta, sim_bin, tmp_root,
                          out_dir, skipped)
        print("running auth stale-token / reuse pass...")
        run_auth_pass(checks, api, cfg, meta, sim_bin, tmp_root, out_dir)
        print("running navigation / refresh / prune pass...")
        run_nav_refresh_pass(checks, api, cfg, meta, sim_bin, tmp_root,
                             out_dir)

        print("\n%d checks passed, %d failed" %
              (checks.passed, len(checks.failed)))
        if skipped:
            print("%d skipped: %s" % (len(skipped), "; ".join(skipped)))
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
