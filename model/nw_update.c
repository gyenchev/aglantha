/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Update manifest fetch, EBOOT/zip download and the support-bundle file.
 * All of it runs on the network worker: the UI queues a request id and reads
 * one bounded result later. */
#include "model/nw_internal.h"
#include "model/diag.h"
#include "model/update.h"
#include "io/http.h"
#include "base/log.h"
#include "base/mem.h"
#include "base/str.h"
#include "port/port.h"

#define UPDATE_CONNECT_TIMEOUT_MS 30000

static void post_update(NetWorker *w, const NwUpdateEvent *ev)
{
    nw_lock(w);
    w->update = *ev;
    w->update_ready = 1;
    nw_unlock(w);
}

static void post_download(NetWorker *w, const NwDownloadEvent *ev)
{
    nw_lock(w);
    w->download = *ev;
    w->download_ready = 1;
    w->update_active = 0;
    nw_unlock(w);
}

/* Resolves a full http:// URL into the client's (host, port, path) shape.
 * pf_conn_set_url keeps the path in base_path; the HTTP client wants it as the
 * request target, so it is moved out. */
static PfResult resolve_url(const char *url, char *path, size_t pathcap,
                            PfConnConfig *conn, char *err, size_t errcap)
{
    PfResult r;
    if (!url || !url[0]) {
        snprintf(err, errcap, "No update URL is configured");
        return PF_E_ARG;
    }
    if (strlen(url) >= UPDATE_URL_MAX) {
        snprintf(err, errcap, "The update URL is too long");
        return PF_E_ARG;
    }
    pf_conn_defaults(conn);
    r = pf_conn_set_url(conn, url);
    if (conn->tls) {
        snprintf(err, errcap,
                 "That update source is HTTPS; this build has no TLS (ACC-1)");
        return PF_E_UNSUPPORTED;
    }
    if (r != PF_OK) {
        snprintf(err, errcap, "The update URL is not valid");
        return PF_E_PARSE;
    }
    pf_strlcpy(path, conn->base_path[0] ? conn->base_path : "/", pathcap);
    conn->base_path[0] = 0;
    return PF_OK;
}

static int ensure_online(char *err, size_t errcap)
{
    PfResult r = port_net_ensure(UPDATE_CONNECT_TIMEOUT_MS);
    if (r != PF_OK) {
        snprintf(err, errcap, "%s",
                 r == PF_E_TIMEOUT ? "Wi-Fi connection timed out"
                                   : "Wi-Fi is not connected");
        return 0;
    }
    return 1;
}

static void check_fail(NwUpdateEvent *ev, const char *err)
{
    ev->ok = 0;
    ev->configured = 1;
    pf_strlcpy(ev->err, err && err[0] ? err : "Update check failed",
               sizeof(ev->err));
}

