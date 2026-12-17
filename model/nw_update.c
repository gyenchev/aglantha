/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GitHub releases list and staged EBOOT download.  Everything runs on the
 * single network worker; the UI reads bounded result slots. */
#include "model/nw_internal.h"
#include "model/update.h"
#include "model/zip.h"
#include "io/http.h"
#include "base/json.h"
#include "base/log.h"
#include "base/mem.h"
#include "port/port.h"

/* Turns a full URL into the (host, port, path) shape the HTTP client wants.
 * pf_conn_set_url keeps the request path in base_path; move it out.  Shared
 * with the issue report. */
PfResult nw_resolve_url(const char *url, char *path, size_t pathcap,
                        PfConnConfig *conn, char *err, size_t errcap)
{
    PfResult r;
    if (!url || !url[0]) {
        snprintf(err, errcap, "No update URL is available");
        return PF_E_ARG;
    }
    if (strlen(url) >= PF_UPDATE_URL_MAX) {
        snprintf(err, errcap, "The update URL is too long");
        return PF_E_ARG;
    }
    pf_conn_defaults(conn);
    r = pf_conn_set_url(conn, url);
    if (r != PF_OK) {
        snprintf(err, errcap, "The update URL is not valid");
        return PF_E_PARSE;
    }
    pf_strlcpy(path, conn->base_path[0] ? conn->base_path : "/", pathcap);
    conn->base_path[0] = 0;
    /* GitHub is public; keep update checks, downloads and reports off the
     * tunnel so they work while the VPN is down or still connecting. */
    conn->no_vpn = 1;
    return PF_OK;
}

/* GitHub sends a JSON {"message": ...} for API errors (rate limit, missing
 * repo).  Surface it instead of a bare status code.  Shared with the issue
 * report. */
void nw_format_http_error(char *err, size_t cap, const char *body,
                          size_t len, int status, const char *fallback)
{
    static PfArena arena;
    static uint8_t arena_mem[8192];
    PfJson *root = NULL;
    const char *msg = NULL;

    if (body && len > 0) {
        pf_arena_init(&arena, arena_mem, sizeof(arena_mem));
        if (pf_json_parse(body, len, &arena, &root) == PF_OK)
            msg = pf_json_str(pf_json_get(root, "message"), NULL);
    }
    if (msg && msg[0])
        snprintf(err, cap, "GitHub: %s (HTTP %d)", msg, status);
    else if (status > 0)
        snprintf(err, cap, "GitHub returned HTTP %d %s", status,
                 pf_http_status_text(status));
    else
        snprintf(err, cap, "%s", fallback && fallback[0]
                                     ? fallback : "GitHub request failed");
}

static int ensure_buffers(NetWorker *w)
{
    int ok = 1;
    nw_lock(w);
    if (!w->update_body) {
        w->update_body = (uint8_t *)pf_mem_alloc(NW_UPDATE_BODY_CAP);
        if (!w->update_body) ok = 0;
    }
    nw_unlock(w);
    return ok;
}

