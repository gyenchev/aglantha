# SPDX-License-Identifier: GPL-3.0-or-later
"""Local subtitle fetch, track switching and cleanup scenario."""
import re
import shutil
import tempfile
from pathlib import Path

from ..api import (detail_nav_lines, discover_subtitle, item_position,
                   seed_settings_file, start_play_lines)
from ..harness import (check_forbidden_log, check_shots,
                       check_state_errors, check_stopped_clean,
                       load_named_states, raised_pass_result,
                       run_simulation)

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