void nw_job_update_check(NetWorker *w, NetJob *j)
{
    NwUpdateEvent ev;
    PfUpdateManifest m;
    char manifest[NW_UPDATE_MANIFEST_CAP];
    char base[UPDATE_URL_MAX];
    char err[API_ERR_MAX] = "";
    char path[320];
    size_t len = 0;
    PfResult r;

    memset(&ev, 0, sizeof(ev));
    memset(&m, 0, sizeof(m));
    ev.req = j->req;
    ev.ok = 1;
    pf_strlcpy(ev.current, PF_VERSION, sizeof(ev.current));

    if (w->update_url[0]) {
        PfConnConfig conn;
        PfHttpResult hr;
        char verr[160] = "";
        if (nw_vpn_sync(w, verr, sizeof(verr)) != 0) {
            check_fail(&ev, verr[0] ? verr : "VPN is not ready");
            post_update(w, &ev);
            return;
        }
        if (!ensure_online(err, sizeof(err))) {
            check_fail(&ev, err);
            post_update(w, &ev);
            return;
        }
        r = resolve_url(w->update_url, path, sizeof(path), &conn, err,
                        sizeof(err));
        if (r != PF_OK) {
            check_fail(&ev, err);
            post_update(w, &ev);
            return;
        }
        pf_strlcpy(base, w->update_url, sizeof(base));
        memset(&hr, 0, sizeof(hr));
        r = pf_http_request(&conn, "GET", path, "Accept: text/plain\r\n",
                            NULL, 0, (uint8_t *)manifest, sizeof(manifest) - 1,
                            &hr, err, sizeof(err));
        if (r != PF_OK) {
            pf_logf("update: manifest fetch failed: %s", err);
            check_fail(&ev, err);
            post_update(w, &ev);
            return;
        }
        len = hr.body_len;
        manifest[len] = 0;
    } else {
        char local[320];
        ev.from_file = 1;
        if (!nw_path_join_checked(local, sizeof(local), port_data_dir(),
                                  "update.txt")) {
            check_fail(&ev, "The update.txt path is too long");
            post_update(w, &ev);
            return;
        }
        if (!port_fs_exists(local)) {
            ev.ok = 1;
            ev.configured = 0;
            pf_strlcpy(ev.err,
                       "No update source. Put update.txt next to EBOOT.PBP or "
                       "set update_url in settings.txt.",
                       sizeof(ev.err));
            post_update(w, &ev);
            return;
        }
        r = port_fs_read_file(local, manifest, sizeof(manifest) - 1, &len);
        if (r != PF_OK) {
            check_fail(&ev, "Could not read update.txt");
            post_update(w, &ev);
            return;
        }
        manifest[len] = 0;
        base[0] = 0;
    }

    r = pf_update_parse_manifest(manifest, len, &m);
    if (r == PF_E_UNSUPPORTED) {
        check_fail(&ev, "The manifest points at HTTPS; this build has no TLS");
        post_update(w, &ev);
        return;
    }
    if (r != PF_OK) {
        check_fail(&ev, "The update manifest is malformed");
        post_update(w, &ev);
        return;
    }

    pf_strlcpy(ev.version, m.version, sizeof(ev.version));
    pf_strlcpy(ev.notes, m.notes, sizeof(ev.notes));
    ev.size = m.size;
    ev.newer = pf_version_compare(m.version, PF_VERSION) > 0;

    if (base[0])
        pf_url_resolve(base, m.url, ev.url, sizeof(ev.url));
    else
        pf_strlcpy(ev.url, m.url, sizeof(ev.url));
    if (!pf_has_prefix(ev.url, "http://")) {
        check_fail(&ev,
                   "The manifest download URL must be an absolute http:// URL");
        post_update(w, &ev);
        return;
    }

    ev.ok = 1;
    ev.configured = 1;
    pf_logf("update: source %s, installed %s, available %s%s",
            ev.from_file ? "update.txt" : "update_url", ev.current, ev.version,
            ev.newer ? " (newer)" : "");
    post_update(w, &ev);
}

typedef struct DownloadSink {
    NetWorker   *w;
    int          fd;
    unsigned long written;
    int          failed;
} DownloadSink;

static int download_chunk(void *ctx, const uint8_t *data, size_t len)
{
    DownloadSink *d = (DownloadSink *)ctx;
    size_t off = 0;
    while (off < len) {
        int n = port_fs_write(d->fd, data + off, (int)(len - off));
        if (n <= 0) {
            d->failed = 1;
            return 0;
        }
        off += (size_t)n;
    }
    d->written += (unsigned long)len;
    nw_lock(d->w);
    d->w->update_bytes = d->written;
    nw_unlock(d->w);
    return 1;
}

