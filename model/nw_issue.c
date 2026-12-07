/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Sends the current run's log to the GitHub issues API.  The token comes from
 * the UI (sealed on the Memory Stick) and never reaches the log. */
#include "model/nw_internal.h"
#include "model/update.h"
#include "io/http.h"
#include "base/report.h"
#include "base/mem.h"
#include "base/log.h"
#include "port/port.h"

#define ISSUE_URL_MAX 256
#define ISSUE_HEADER_MAX 384
#define ISSUE_RESP_MAX 4096
#define ISSUE_SCRATCH \
    (PF_REPORT_LOG_MAX + PF_REPORT_BODY_MAX + PF_REPORT_JSON_MAX + ISSUE_RESP_MAX)

void nw_job_issue(NetWorker *w, NetJob *j)
{
    NwIssueEvent ev;
    NwStats st;
    PfConnConfig conn;
    PfHttpResult hr;
    char path[ISSUE_URL_MAX];
    char headers[ISSUE_HEADER_MAX];
    char title[PF_REPORT_TITLE_MAX];
    char meta[400];
    char token[PF_REPORT_TOKEN_MAX];
    char err[API_ERR_MAX] = "";
    char host[sizeof(w->conn.host)];
    char user[sizeof(w->conn.user)];
    uint32_t freemem = 0, maxblock = 0;
    uint8_t *scratch = NULL;
    char *log, *body, *json, *resp;
    size_t json_len;
    size_t log_len;
    int number = 0;
    PfResult r;

    memset(&ev, 0, sizeof(ev));
    ev.req = j->req;
    memset(&st, 0, sizeof(st));
    memset(&hr, 0, sizeof(hr));
    memset(token, 0, sizeof(token));

    /* The UI serialises reports, so the single token slot is still ours. */
    nw_lock(w);
    pf_strlcpy(token, w->issue_token, sizeof(token));
    memset(w->issue_token, 0, sizeof(w->issue_token));
    nw_unlock(w);
    if (!token[0]) {
        snprintf(ev.err, sizeof(ev.err), "No GitHub report token is configured");
        goto done;
    }

    r = pf_report_title(j->report_id, title, sizeof(title));
    if (r != PF_OK) {
        snprintf(ev.err, sizeof(ev.err), "The report has no title");
        goto done;
    }

    scratch = (uint8_t *)pf_mem_alloc(ISSUE_SCRATCH);
    if (!scratch) {
        snprintf(ev.err, sizeof(ev.err), "No memory for the report");
        goto done;
    }
    log = (char *)scratch;
    body = log + PF_REPORT_LOG_MAX;
    json = body + PF_REPORT_BODY_MAX;
    resp = json + PF_REPORT_JSON_MAX;

    nw_get_stats(w, &st);
    port_memory_info(&freemem, &maxblock);
    /* The file keeps several runs so a broken-network run can be reported
     * after a reconnect or restart; the ring is the fallback. */
    log_len = pf_log_tail(log, PF_REPORT_LOG_MAX);
    if (log_len == 0) pf_log_ring(log, PF_REPORT_LOG_MAX);
    snprintf(meta, sizeof(meta),
             "- Aglantha %s · %s · CPU %d MHz\n"
             "- RAM: %u KB free, largest block %u KB\n"
             "- VPN: %s\n"
             "- Requests: %d done, %d queued\n"
             "- Poster cache: %d entries, %u KB\n"
             "- Log: %s\n",
             PF_VERSION, port_platform_name(), port_cpu_mhz(),
             (unsigned)(freemem / 1024), (unsigned)(maxblock / 1024),
             st.vpn_enabled ? st.vpn_state : "off", st.jobs_done, st.pending,
             st.cache_entries, (unsigned)(st.cache_bytes / 1024),
             log_len ? "this run and earlier runs" : "this run only");

    /* The public lane runs beside the API lane, which may replace w->conn
     * when the user edits the server settings. */
    nw_lock(w);
    pf_strlcpy(host, w->conn.host, sizeof(host));
    pf_strlcpy(user, w->conn.user, sizeof(user));
    nw_unlock(w);
    r = pf_report_body(j->report_id, meta, log, host, user, body,
                       PF_REPORT_BODY_MAX);
    if (r != PF_OK) {
        snprintf(ev.err, sizeof(ev.err), "The report body is too long");
        goto done;
    }
    r = pf_report_json(title, body, json, PF_REPORT_JSON_MAX);
    if (r != PF_OK) {
        snprintf(ev.err, sizeof(ev.err), "The report does not fit its buffer");
        goto done;
    }
    json_len = strlen(json);

    r = nw_resolve_url(pf_report_api_url(), path, sizeof(path), &conn, err,
                       sizeof(err));
    if (r != PF_OK) goto fail;

    snprintf(headers, sizeof(headers),
             "Accept: application/vnd.github+json\r\n"
             "Authorization: Bearer %s\r\n"
             "X-GitHub-Api-Version: 2022-11-28\r\n"
             "Content-Type: application/json\r\n",
             token);
    memset(resp, 0, ISSUE_RESP_MAX);
    r = pf_http_request(&conn, "POST", path, headers, json, json_len,
                        (uint8_t *)resp, ISSUE_RESP_MAX - 1, &hr, err,
                        sizeof(err));
    if (r != PF_OK) {
        nw_format_http_error(ev.err, sizeof(ev.err), resp, hr.body_len,
                             hr.status, err);
        goto done;
    }

    (void)pf_report_parse(resp, hr.body_len, &number,
                          ev.url, sizeof(ev.url));
    ev.ok = 1;
    ev.number = number;
    pf_logf("report: issue #%d created", number);
    goto done;

fail:
    snprintf(ev.err, sizeof(ev.err), "%s",
             err[0] ? err : "The report request failed");

done:
    if (!ev.ok) pf_logf("report: failed: %s", ev.err);
    memset(token, 0, sizeof(token));
    memset(headers, 0, sizeof(headers));
    if (scratch) pf_mem_free(scratch);
    nw_lock(w);
    w->issue = ev;
    w->issue_ready = 1;
    nw_unlock(w);
}
