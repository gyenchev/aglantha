/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Software update: GitHub release list, staged EBOOT download and the
 * self-commit that runs on the first frames of the staged build. */
#include "app/app_internal.h"
#include "base/log.h"
#include "port/port.h"

static void update_reset_download(App *a)
{
    a->update_dl_state = 0;
    a->update_dl_phase = 0;
    a->update_install_pct = 0;
    a->update_dl_bytes = 0;
    a->update_dl_total = 0;
    a->update_launch_pending = 0;
    a->update_staged[0] = 0;
    a->update_version[0] = 0;
    a->update_err[0] = 0;
}

void app_update_check(App *a)
{
    if (!a) return;
    if (a->update_dl_state == 1) {
        app_toast(a, "The update download is still running", 0);
        return;
    }
    if (a->update_state == LOADING) return;
    a->update_state = LOADING;
    a->update_err[0] = 0;
    memset(&a->update_list, 0, sizeof(a->update_list));
    update_reset_download(a);
    a->update_req = app_next_req(a);
    if (!a->worker) {
        a->update_state = ERROR;
        pf_strlcpy(a->update_err, "The network worker is not running",
                   sizeof(a->update_err));
        return;
    }
    nw_request_update_list(a->worker, a->update_req);
    pf_logf("update: checking %s", pf_update_api_url());
}

static int update_selected(const App *a)
{
    Page *p = app_page((App *)a);
    int i;
    if (!p || p->id != PAGE_UPDATE) return 0;
    i = p->focus;
    if (i < 0) i = 0;
    if (i >= a->update_list.count) i = a->update_list.count - 1;
    return i > 0 ? i : 0;
}

void app_update_confirm(App *a)
{
    const PfUpdateRelease *rel;
    char msg[160];
    if (!a) return;
    if (a->update_list.count <= 0) {
        app_toast(a, "No release is available to install", 1);
        return;
    }
    if (a->update_dl_state == 1) {
        app_toast(a, "The update is still downloading", 0);
        return;
    }
    if (a->update_dl_state == 2) {
        app_toast(a, "The update is already installing", 0);
        return;
    }
    a->update_sel = update_selected(a);
    rel = &a->update_list.releases[a->update_sel];
    if (pf_version_compare(rel->version, PF_VERSION) == 0) {
        app_toast(a, "That version is already installed", 0);
        return;
    }
    snprintf(msg, sizeof(msg), "Install %s? Aglantha will restart.", rel->tag);
    app_confirm_open(a, APP_CONFIRM_UPDATE, "Install update", msg);
}

void app_update_install(App *a)
{
    const PfUpdateRelease *rel;
    if (!a || !a->worker) return;
    if (a->update_list.count <= 0) return;
    if (a->update_sel < 0 || a->update_sel >= a->update_list.count)
        a->update_sel = 0;
    rel = &a->update_list.releases[a->update_sel];
    if (!rel->url[0] || rel->size == 0) {
        app_toast(a, "That release has no EBOOT.PBP asset", 1);
        return;
    }
    a->update_dl_state = 1;
    a->update_dl_phase = 1;
    a->update_install_pct = 0;
    a->update_dl_req = app_next_req(a);
    a->update_dl_bytes = 0;
    a->update_dl_total = rel->size;
    a->update_launch_pending = 0;
    a->update_staged[0] = 0;
    pf_strlcpy(a->update_version, rel->version, sizeof(a->update_version));
    nw_request_update_download(a->worker, a->update_dl_req, rel->url,
                               rel->size, rel->version, rel->package);
    pf_logf("update: downloading %s (%lu bytes)", rel->tag, rel->size);
}

