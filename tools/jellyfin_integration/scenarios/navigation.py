# SPDX-License-Identifier: GPL-3.0-or-later
"""Home/Library/Detail refresh, prune and navigation scenario."""
import shutil
import tempfile
from pathlib import Path

from ..api import (expected_home, item_position, seed_settings_file,
                   state_home_sections)
from ..harness import (check_forbidden_log, check_shots,
                       check_state_errors, load_named_states,
                       raised_pass_result, run_simulation)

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
