# SPDX-License-Identifier: GPL-3.0-or-later
"""Jellyfin HTTP API, discovery and server-state helpers."""
import json
import time
import urllib.error
import urllib.parse
import urllib.request

from .common import HOME_ITEMS, IMAGE_SUBTITLE_CODECS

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