void app_take_update(App *a)
{
    NwUpdateListEvent le;
    NwUpdateDownloadEvent de;
    if (!a || !a->worker) return;

    while (nw_take_update_list(a->worker, &le)) {
        Page *p;
        if (le.req != a->update_req) continue;
        if (le.ok) {
            a->update_list = le.list;
            a->update_state = LOADED;
            a->update_err[0] = 0;
            pf_logf("update: %d release(s) available", le.list.count);
        } else {
            a->update_list.count = 0;
            a->update_state = ERROR;
            pf_strlcpy(a->update_err,
                       le.err[0] ? le.err : "The update check failed",
                       sizeof(a->update_err));
        }
        p = app_page(a);
        if (p && p->id == PAGE_UPDATE) {
            p->focus = 0;
            p->scroll = 0;
        }
    }

    while (nw_take_update(a->worker, &de)) {
        if (de.req != a->update_dl_req) continue;
        if (de.ok) {
            a->update_dl_state = 2;
            a->update_dl_phase = 0;
            a->update_install_pct = 100;
            a->update_dl_bytes = de.bytes;
            pf_strlcpy(a->update_staged, de.staged,
                       sizeof(a->update_staged));
            pf_strlcpy(a->update_version, de.version,
                       sizeof(a->update_version));
            a->update_launch_at = port_now_ms() + APP_UPDATE_LAUNCH_DELAY_MS;
            a->update_launch_pending = 1;
            app_toast(a, "Update ready - restarting soon...", 0);
            pf_logf("update: staged %s, launching from the UI", de.staged);
        } else {
            a->update_dl_state = 3;
            a->update_dl_phase = 0;
            pf_strlcpy(a->update_err,
                       de.err[0] ? de.err : "The update download failed",
                       sizeof(a->update_err));
            app_toast(a, a->update_err, 1);
        }
    }
}

void app_update_tick(App *a)
{
    if (!a || !a->worker) return;
    if (a->update_dl_state == 1) {
        int phase = NW_UPDATE_PHASE_IDLE;
        unsigned long bytes = 0, total = 0;
        nw_update_progress(a->worker, &phase, &bytes, &total);
        if (phase == NW_UPDATE_PHASE_INSTALL) {
            a->update_dl_phase = 2;
            if (total > 0) {
                int pct = (int)(bytes * 100ul / total);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                a->update_install_pct = pct;
            } else {
                a->update_install_pct = 0;
            }
        } else if (phase == NW_UPDATE_PHASE_DOWNLOAD) {
            a->update_dl_phase = 1;
            a->update_dl_bytes = bytes;
            if (total) a->update_dl_total = total;
        }
    }
    if (a->update_dl_state != 2 || !a->update_launch_pending) return;
    if ((int32_t)(port_now_ms() - a->update_launch_at) < 0) return;

    a->update_launch_pending = 0;
    if (!a->update_staged[0]) {
        a->update_dl_state = 3;
        a->update_dl_phase = 0;
        pf_strlcpy(a->update_err, "The staged update path is empty",
                   sizeof(a->update_err));
        return;
    }
    pf_logf("update: launching staged build %s", a->update_staged);
    port_fs_sync();
    pf_log_flush();
    {
        int rc = port_update_launch(a->update_staged);
        char path[PF_UPDATE_PATH_MAX];
        /* A successful launch never returns.  If it does, the old process is
         * still alive.  Drop the pending marker so the next boot cannot retry
         * the failed launch, but keep staging/EBOOT.PBP available for the
         * manual fallback while this session is running. */
        if (pf_path_join(path, sizeof(path), a->data_dir, "update.pending")
                < sizeof(path))
            port_fs_remove(path);
        if (pf_path_join(path, sizeof(path), a->data_dir, "EBOOT.PBP.tmp")
                < sizeof(path))
            port_fs_remove(path);
        a->update_dl_state = 3;
        a->update_dl_phase = 0;
        snprintf(a->update_err, sizeof(a->update_err),
                 "Automatic install did not start (error %d). Quit Aglantha, "
                 "then replace EBOOT.PBP with staging/EBOOT.PBP.",
                 rc);
        pf_logf("update: staged launch returned %d", rc);
        app_toast(a, "Could not install automatically. See the update page.",
                  1);
    }
}

void app_update_boot_commit(App *a)
{
    char version[PF_UPDATE_VERSION_MAX];
    char detail[200];
    int r;
    if (!a) return;
    if (!a->update_files_ok) {
        pf_logf("update: package files failed; keeping the old EBOOT");
        app_toast(a, "Update files failed; the old EBOOT is intact.", 1);
        return;
    }
    version[0] = 0;
    detail[0] = 0;
    r = pf_update_commit_eboot(a->data_dir, version, sizeof(version), detail,
                               sizeof(detail));
    if (r == PF_UPDATE_COMMITTED) {
        char msg[120];
        pf_logf("update: %s", detail);
        snprintf(msg, sizeof(msg), "Updated to %s", version);
        app_toast(a, msg, 0);
    } else if (r < 0) {
        pf_logf("update: commit failed: %s", detail);
        app_toast(a, "Update install failed; the old EBOOT is intact.", 1);
    } else {
        pf_logf("update: %s", detail);
    }
}