void nw_job_update_list(NetWorker *w, NetJob *j)
{
    NwUpdateListEvent ev;
    PfUpdateList list;
    PfConnConfig conn;
    PfHttpResult hr;
    char path[PF_UPDATE_URL_MAX];
    char err[API_ERR_MAX] = "";
    PfResult r;

    memset(&ev, 0, sizeof(ev));
    ev.req = j->req;
    memset(&list, 0, sizeof(list));

    if (!ensure_buffers(w)) {
        snprintf(ev.err, sizeof(ev.err), "No memory for the update list");
        goto done;
    }

    r = nw_resolve_url(pf_update_api_url(), path, sizeof(path), &conn, err,
                    sizeof(err));
    if (r != PF_OK) goto fail;

    memset(w->update_body, 0, NW_UPDATE_BODY_CAP);
    memset(&hr, 0, sizeof(hr));
    r = pf_http_request(&conn, "GET", path,
                        "Accept: application/vnd.github+json\r\n",
                        NULL, 0, w->update_body, NW_UPDATE_BODY_CAP - 1,
                        &hr, err, sizeof(err));
    ((char *)w->update_body)[hr.body_len] = 0;
    if (r != PF_OK) {
        char msg[API_ERR_MAX];
        nw_format_http_error(msg, sizeof(msg), (const char *)w->update_body,
                          hr.body_len, hr.status, err);
        pf_strlcpy(ev.err, msg, sizeof(ev.err));
        goto done;
    }

    r = pf_update_parse_releases((const char *)w->update_body, hr.body_len,
                                 &list);
    if (r != PF_OK) {
        snprintf(ev.err, sizeof(ev.err),
                 "The GitHub release list is not valid JSON");
        goto done;
    }

    ev.ok = 1;
    ev.list = list;
    pf_logf("update: %d stable release(s)%s%s", list.count,
            list.count > 0 ? ", latest " : "",
            list.count > 0 ? list.releases[0].tag : "");
    goto done;

fail:
    pf_strlcpy(ev.err, err[0] ? err : "Update check failed", sizeof(ev.err));
done:
    if (!ev.ok) pf_logf("update: list failed: %s", ev.err);
    nw_lock(w);
    /* 128 KB is only needed while parsing the response; release it so a later
     * video playback has the largest possible contiguous block. */
    pf_mem_free(w->update_body);
    w->update_body = NULL;
    w->update_list = ev;
    w->update_list_ready = 1;
    nw_unlock(w);
}

typedef struct UpdateSink {
    NetWorker    *w;
    int           staged_fd;
    int           tmp_fd;
    unsigned long written;
    unsigned long expected;
    int           failed;
    char          err[API_ERR_MAX];
} UpdateSink;

static int write_all(int fd, const uint8_t *data, size_t len)
{
    while (len > 0) {
        int n = port_fs_write(fd, data, (int)len);
        if (n <= 0) return 0;
        data += n;
        len -= (size_t)n;
    }
    return 1;
}

static int update_chunk(void *ctx, const uint8_t *data, size_t len)
{
    UpdateSink *s = (UpdateSink *)ctx;
    if (s->expected > 0 && s->written + len > s->expected) {
        pf_strlcpy(s->err, "The asset is larger than GitHub reported",
                   sizeof(s->err));
        s->failed = 1;
        return 0;
    }
    if (!write_all(s->staged_fd, data, len) ||
        (s->tmp_fd >= 0 && !write_all(s->tmp_fd, data, len))) {
        pf_strlcpy(s->err, "Could not write the update file",
                   sizeof(s->err));
        s->failed = 1;
        return 0;
    }
    s->written += (unsigned long)len;
    nw_lock(s->w);
    s->w->update_bytes = s->written;
    nw_unlock(s->w);
    return 1;
}

static void update_zip_progress(void *ud, unsigned long done,
                                unsigned long total)
{
    NetWorker *w = (NetWorker *)ud;
    if (!w) return;
    if (total > 0 && done > total) done = total;
    nw_lock(w);
    w->update_phase = NW_UPDATE_PHASE_INSTALL;
    w->update_bytes = done;
    w->update_total = total;
    nw_unlock(w);
}

