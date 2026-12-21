# SPDX-License-Identifier: GPL-3.0-or-later
"""UI rendering, layout and font regression scenarios."""
import shutil
import tempfile
from pathlib import Path

from ..common import ROOT
from ..api import seed_settings_file
from ..harness import (check_forbidden_log, check_render, check_state_errors,
                       load_named_states, raised_pass_result, run_simulation)


def check_main_ui_shots(c, out_dir, pass_name="main-ui"):
    """Verify the main pass screenshots render in the expected screen bands."""
    shots = [
        ("01-home.ppm", "home"),
        ("02-library.ppm", "library"),
        ("03-detail.ppm", "detail"),
        ("05-player-osd.ppm", "player_osd"),
        ("07-detail-stopped.ppm", "detail"),
        ("08-settings-account.ppm", "settings"),
        ("09-settings-playback.ppm", "settings"),
        ("10-settings-system.ppm", "settings"),
        ("11-diagnostics.ppm", "page"),
        ("12-player2-stopped.ppm", "detail"),
        ("13-early-stopped.ppm", "detail"),
    ]
    for name, kind in shots:
        check_render(c, pass_name, out_dir / name, kind)


def _settings_system_font_lines():
    lines = [
        "tap select",
        "waitfor page=settings 5000",
        "assert settings.tab=0",
        "tap r",
        "tap r",
        "tap r",
        "tap r",
        "wait 2",
        "assert settings.tab=4",
        "tap down",
        "tap down",
        "tap down",
        "wait 2",
        "assert settings.focus=3",
    ]
    return lines


def _run_font_bundle_pass(c, api, cfg, sim_bin, tmp_root, out_dir, pass_name):
    pass_out = out_dir / pass_name
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-font-",
                                     dir=str(tmp_root)))
    try:
        # A stale/differently-cased default filename must normalize to the
        # bundled row, with no fonts/ directory present.
        seed_settings_file(data_dir, cfg, extra={
            "ui_font": "dejavusans.ttf",
            "ui_size": 0,
        })
        script = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert connection.token=1",
            "assert font.selected=DejaVuSans.ttf",
            "assert font.default=DejaVuSans.ttf",
            "assert font.ascii=1",
            "assert font.cyrillic=1",
            "assert font.choices=1",
            "state state-bundled-home.txt",
            "shot 01-font-bundled-home.ppm",
        ] + _settings_system_font_lines() + [
            "state state-font-settings.txt",
            "shot 02-font-settings.ppm",
            "quit",
        ]) + "\n"
        res = run_simulation(sim_bin, cfg, data_dir, pass_out / "bundled",
                             script)
        err = raised_pass_result(res, "ui-font-bundled")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out / "bundled", {
            "home": "state-bundled-home.txt",
            "settings": "state-font-settings.txt",
        })
        if missing:
            raise RuntimeError("font bundled pass missing states: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        c.eq(states, "home", "page", "home")
        c.eq(states, "home", "page.load", "loaded")
        c.eq(states, "home", "settings.ui_font", "")
        c.eq(states, "home", "font.selected", "DejaVuSans.ttf")
        c.eq(states, "home", "font.default", "DejaVuSans.ttf")
        c.eq(states, "home", "font.ascii", "1")
        c.eq(states, "home", "font.cyrillic", "1")
        c.eq(states, "home", "font.choices", "1")
        c.eq(states, "home", "font.choice.0", "")
        c.eq(states, "settings", "page", "settings")
        c.eq(states, "settings", "settings.tab", "4")
        c.eq(states, "settings", "settings.focus", "3")
        c.eq(states, "settings", "font.choices", "1")
        c.ok("[ui-font] bundled default font logged",
             "font: DejaVuSans.ttf bundled" in log_text)
        c.ok("[ui-font] bundled default needs no fonts/ directory",
             "font: cannot load" not in log_text and
             "font: selected face unavailable" not in log_text and
             "font: DejaVuSans.ttf bundled" in log_text)
        check_forbidden_log(c, "ui-font-bundled", log_text, res["stderr"])
        check_state_errors(c, "ui-font-bundled", states)
        check_render(c, "ui-font-bundled",
                     pass_out / "bundled" / "01-font-bundled-home.ppm", "home")
        check_render(c, "ui-font-bundled",
                     pass_out / "bundled" / "02-font-settings.ppm", "settings")

        # Add a duplicate default name (different case), AppleDouble metadata
        # and one valid optional face: the picker must expose exactly two rows.
        fonts_dir = data_dir / "fonts"
        fonts_dir.mkdir(exist_ok=True)
        source_fonts = ROOT / "third_party" / "fonts"
        shutil.copyfile(source_fonts / "DejaVuSans.ttf",
                        fonts_dir / "dejavusans.ttf")
        shutil.copyfile(source_fonts / "NotoSans-Regular.ttf",
                        fonts_dir / "NotoSans-Regular.ttf")
        shutil.copyfile(source_fonts / "NotoSans-Regular.ttf",
                        fonts_dir / "._NotoSans-Regular.ttf")

        script2 = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert connection.token=1",
            "assert font.choices=2",
            "assert font.choice.1=NotoSans-Regular.ttf",
            "state state-font-choices.txt",
        ] + _settings_system_font_lines() + [
            "state state-font-picker.txt",
            "shot 03-font-picker.ppm",
            "tap right",
            "wait 2",
            "assert font.selected=NotoSans-Regular.ttf",
            "assert settings.ui_font=NotoSans-Regular.ttf",
            "state state-font-noto.txt",
            "shot 04-font-noto.ppm",
            "tap right",
            "wait 2",
            "assert font.selected=DejaVuSans.ttf",
            "state state-font-restored.txt",
            "shot 05-font-restored.ppm",
            "quit",
        ]) + "\n"
        res2 = run_simulation(sim_bin, cfg, data_dir,
                              pass_out / "picker", script2)
        err = raised_pass_result(res2, "ui-font-picker")
        if err:
            raise RuntimeError(err)
        states2, missing = load_named_states(pass_out / "picker", {
            "choices": "state-font-choices.txt",
            "picker": "state-font-picker.txt",
            "noto": "state-font-noto.txt",
            "restored": "state-font-restored.txt",
        })
        if missing:
            raise RuntimeError("font picker pass missing states: %s" %
                               ", ".join(missing))
        log2 = res2["log"]
        c.eq(states2, "choices", "font.choices", "2")
        c.eq(states2, "choices", "font.choice.0", "")
        c.eq(states2, "choices", "font.choice.1", "NotoSans-Regular.ttf")
        c.eq(states2, "picker", "settings.tab", "4")
        c.eq(states2, "picker", "settings.focus", "3")
        c.eq(states2, "noto", "font.selected", "NotoSans-Regular.ttf")
        c.eq(states2, "noto", "settings.ui_font", "NotoSans-Regular.ttf")
        c.eq(states2, "restored", "font.selected", "DejaVuSans.ttf")
        c.eq(states2, "restored", "settings.ui_font", "")
        c.ok("[ui-font] optional face loaded",
             "font: NotoSans-Regular.ttf loaded" in log2)
        check_forbidden_log(c, "ui-font-picker", log2, res2["stderr"])
        check_state_errors(c, "ui-font-picker", states2)
        check_render(c, "ui-font-picker",
                     pass_out / "picker" / "03-font-picker.ppm", "settings")
        check_render(c, "ui-font-picker",
                     pass_out / "picker" / "04-font-noto.ppm", "settings")
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)


