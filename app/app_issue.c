/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Diagnostics -> send this run's log as a GitHub issue.  The fine-grained
 * token is imported once from <data>/report.txt and kept sealed with the
 * console identity; the plain file is removed after the import. */
#include "app/app_internal.h"
#include "base/log.h"
#include "base/report.h"
#include "base/secret.h"
#include "port/port.h"

/* The sealed store is a sibling of settings.txt: settings.txt.report.secrets */
static int issue_secret_path(App *a, char *out, size_t cap)
{
    char base[sizeof(a->settings_path) + 8];
    if (snprintf(base, sizeof(base), "%s.report", a->settings_path) >=
        (int)sizeof(base))
        return 0;
    pf_secret_path(base, out, cap);
    return 1;
}

int app_issue_token_configured(App *a)
{
    char sealed[340];
    PfSecrets sec;
    PfResult r;

    if (!a || !issue_secret_path(a, sealed, sizeof(sealed))) return 0;
    memset(&sec, 0, sizeof(sec));
    r = pf_secret_load(sealed, &sec);
    memset(&sec, 0, sizeof(sec));
    return r == PF_OK;
}

void app_issue_import_token(App *a)
{
    static const char template_text[] =
        "# Aglantha GitHub issue report.\n"
        "# Create a fine-grained token with \"Issues: Read and write\" for\n"
        "# https://github.com/gyenchev/aglantha, paste it below, then restart.\n"
        "token=" PF_REPORT_TOKEN_PLACEHOLDER "\n";
    char path[400];
    char sealed[340];
    char text[1024];
    char token[PF_REPORT_TOKEN_MAX];
    size_t len = 0;
    PfSecrets sec;

    if (!a || !a->data_dir[0] || !a->settings_path[0]) return;
    if (!issue_secret_path(a, sealed, sizeof(sealed))) return;
    if (pf_path_join(path, sizeof(path), a->data_dir, "report.txt") >=
        sizeof(path))
        return;
    /* First run: leave an editable template.  Do not recreate it once a token
     * has been sealed, or the file would reappear after every import. */
    if (!port_fs_exists(path)) {
        if (!port_fs_exists(sealed) &&
            port_fs_write_file_atomic(path, template_text,
                                      sizeof(template_text) - 1) == PF_OK)
            pf_logf("report: wrote the report.txt template");
        return;
    }
    if (port_fs_read_file(path, text, sizeof(text) - 1, &len) != PF_OK) {
        pf_logf("report: could not read report.txt");
        return;
    }
    if (pf_report_parse_token(text, len, token, sizeof(token)) != PF_OK) {
        pf_logf("report: report.txt has no token= line; left in place");
        return;
    }
    if (strcmp(token, PF_REPORT_TOKEN_PLACEHOLDER) == 0) {
        memset(token, 0, sizeof(token));
        pf_logf("report: report.txt still has the placeholder token");
        return;
    }

    memset(&sec, 0, sizeof(sec));
    pf_strlcpy(sec.token, token, sizeof(sec.token));
    memset(token, 0, sizeof(token));
    if (pf_secret_save(sealed, &sec) == PF_OK) {
        port_fs_remove(path);
        pf_logf("report: token imported and sealed");
    } else {
        pf_logf("report: could not seal the token; report.txt kept");
    }
    memset(&sec, 0, sizeof(sec));
}

void app_issue_send(App *a, const char *value)
{
    char title[PF_REPORT_TITLE_MAX];
    char sealed[340];
    PfSecrets sec;
    PfResult r;

    if (!a || !a->worker) return;
    if (a->issue_state == 1) {
        app_toast(a, "The report is still sending", 0);
        return;
    }
    if (pf_report_title(value, title, sizeof(title)) != PF_OK) {
        app_toast(a, "Type a short report title first", 1);
        return;
    }
    if (!issue_secret_path(a, sealed, sizeof(sealed))) return;

    memset(&sec, 0, sizeof(sec));
    r = pf_secret_load(sealed, &sec);
    if (r != PF_OK || !sec.token[0]) {
        app_toast(a, "No report token: copy report.txt to the app folder and "
                     "restart", 1);
        memset(&sec, 0, sizeof(sec));
        return;
    }

    a->issue_state = 1;
    a->issue_req = app_next_req(a);
    a->issue_number = 0;
    a->issue_url[0] = 0;
    a->issue_err[0] = 0;
    nw_request_issue(a->worker, a->issue_req, value, sec.token);
    memset(&sec, 0, sizeof(sec));
    pf_logf("report: sending issue");
}

void app_take_issue(App *a)
{
    NwIssueEvent ev;

    if (!a || !a->worker) return;
    while (nw_take_issue(a->worker, &ev)) {
        if (ev.req != a->issue_req) continue;
        if (ev.ok) {
            a->issue_state = 2;
            a->issue_number = ev.number;
            pf_strlcpy(a->issue_url, ev.url, sizeof(a->issue_url));
            app_toast(a, "Report sent to GitHub", 0);
        } else {
            a->issue_state = 3;
            pf_strlcpy(a->issue_err,
                       ev.err[0] ? ev.err : "The report failed",
                       sizeof(a->issue_err));
            app_toast(a, a->issue_err, 1);
        }
    }
}
