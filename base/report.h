/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GitHub issue report: the issue URL, the run-log body and the small JSON
 * envelope used to create it.  Portable so the host tests can check the
 * exact text without a network. */
#ifndef PF_REPORT_H
#define PF_REPORT_H

#include "base/base.h"

/* The public GitHub issues endpoint.  The host build may override it with
 * AGLANTHA_ISSUE_API so the simulator and tests can point at a fake server. */
#define PF_REPORT_API_URL \
    "https://api.github.com/repos/gyenchev/aglantha/issues"
#define PF_REPORT_API_ENV "AGLANTHA_ISSUE_API"

#define PF_REPORT_ID_MAX    64
#define PF_REPORT_TITLE_MAX 128
#define PF_REPORT_TOKEN_MAX 160
#define PF_REPORT_URL_MAX   200
#define PF_REPORT_LOG_MAX   16384
#define PF_REPORT_BODY_MAX  20480
#define PF_REPORT_JSON_MAX  32768

/* The template value written to report.txt on first run.  The import treats
 * it as "not configured" so the file stays editable on a PC. */
#define PF_REPORT_TOKEN_PLACEHOLDER "PASTE_TOKEN_HERE"

const char *pf_report_api_url(void);

/* "Aglantha report: <value>".  The value is trimmed, control characters are
 * dropped and network/e-mail addresses are anonymized; an empty value is
 * rejected (PF_E_ARG). */
PfResult pf_report_title(const char *value, char *out, size_t cap);

/* Markdown body: the metadata block, then the run log in a fence.  `host`
 * and `user` are scrubbed out of the log, and IP/MAC addresses, e-mail
 * addresses and Wi-Fi SSIDs are anonymized, so a public issue does not leak
 * personal data or network addresses. */
PfResult pf_report_body(const char *value, const char *meta, const char *log,
                        const char *host, const char *user, char *out,
                        size_t cap);

/* {"title":"...","body":"..."} */
PfResult pf_report_json(const char *title, const char *body, char *out,
                        size_t cap);

/* Reads "number" and "html_url" from GitHub's created-issue response. */
PfResult pf_report_parse(const char *json, size_t len, int *number, char *url,
                         size_t urlcap);

/* Extracts the "token" line from a report.txt config file.  Returns
 * PF_E_NOTFOUND when there is no usable token. */
PfResult pf_report_parse_token(const char *text, size_t len, char *out,
                               size_t cap);

/* Replaces every exact occurrence of `needle` with '*' characters.  Values
 * shorter than three bytes are replaced only on word boundaries so
 * one-character account names cannot mangle the whole log. */
void pf_report_scrub(char *text, const char *needle);

#endif
