/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The hardware volume keys stop at 30/30.  The app keeps the real volume one
 * notch lower and spends each "+" press on a 3 dB PCM boost step, so the
 * top of the scale keeps going.  The same keys walk the boost back down. */
#include "app/app.h"
#include "base/log.h"
#include "port/port.h"
#include "view/metrics.h"
#include "view/text.h"
#include "view/widget.h"

#include <stdio.h>

#define VOL_POLL_MS  40

/* Below the header and clear of the player deck at the bottom. */
#define VOL_OSD_MS   2000u

/* The overlay shrinks with the UI size like the player deck. */
static int vol_px(int v)
{
    int idx = ui_metrics_index();
    if (idx == 2) return (v * 2 + 1) / 3;
    if (idx == 1) return (v * 4 + 2) / 5;
    return v;
}

static int vol_percent(int volume)
{
    if (volume < 0) volume = 0;
    if (volume >= PF_VOLUME_ANCHOR) return 100;
    /* The anchor is the top of the plain scale; the 30th step exists only so
     * a further "+" can be seen and spent on the boost. */
    return (volume * 100 + PF_VOLUME_ANCHOR / 2) / PF_VOLUME_ANCHOR;
}

void app_volume_init(App *a)
{
    int set_volume = -1;
    int saved;
    int volume;

    if (!a) return;
    saved = a->cfg.audio_boost_db;
    volume = port_volume_get();
    a->cfg.audio_boost_db = pf_volume_start(&a->vol_ratchet, saved, volume,
                                           port_now_ms(), &set_volume);
    /* The first poll must not pop the overlay for our own arming write. */
    a->vol_seen = set_volume >= 0 ? set_volume : volume;
    a->vol_poll_at = port_now_ms();
    a->vol_osd_until = 0;
    a->vol_muted = 0;
    if (volume < 0) {
        pf_logf("volume: hardware volume unavailable; boost stays manual");
        return;
    }
    {
        int muted = port_volume_get_mute();
        if (muted >= 0) a->vol_muted = muted;
    }
    if (a->cfg.audio_boost_db != saved) {
        a->cfg.dirty = 1;
        pf_logf("volume: %d/30 at start; saved boost %+d dB dropped",
                volume, saved);
    } else {
        pf_logf("volume: %d/30 at start; boost %+d dB", volume,
                a->cfg.audio_boost_db);
    }
    if (set_volume >= 0) {
        if (port_volume_set(set_volume) != 0)
            pf_logf("volume: cannot arm %d/30 for the boost keys", set_volume);
        else
            pf_logf("volume: armed at %d/30 for the boost keys", set_volume);
    }
    port_audio_set_boost_db(a->cfg.audio_boost_db);
}

static void vol_show(App *a, int display, int boost, uint32_t now)
{
    a->vol_osd_vol = display;
    a->vol_osd_boost = boost;
    a->vol_osd_until = now + VOL_OSD_MS;
}

static void vol_poll(App *a, uint32_t now)
{
    int volume;
    int mute;
    int set_volume = -1;
    int boost_changed = 0;
    int mute_changed = 0;
    int shown;
    int display;

    if (!a || !a->vol_ratchet.ok) return;
    a->vol_poll_at = now;
    shown = a->vol_seen;
    /* The settings page and the player keys write the same field; keep the
     * ratchet in step so a manual change is not spent on the next volume key. */
    if (a->cfg.audio_boost_db != a->vol_ratchet.boost_db)
        a->vol_ratchet.boost_db = a->cfg.audio_boost_db;

    volume = port_volume_get();
    if (volume < 0) {
        a->vol_ratchet.ok = 0;
        return;
    }
    a->vol_ratchet.boost_db = pf_volume_poll(&a->vol_ratchet, volume, now,
                                             &set_volume, &boost_changed);
    if (!a->vol_ratchet.ok) {
        pf_logf("volume: firmware did not accept the volume write; boost keys off");
        return;
    }
    if (set_volume >= 0) port_volume_set(set_volume);

    if (a->vol_ratchet.boost_db != a->cfg.audio_boost_db) {
        a->cfg.audio_boost_db = a->vol_ratchet.boost_db;
        a->cfg.dirty = 1;
        port_audio_set_boost_db(a->cfg.audio_boost_db);
        boost_changed = 1;
    }

    mute = port_volume_get_mute();
    if (mute >= 0 && mute != a->vol_muted) {
        a->vol_muted = mute;
        mute_changed = 1;
        pf_logf("volume: %s", mute ? "muted" : "unmuted");
    }

    if (volume == shown && !boost_changed && !mute_changed) return;
    if (volume != shown && !boost_changed && !mute_changed)
        pf_logf("volume: key read %d, write %d, boost %+d dB", volume,
                set_volume, a->vol_ratchet.boost_db);
    /* The ratchet spends the press before the level is drawn, so the overlay
     * always shows the state the user is about to hear. */
    display = a->vol_ratchet.boost_db > 0 ? PF_VOLUME_TOP
                                          : (set_volume >= 0 ? set_volume
                                                             : volume);
    a->vol_seen = set_volume >= 0 ? set_volume : volume;
    vol_show(a, display, a->vol_ratchet.boost_db, now);
}

