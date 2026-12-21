# SPDX-License-Identifier: GPL-3.0-or-later
"""SD buffer / playback cache scenario."""
import shutil
import tempfile
from pathlib import Path

from ..api import (detail_nav_lines, item_position, seed_settings_file,
                   start_play_lines)
from ..harness import (check_forbidden_log, check_shots,
                       check_state_errors, check_stopped_clean,
                       load_named_states, raised_pass_result,
                       run_simulation)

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
