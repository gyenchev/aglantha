# SPDX-License-Identifier: GPL-3.0-or-later
"""Stale-token 401 re-authentication and saved-token reuse scenario."""
import os
import shutil
import tempfile
import time
from pathlib import Path

from ..api import seed_settings_file
from ..harness import (check_forbidden_log, check_no_secret_leak,
                       check_state_errors, load_named_states,
                       raised_pass_result, run_simulation)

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