def _run_font_fallback_pass(c, api, cfg, sim_bin, tmp_root, out_dir):
    pass_out = out_dir / "font-missing-fallback"
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-fontfb-",
                                     dir=str(tmp_root)))
    try:
        seed_settings_file(data_dir, cfg, extra={
            "ui_font": "missing-face.ttf",
        })
        script = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert font.selected=DejaVuSans.ttf",
            "assert font.default=DejaVuSans.ttf",
            "assert font.ascii=1",
            "assert font.choices=1",
            "state state-fallback.txt",
            "shot 01-font-fallback-home.ppm",
            "quit",
        ]) + "\n"
        res = run_simulation(sim_bin, cfg, data_dir, pass_out, script)
        err = raised_pass_result(res, "ui-font-fallback")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out, {
            "home": "state-fallback.txt",
        })
        if missing:
            raise RuntimeError("font fallback pass missing states: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        c.eq(states, "home", "page", "home")
        c.eq(states, "home", "page.load", "loaded")
        c.eq(states, "home", "settings.ui_font", "")
        c.eq(states, "home", "font.selected", "DejaVuSans.ttf")
        c.eq(states, "home", "font.ascii", "1")
        c.ok("[ui-font] missing selected face falls back to bundled default",
             "font: selected face unavailable; using the default" in log_text)
        check_forbidden_log(c, "ui-font-fallback", log_text, res["stderr"])
        check_state_errors(c, "ui-font-fallback", states)
        check_render(c, "ui-font-fallback",
                     pass_out / "01-font-fallback-home.ppm", "home")
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)


