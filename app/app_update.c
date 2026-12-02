/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Update check and download, driven from Settings -> System. */
#include "app/app_internal.h"
#include "base/log.h"
#include "port/port.h"

void app_update_check(App *a)
{
    if (!a) return;
    a->update_state = LOADING;
    a->update_configured = 0;
    a->update_available = 0;
    a->update_err[0] = 0;
    memset(&a->update, 0, sizeof(a->update));
    a->update_dl_state = 0;
    a->update_dl_bytes = 0;
    a->update_dl_total = 0;
    a->update_dl_path[0] = 0;
    a->update_req = app_next_req(a);
    if (!a->worker) {
        a->update_state = ERROR;
        pf_strlcpy(a->update_err, "The network worker is not running",
                   sizeof(a->update_err));
        return;
    }
    /* The worker copies update_url in the config pass before the job. */
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_update_check(a->worker, a->update_req);
    pf_logf("update: check requested (%s)", a->cfg.update_url[0]
                                                ? "update_url" : "update.txt");
}

void app_update_download(App *a)
{
    if (!a) return;
    if (a->update_dl_state == 1) return;
    if (!a->worker) {
        app_toast(a, "The network worker is not running", 1);
        return;
    }
    if (!a->update_available || !a->update.url[0]) {
        app_toast(a, "No update download is available", 1);
        return;
    }
    a->update_dl_state = 1;
    a->update_dl_req = app_next_req(a);
    a->update_dl_bytes = 0;
    a->update_dl_total = (int)(a->update.size > 0x7FFFFFFFul
                                   ? 0x7FFFFFFFul : a->update.size);
    a->update_dl_path[0] = 0;
    nw_request_update_download(a->worker, a->update_dl_req, a->update.url,
                               (long long)a->update.size);
    app_toast(a, "Downloading the update...", 0);
}

void app_take_update(App *a)
{
    NwUpdateEvent ue;
    NwDownloadEvent de;
    if (!a || !a->worker) return;

    while (nw_take_update(a->worker, &ue)) {
        if (ue.req != a->update_req) continue;
        a->update_configured = ue.configured;
        a->update_available = ue.ok && ue.configured && ue.newer;
        a->update_state = ue.ok ? LOADED : ERROR;
        pf_strlcpy(a->update_err, ue.err, sizeof(a->update_err));
        memset(&a->update, 0, sizeof(a->update));
        pf_strlcpy(a->update.version, ue.version, sizeof(a->update.version));
        pf_strlcpy(a->update.url, ue.url, sizeof(a->update.url));
        pf_strlcpy(a->update.notes, ue.notes, sizeof(a->update.notes));
        a->update.size = ue.size;
        /* The text renderer has no newline glyph; notes are one wrapped
         * paragraph on screen.  The worker keeps the original lines. */
        {
            char *c = a->update.notes;
            for (; *c; c++)
                if (*c == '\n' || *c == '\r') *c = ' ';
        }
    }

    while (nw_take_download(a->worker, &de)) {
        if (de.req != a->update_dl_req) continue;
        a->update_dl_state = de.ok ? 2 : 3;
        a->update_dl_bytes = (int)de.bytes;
        pf_strlcpy(a->update_dl_path, de.path, sizeof(a->update_dl_path));
        if (de.ok) {
            pf_strlcpy(a->update_err, "", sizeof(a->update_err));
            app_toast(a, "Update saved. Quit, then replace the EBOOT file.", 0);
        } else {
            pf_strlcpy(a->update_err, de.err[0] ? de.err : "Update failed",
                       sizeof(a->update_err));
            app_toast(a, a->update_err, 1);
        }
    }

    if (a->update_dl_state == 1 && a->worker) {
        int active = 0;
        unsigned long bytes = 0, total = 0;
        (void)active;
        nw_update_progress(a->worker, &active, &bytes, &total);
        if (bytes > 0x7FFFFFFFul) bytes = 0x7FFFFFFFul;
        if (total > 0x7FFFFFFFul) total = 0x7FFFFFFFul;
        a->update_dl_bytes = (int)bytes;
        if (total) a->update_dl_total = (int)total;
    }
}
