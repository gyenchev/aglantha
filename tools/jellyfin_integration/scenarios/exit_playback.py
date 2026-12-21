# SPDX-License-Identifier: GPL-3.0-or-later
"""Exit-while-playing report ordering scenario."""
import re

from ..api import (active_sessions_for_device, detail_nav_lines,
                   item_position, wait_item_position,
                   wait_no_active_session)
from ..harness import (check_forbidden_log, check_state_errors,
                       load_named_states, raised_pass_result,
                       run_simulation)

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