def _run_small_ui_pass(c, api, cfg, sim_bin, tmp_root, out_dir):
    pass_out = out_dir / "ui-extra-small"
    data_dir = Path(tempfile.mkdtemp(prefix="aglantha-int-xs-",
                                     dir=str(tmp_root)))
    try:
        seed_settings_file(data_dir, cfg, extra={"ui_size": 2})
        script = "\n".join([
            "waitfor home.loaded=1 60000",
            "assert auth.loaded=1",
            "assert connection.token=1",
            "assert settings.ui_size=2",
            "state state-home.txt",
            "shot 01-xs-home.ppm",
            "tap select",
            "waitfor page=settings 5000",
            "assert settings.tab=0",
            "state state-tab0.txt",
            "shot 02-xs-settings-account.ppm",
            "tap r",
            "wait 2",
            "assert settings.tab=1",
            "state state-tab1.txt",
            "shot 03-xs-settings-network.ppm",
            "tap r",
            "wait 2",
            "assert settings.tab=2",
            "state state-tab2.txt",
            "shot 04-xs-settings-library.ppm",
            "tap r",
            "wait 2",
            "assert settings.tab=3",
            "state state-tab3.txt",
            "shot 05-xs-settings-playback.ppm",
            "tap r",
            "wait 2",
            "assert settings.tab=4",
            "state state-tab4.txt",
            "shot 06-xs-settings-system.ppm",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "tap down",
            "wait 2",
            "assert settings.focus=11",
            "tap cross",
            "waitfor page=diagnostics 5000",
            "wait 5",
            "state state-diagnostics.txt",
            "shot 07-xs-diagnostics.ppm",
            "tap circle",
            "waitfor page=settings 5000",
            "tap circle",
            "waitfor page=home 5000",
            "waitfor home.loaded=1 30000",
            "state state-home-return.txt",
            "quit",
        ]) + "\n"
        res = run_simulation(sim_bin, cfg, data_dir, pass_out, script)
        err = raised_pass_result(res, "ui-extra-small")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out, {
            "home": "state-home.txt",
            "home-return": "state-home-return.txt",
            "diagnostics": "state-diagnostics.txt",
        })
        if missing:
            raise RuntimeError("extra-small UI pass missing states: %s" %
                               ", ".join(missing))
        log_text = res["log"]
        c.eq(states, "home", "page", "home")
        c.eq(states, "home", "settings.ui_size", "2")
        c.eq(states, "home-return", "page", "home")
        c.eq(states, "home-return", "page.load", "loaded")
        c.eq(states, "diagnostics", "page", "diagnostics")
        c.eq(states, "diagnostics", "page.title", "Diagnostics")
        for name, kind in (
            ("01-xs-home.ppm", "home"),
            ("02-xs-settings-account.ppm", "settings"),
            ("03-xs-settings-network.ppm", "settings"),
            ("04-xs-settings-library.ppm", "settings"),
            ("05-xs-settings-playback.ppm", "settings"),
            ("06-xs-settings-system.ppm", "settings"),
            ("07-xs-diagnostics.ppm", "page"),
        ):
            check_render(c, "ui-extra-small", pass_out / name, kind)
        check_forbidden_log(c, "ui-extra-small", log_text, res["stderr"])
        check_state_errors(c, "ui-extra-small", states)
    finally:
        shutil.rmtree(data_dir, ignore_errors=True)

    # The OSD is the one player overlay that can be captured deterministically
    # without decoding video pixels; check its scaled layout at Extra small.
    mock_data = Path(tempfile.mkdtemp(prefix="aglantha-int-xs-osd-",
                                      dir=str(tmp_root)))
    try:
        mock_data.mkdir(exist_ok=True)
        (mock_data / "settings.txt").write_text(
            "ui_size=2\nlogging=1\nsetup_done=1\n", encoding="utf-8")
        script = "\n".join([
            "wait 30",
            "tap triangle",
            "wait 4",
            "assert player.osd=1",
            "assert settings.ui_size=2",
            "state state-osd.txt",
            "shot 08-xs-player-osd.ppm",
            "quit",
        ]) + "\n"
        res = run_simulation(sim_bin, cfg, mock_data,
                             pass_out / "mock-osd", script,
                             extra_args=["--mock-player", "osd"])
        err = raised_pass_result(res, "ui-extra-small-osd")
        if err:
            raise RuntimeError(err)
        states, missing = load_named_states(pass_out / "mock-osd", {
            "osd": "state-osd.txt",
        })
        if missing:
            raise RuntimeError("OSD UI pass missing states: %s" %
                               ", ".join(missing))
        c.eq(states, "osd", "player.osd", "1")
        c.eq(states, "osd", "settings.ui_size", "2")
        check_render(c, "ui-extra-small-osd",
                     pass_out / "mock-osd" / "08-xs-player-osd.ppm",
                     "player_osd")
        check_state_errors(c, "ui-extra-small-osd", states)
    finally:
        shutil.rmtree(mock_data, ignore_errors=True)


def run_ui_pass(c, api, cfg, meta, sim_bin, tmp_root, out_dir):
    print("running UI rendering / layout / font pass...")
    _run_small_ui_pass(c, api, cfg, sim_bin, tmp_root, out_dir)
    _run_font_bundle_pass(c, api, cfg, sim_bin, tmp_root, out_dir,
                          "ui-font-bundled")
    _run_font_fallback_pass(c, api, cfg, sim_bin, tmp_root, out_dir)