void app_volume_tick(App *a)
{
    uint32_t now;
    if (!a || !a->vol_ratchet.ok) return;
    now = port_now_ms();
    if ((uint32_t)(now - a->vol_poll_at) < VOL_POLL_MS) return;
    vol_poll(a, now);
}

/* Player Up/Down: the same control as the console volume keys. */
void app_volume_step(App *a, int dir)
{
    int set_volume = -1;
    uint32_t now;
    int display;

    if (!a || !a->vol_ratchet.ok) return;
    now = port_now_ms();
    vol_poll(a, now);            /* absorb any key still in flight */
    if (!a->vol_ratchet.ok) return;

    a->vol_ratchet.boost_db = pf_volume_key(&a->vol_ratchet, dir, now,
                                            &set_volume, NULL);
    if (set_volume >= 0) port_volume_set(set_volume);
    if (a->vol_ratchet.boost_db != a->cfg.audio_boost_db) {
        a->cfg.audio_boost_db = a->vol_ratchet.boost_db;
        a->cfg.dirty = 1;
        port_audio_set_boost_db(a->cfg.audio_boost_db);
    }
    a->vol_seen = set_volume >= 0 ? set_volume : a->vol_ratchet.last;
    display = a->vol_ratchet.boost_db > 0 ? PF_VOLUME_TOP : a->vol_seen;
    vol_show(a, display, a->vol_ratchet.boost_db, now);
    pf_logf("volume: pad %+d -> %d, boost %+d dB", dir, a->vol_seen,
            a->vol_ratchet.boost_db);
}

void app_volume_draw(App *a, const Theme *t)
{
    char level[24];
    char boost[16];
    uint32_t now;
    int pct;
    int x, y, i;
    int w, h, bar_x, bar_w, bar_h;
    int filled;
    uint16_t fill;

    if (!a || !t) return;
    now = port_now_ms();
    /* 0 means "never shown"; comparing it to a large uptime would otherwise
     * look like a deadline in the future once the clock passes 2^31 ms. */
    if (a->vol_osd_until == 0 ||
        (int32_t)(now - a->vol_osd_until) >= 0) return;

    pct = vol_percent(a->vol_osd_vol);
    w = vol_px(236);
    h = vol_px(46);
    x = (PORT_SCREEN_W - w) / 2;
    y = vol_px(30);
    ui_panel(t, x, y, w, h,
             ui_mix(t->panel, t->panel_hi, 1, 2),
             a->vol_osd_boost > 0 ? t->accent : t->accent_dim);

    text_draw(x + vol_px(10), y + vol_px(6), "Volume", 1, t->text_dim);
    if (a->vol_muted) {
        i = x + w - vol_px(10) - text_width("Muted", 1);
        text_draw(i, y + vol_px(6), "Muted", 1, t->warn);
    } else {
        snprintf(level, sizeof(level), "%d%%", pct);
        i = x + w - vol_px(10) - text_width(level, 1);
        text_draw(i, y + vol_px(6), level, 1, t->text);
        if (a->vol_osd_boost > 0) {
            snprintf(boost, sizeof(boost), "+%d dB", a->vol_osd_boost);
            text_draw(i - vol_px(8) - text_width(boost, 1),
                      y + vol_px(6), boost, 1, t->accent);
        }
    }

    bar_x = x + vol_px(10);
    bar_w = w - vol_px(20);
    bar_h = vol_px(7);
    filled = (a->vol_osd_vol * 30 + PF_VOLUME_ANCHOR / 2) / PF_VOLUME_ANCHOR;
    if (filled > 30) filled = 30;
    if (a->vol_muted)
        fill = t->warn;
    else
        fill = a->vol_osd_boost > 0 ? t->accent : t->text_dim;
    for (i = 0; i < 30; i++) {
        int x0 = bar_x + bar_w * i / 30;
        int x1 = bar_x + bar_w * (i + 1) / 30;
        port_rect(x0, y + vol_px(28), x1 - x0 - 1, bar_h,
                  i < filled ? fill : t->panel);
    }
}