void nw_job_update_download(NetWorker *w, NetJob *j)
{
    NwDownloadEvent ev;
    DownloadSink sink;
    PfConnConfig conn;
    PfHttpResult hr;
    char path[320];
    char target[320];
    char name[32];
    char err[API_ERR_MAX] = "";
    PfResult r;

    memset(&ev, 0, sizeof(ev));
    ev.req = j->req;
    pf_update_target_name(j->url, name, sizeof(name));

    if (!nw_path_join_checked(target, sizeof(target), port_data_dir(), name)) {
        pf_strlcpy(ev.err, "The update path is too long", sizeof(ev.err));
        post_download(w, &ev);
        return;
    }
    r = resolve_url(j->url, path, sizeof(path), &conn, err, sizeof(err));
    if (r != PF_OK) {
        pf_strlcpy(ev.err, err, sizeof(ev.err));
        post_download(w, &ev);
        return;
    }
    sink.w = w;
    sink.written = 0;
    sink.failed = 0;
    sink.fd = port_fs_open(target,
                           PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC,
                           0644);
    if (sink.fd < 0) {
        pf_strlcpy(ev.err, "Could not open the update file on the Memory Stick",
                   sizeof(ev.err));
        post_download(w, &ev);
        return;
    }
    nw_lock(w);
    w->update_active = 1;
    w->update_bytes = 0;
    w->update_total = j->ticks > 0 ? (unsigned long)j->ticks : 0;
    nw_unlock(w);

    memset(&hr, 0, sizeof(hr));
    r = pf_http_get_stream(&conn, path, "Accept: */*\r\n", download_chunk, &sink,
                           &hr, err, sizeof(err));
    port_fs_close(sink.fd);
    if (r != PF_OK || sink.failed) {
        port_fs_remove(target);
        pf_strlcpy(ev.err,
                   sink.failed ? "Could not write the update file"
                               : (err[0] ? err : "Update download failed"),
                   sizeof(ev.err));
        pf_logf("update: download failed: %s", ev.err);
        post_download(w, &ev);
        return;
    }
    if (j->ticks > 0 && (unsigned long)j->ticks != sink.written) {
        port_fs_remove(target);
        snprintf(ev.err, sizeof(ev.err),
                 "Download was incomplete (%lu of %lu bytes)",
                 sink.written, (unsigned long)j->ticks);
        pf_logf("update: %s", ev.err);
        post_download(w, &ev);
        return;
    }

    ev.ok = 1;
    ev.bytes = sink.written;
    pf_strlcpy(ev.name, name, sizeof(ev.name));
    pf_strlcpy(ev.path, target, sizeof(ev.path));
    pf_logf("update: saved %s (%lu bytes)", target, sink.written);
    post_download(w, &ev);
}

void nw_diag_abandon(NetWorker *w, int req, const char *err)
{
    nw_lock(w);
    if (w->diag_text) pf_mem_free(w->diag_text);
    w->diag_text = NULL;
    w->diag_text_len = 0;
    w->diag_busy = 0;
    nw_unlock(w);
    nw_post_diag(w, req, 0, NULL, err);
}

void nw_job_diag_export(NetWorker *w, NetJob *j)
{
    char *text;
    size_t len;
    char path[320];
    int r;

    nw_lock(w);
    text = w->diag_text;
    len = w->diag_text_len;
    w->diag_text = NULL;
    w->diag_text_len = 0;
    nw_unlock(w);

    if (!text) {
        nw_post_diag(w, j->req, 0, NULL, "Nothing to export");
        return;
    }
    if (!nw_path_join_checked(path, sizeof(path), port_data_dir(),
                              "aglantha-support.txt")) {
        pf_mem_free(text);
        nw_lock(w);
        w->diag_busy = 0;
        nw_unlock(w);
        nw_post_diag(w, j->req, 0, NULL, "The support file path is too long");
        return;
    }
    r = port_fs_write_file_atomic(path, text, len);
    pf_mem_free(text);
    nw_lock(w);
    w->diag_busy = 0;
    nw_unlock(w);
    if (r != PF_OK) {
        pf_logf("diag: could not write %s", path);
        nw_post_diag(w, j->req, 0, NULL,
                     "Could not write the support bundle to the Memory Stick");
        return;
    }
    pf_logf("diag: saved %s (%u bytes)", path, (unsigned)len);
    nw_post_diag(w, j->req, 1, path, NULL);
}
