# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-simulator execution, state dumps and assertion helpers."""
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

from .common import FORBIDDEN_LOG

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


def read_ppm(path):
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
    return w, h, pix


def read_ppm_info(path):
    w, h, pix = read_ppm(path)
    colors = set()
    step = max(1, len(pix) // 6000)
    for k in range(0, len(pix) - 2, step * 3):
        colors.add(pix[k:k + 3])
        if len(colors) > 8:
            break
    return w, h, len(colors)


def count_bright(pix, w, h, x0, y0, x1, y1, min_lum=95.0):
    x0 = max(0, x0)
    y0 = max(0, y0)
    x1 = min(w, x1)
    y1 = min(h, y1)
    count = 0
    for y in range(y0, y1):
        row = y * w * 3
        for x in range(x0, x1):
            i = row + x * 3
            lum = (0.2126 * pix[i] + 0.7152 * pix[i + 1] +
                   0.0722 * pix[i + 2])
            if lum >= min_lum:
                count += 1
    return count


def count_colors(pix, limit=24):
    colors = set()
    step = max(1, len(pix) // 20000)
    for k in range(0, len(pix) - 2, step * 3):
        colors.add(pix[k:k + 3])
        if len(colors) >= limit:
            break
    return len(colors)


def check_render(c, pass_name, path, kind="page"):
    """Check that a screenshot has visible content in the right screen bands."""
    try:
        w, h, pix = read_ppm(path)
    except Exception as exc:  # noqa: BLE001 - report artifact failure
        c.ok("[%s] render %s readable" % (pass_name, path.name), False, str(exc))
        return
    prefix = "[%s] %s" % (pass_name, path.name)
    c.ok("%s is 480x272" % prefix, w == 480 and h == 272,
         "size=%dx%d" % (w, h))
    if w != 480 or h != 272:
        return
    colors = count_colors(pix)
    c.ok("%s has rendered colours" % prefix, colors >= 4,
         "colours=%d" % colors)
    if kind == "player_osd":
        top = count_bright(pix, w, h, 0, 0, 300, 42)
        mid = count_bright(pix, w, h, 50, 55, 430, 212)
        bottom = count_bright(pix, w, h, 0, 206, 480, 272)
        c.ok("%s OSD top status has text" % prefix, top >= 12,
             "bright=%d" % top)
        c.ok("%s OSD controls/caption are centred" % prefix, mid >= 80,
             "bright=%d" % mid)
        c.ok("%s OSD status strip/rail rendered" % prefix, bottom >= 20,
             "bright=%d" % bottom)
        return
    header = count_bright(pix, w, h, 0, 0, 300, 24)
    footer = count_bright(pix, w, h, 0, 248, 480, 272)
    body = count_bright(pix, w, h, 0, 26, 480, 248)
    c.ok("%s header title rendered" % prefix, header >= 12,
         "bright=%d" % header)
    c.ok("%s footer hints rendered" % prefix, footer >= 12,
         "bright=%d" % footer)
    c.ok("%s body content rendered" % prefix, body >= 40,
         "bright=%d" % body)
    if kind == "settings":
        tabs = count_bright(pix, w, h, 0, 24, 480, 58)
        c.ok("%s settings tab bar rendered" % prefix, tabs >= 12,
             "bright=%d" % tabs)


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

def save_logs(out_dir, data_dir, stdout_text, stderr_text, script_text):
    (out_dir / "script.txt").write_text(script_text, encoding="utf-8")
    (out_dir / "sim-stdout.log").write_text(stdout_text or "", encoding="utf-8")
    (out_dir / "sim-stderr.log").write_text(stderr_text or "", encoding="utf-8")
    src = data_dir / "aglantha.log"
    log_path = out_dir / "aglantha.log"
    if src.exists():
        shutil.copyfile(src, log_path)
    return log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
