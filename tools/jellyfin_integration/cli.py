# SPDX-License-Identifier: GPL-3.0-or-later
"""Command-line orchestration for the real-Jellyfin integration suite."""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from .common import ROOT, resolve_config
from .api import (JellyfinAPI, active_sessions_for_device, discover,
                  expected_home, MAIN_VOLUME, wait_item_position,
                  wait_no_active_session)
from .harness import load_named_states, read_state, save_logs
from .scenarios.main import build_script, check_all
from .scenarios.exit_playback import run_exit_pass
from .scenarios.sd_cache import run_sd_pass
from .scenarios.subtitles import run_subtitle_pass
from .scenarios.auth import run_auth_pass
from .scenarios.navigation import run_nav_refresh_pass
from .scenarios.ui import check_main_ui_shots, run_ui_pass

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
        check_main_ui_shots(checks, out_dir)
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
        run_ui_pass(checks, api, cfg, meta, sim_bin, tmp_root, out_dir)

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
