/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/log.h"
#include "port/port.h"
#include "view/text.h"

void app_save_settings(App *a)
{
    if (!a) return;
    if (!a->settings_path[0]) return;
    if (settings_save(&a->cfg, a->settings_path) != PF_OK)
        pf_logf("settings: save failed");
    else
        pf_logf("settings: saved");
}

void app_apply_ui_scale(App *a)
{
    if (!a) return;
    if (a->cfg.ui_size >= 2) text_set_scale(2, 3);
    else if (a->cfg.ui_size == 1) text_set_scale(4, 5);
    else text_set_scale(1, 1);
}

void app_apply_settings(App *a, int clear_auth)
{
    if (!a) return;
    app_apply_ui_scale(a);
    settings_ensure_device_id(&a->cfg);
    a->cfg.dirty = 1;
    port_cpu_set(a->cfg.cpu_mhz);
    port_net_set_preferred_profile(a->cfg.network_profile);
    pf_log_set_enabled(a->cfg.logging);
    if (a->worker) nw_set_config(a->worker, &a->cfg, clear_auth);
}