void nw_job_update_download(NetWorker *w, NetJob *j)
{
    NwUpdateDownloadEvent ev;
    UpdateSink sink;
    PfConnConfig conn;
    PfHttpResult hr;
    PfUpdatePending pending;
    char pending_text[PF_UPDATE_PENDING_MAX];
    char dir[PF_UPDATE_PATH_MAX], staged[PF_UPDATE_PATH_MAX];
    char tmp[PF_UPDATE_PATH_MAX], pending_path[PF_UPDATE_PATH_MAX];
    char target[PF_UPDATE_PATH_MAX], path[PF_UPDATE_URL_MAX];
    char zip_path[PF_UPDATE_PATH_MAX], pkg_dir[PF_UPDATE_PATH_MAX];
    char download_path[PF_UPDATE_PATH_MAX];
    char err[API_ERR_MAX] = "";
    uint8_t head[4];
    size_t head_len = 0;
    uint32_t actual = 0, eboot_size = 0;
    int package = j->package ? 1 : 0;
    PfResult r;
    int ok = 0;

    memset(&ev, 0, sizeof(ev));
    memset(&pending, 0, sizeof(pending));
    ev.req = j->req;
    pf_strlcpy(ev.version, j->name, sizeof(ev.version));

    if (j->ticks <= 0) {
        snprintf(ev.err, sizeof(ev.err), "GitHub did not report an asset size");
        goto done;
    }
    /* A new download starts from a clean staging area; a leftover pending
     * file must never be mixed with a different release. */
    pf_update_clean_staging(port_data_dir());
    if (pf_path_join(dir, sizeof(dir), port_data_dir(), "staging") >= sizeof(dir) ||
        pf_path_join(zip_path, sizeof(zip_path), dir, "package.zip") >= sizeof(zip_path) ||
        pf_path_join(pkg_dir, sizeof(pkg_dir), dir, "pkg") >= sizeof(pkg_dir) ||
        pf_path_join(staged, sizeof(staged), pkg_dir, "EBOOT.PBP") >= sizeof(staged) ||
        pf_path_join(tmp, sizeof(tmp), port_data_dir(), "EBOOT.PBP.tmp") >= sizeof(tmp) ||
        pf_path_join(target, sizeof(target), port_data_dir(), "EBOOT.PBP") >= sizeof(target) ||
        pf_path_join(pending_path, sizeof(pending_path), port_data_dir(),
                     "update.pending") >= sizeof(pending_path)) {
        snprintf(ev.err, sizeof(ev.err), "The update path is too long");
        goto done;
    }
    r = nw_resolve_url(j->url, path, sizeof(path), &conn, err, sizeof(err));
    if (r != PF_OK) {
        pf_strlcpy(ev.err, err, sizeof(ev.err));
        goto done;
    }
    if (port_fs_mkdir(dir) != 0) {
        snprintf(ev.err, sizeof(ev.err),
                 "Could not create the staging folder");
        goto done;
    }

    if (!package) {
        /* A bare EBOOT still stages the canonical file and the tmp twin. */
        pf_strlcpy(download_path, staged, sizeof(download_path));
    } else {
        pf_strlcpy(download_path, zip_path, sizeof(download_path));
    }

    memset(&sink, 0, sizeof(sink));
    sink.w = w;
    sink.expected = (unsigned long)j->ticks;
    sink.staged_fd = port_fs_open(download_path,
                                  PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                                      PORT_OPEN_TRUNC, 0777);
    sink.tmp_fd = package ? -1 :
                  port_fs_open(tmp, PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                                        PORT_OPEN_TRUNC, 0777);
    if (sink.staged_fd < 0 || (!package && sink.tmp_fd < 0)) {
        if (sink.staged_fd >= 0) port_fs_close(sink.staged_fd);
        if (sink.tmp_fd >= 0) port_fs_close(sink.tmp_fd);
        pf_update_clean_staging(port_data_dir());
        snprintf(ev.err, sizeof(ev.err),
                 "Could not open the update files on the Memory Stick");
        goto done;
    }

    nw_lock(w);
    w->update_phase = NW_UPDATE_PHASE_DOWNLOAD;
    w->update_bytes = 0;
    w->update_total = (unsigned long)j->ticks;
    nw_unlock(w);

    memset(&hr, 0, sizeof(hr));
    r = pf_http_get_stream(&conn, path, "Accept: application/octet-stream\r\n",
                           update_chunk, &sink, &hr, err, sizeof(err));
    port_fs_close(sink.staged_fd);
    if (sink.tmp_fd >= 0) port_fs_close(sink.tmp_fd);
    nw_lock(w);
    w->update_phase = NW_UPDATE_PHASE_INSTALL;
    w->update_bytes = package ? 0 : (unsigned long)sink.expected;
    w->update_total = (unsigned long)sink.expected;
    nw_unlock(w);

    if (r != PF_OK || sink.failed) {
        pf_update_clean_staging(port_data_dir());
        pf_strlcpy(ev.err,
                   sink.failed && sink.err[0]
                       ? sink.err
                       : (err[0] ? err : "Update download failed"),
                   sizeof(ev.err));
        goto done;
    }
    if (port_fs_stat(download_path, &actual, NULL) != PF_OK ||
        actual != sink.expected) {
        snprintf(ev.err, sizeof(ev.err),
                 "Download was incomplete (%lu of %lu bytes)",
                 (unsigned long)actual, sink.expected);
        pf_update_clean_staging(port_data_dir());
        goto done;
    }

    if (package) {
        r = pf_zip_extract(zip_path, pkg_dir, "PSP/GAME/AGLANTHA/",
                           update_zip_progress, w, err, sizeof(err));
        port_fs_remove(zip_path);
        if (r != PF_OK) {
            snprintf(ev.err, sizeof(ev.err), "%s",
                     err[0] ? err : "The update package could not be extracted");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        if (port_fs_stat(staged, &eboot_size, NULL) != PF_OK ||
            eboot_size <= 4) {
            snprintf(ev.err, sizeof(ev.err),
                     "The update package has no EBOOT.PBP");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        if (port_fs_read_file(staged, head, sizeof(head), &head_len) != PF_OK)
            head_len = 0;
        if (!pf_update_asset_ok(head, head_len, eboot_size, 0)) {
            snprintf(ev.err, sizeof(ev.err),
                     "The package EBOOT.PBP is not valid");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        r = pf_update_copy_file(staged, tmp, err, sizeof(err));
        if (r != PF_OK) {
            snprintf(ev.err, sizeof(ev.err), "%s",
                     err[0] ? err : "Could not stage the package EBOOT");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        pending.size = eboot_size;
        pending.package = 1;
        pf_strlcpy(pending.pkg, pkg_dir, sizeof(pending.pkg));
    } else {
        if (port_fs_stat(tmp, &actual, NULL) != PF_OK) {
            snprintf(ev.err, sizeof(ev.err), "The staged copy is missing");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        if (actual != sink.expected) {
            snprintf(ev.err, sizeof(ev.err),
                     "Download was incomplete (%lu of %lu bytes)",
                     (unsigned long)actual, sink.expected);
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        if (port_fs_read_file(tmp, head, sizeof(head), &head_len) != PF_OK)
            head_len = 0;
        if (!pf_update_asset_ok(head, head_len, actual, sink.expected)) {
            snprintf(ev.err, sizeof(ev.err),
                     "The downloaded file is not an EBOOT.PBP");
            pf_update_clean_staging(port_data_dir());
            goto done;
        }
        pending.size = sink.written;
    }

    nw_lock(w);
    w->update_phase = NW_UPDATE_PHASE_INSTALL;
    w->update_bytes = 1;
    w->update_total = 1;
    nw_unlock(w);

    pf_strlcpy(pending.version, j->name, sizeof(pending.version));
    pf_strlcpy(pending.target, target, sizeof(pending.target));
    pf_strlcpy(pending.staged, staged, sizeof(pending.staged));
    pf_strlcpy(pending.tmp, tmp, sizeof(pending.tmp));
    r = pf_update_pending_format(&pending, pending_text, sizeof(pending_text));
    if (r != PF_OK) {
        pf_update_clean_staging(port_data_dir());
        snprintf(ev.err, sizeof(ev.err),
                 "The update metadata does not fit its buffer");
        goto done;
    }
    r = port_fs_write_file_atomic(pending_path, pending_text,
                                  strlen(pending_text));
    if (r != PF_OK) {
        pf_update_clean_staging(port_data_dir());
        snprintf(ev.err, sizeof(ev.err),
                 "Could not write update.pending to the Memory Stick");
        goto done;
    }

    port_fs_sync();
    pf_log_flush();
    ev.ok = 1;
    ev.bytes = sink.written;
    pf_strlcpy(ev.staged, staged, sizeof(ev.staged));
    pf_logf("update: staged %s (%lu bytes)%s", staged, sink.written,
            package ? " from the release zip" : "");
    ok = 1;

done:
    if (!ok) pf_logf("update: download failed: %s", ev.err);
    nw_lock(w);
    w->update = ev;
    w->update_ready = 1;
    w->update_phase = NW_UPDATE_PHASE_IDLE;
    w->update_bytes = 0;
    w->update_total = 0;
    nw_unlock(w);
}
