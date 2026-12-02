/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
#include "io/http.h"
#include "io/net.h"
#include "port/port.h"
#include <stdlib.h>


#include <ctype.h>

#define RECV_TIMEOUT_MS 15000
#define CONNECT_TIMEOUT_MS 8000
#define TOTAL_TIMEOUT_MS 45000
#define IO_CHUNK 8192

/* While a stream is playing from the SD buffer the worker must not sit in a
 * dead socket for the full receive timeout: it has to get back to feeding the
 * decoder ring.  The stream job lowers this for its own fetches. */
static uint32_t g_fetch_timeout_ms;

void pf_http_set_timeout(uint32_t ms) { g_fetch_timeout_ms = ms; }
static uint32_t recv_timeout_ms(void)
{
    return g_fetch_timeout_ms ? g_fetch_timeout_ms : RECV_TIMEOUT_MS;
}
static uint32_t connect_timeout_ms(void)
{
    return g_fetch_timeout_ms ? g_fetch_timeout_ms : CONNECT_TIMEOUT_MS;
}
static uint32_t total_timeout_ms(void)
{
    return g_fetch_timeout_ms ? g_fetch_timeout_ms * 2u : TOTAL_TIMEOUT_MS;
}

static int deadline_passed(uint32_t deadline)
{
    return (int32_t)(port_now_us() - deadline) >= 0;
}

const char *pf_http_status_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No content";
    case 301: return "Moved";
    case 302: return "Found";
    case 304: return "Not modified";
    case 400: return "Bad request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not found";
    case 405: return "Method not allowed";
    case 500: return "Server error";
    case 502: return "Bad gateway";
    case 503: return "Unavailable";
    default:  return "HTTP error";
    }
}

static int header_value(const char *headers, const char *name, char *out, size_t cap)
{
    const char *p = headers;
    size_t nlen = strlen(name);
    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        if (!eol) break;
        if ((size_t)(eol - p) > nlen && p[nlen] == ':' &&
            !strncasecmp(p, name, nlen)) {
            const char *v = p + nlen + 1;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            {
                size_t n = (size_t)(eol - v);
                if (n >= cap) n = cap - 1;
                memcpy(out, v, n);
                out[n] = 0;
                return 1;
            }
        }
        p = eol + 2;
    }
    return 0;
}

static PfResult read_line(int fd, char *buf, size_t cap, uint32_t deadline)
{
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        int r;
        if (deadline_passed(deadline)) return PF_E_TIMEOUT;
        r = pf_net_recv(fd, &c, 1, recv_timeout_ms());
        if (r == PF_E_TIMEOUT) return PF_E_TIMEOUT;
        if (r <= 0) return PF_E_NET;
        if (c == '\n') {
            size_t m = n;
            if (m > 0 && buf[m - 1] == '\r') m--;
            buf[m] = 0;
            return PF_OK;
        }
        buf[n++] = c;
    }
    return PF_E_PARSE;
}

static int parse_size(const char *s, int base, unsigned long *out)
{
    char *end = NULL;
    unsigned long v;
    if (!s || !*s) return 0;
    v = strtoul(s, &end, base);
    if (end == s) return 0;
    *out = v;
    return 1;
}

static int same_origin(const PfConnConfig *a, const PfConnConfig *b)
{
    return a->tls == b->tls && a->port == b->port &&
           strcasecmp(a->host, b->host) == 0;
}

static PfResult read_body_n(int fd, uint8_t *out, size_t cap, size_t *len,
                            size_t want, uint32_t deadline, int *truncated)
{
    size_t done = 0;
    while (done < want) {
        size_t chunk = PF_MINV(want - done, (size_t)IO_CHUNK);
        uint8_t tmp[IO_CHUNK];
        int r;
        if (deadline_passed(deadline)) return PF_E_TIMEOUT;
        if (*len + done + chunk > cap) {
            *truncated = 1;
            return PF_E_MEM;
        }
        r = pf_net_recv(fd, tmp, chunk, recv_timeout_ms());
        if (r == PF_E_TIMEOUT) return PF_E_TIMEOUT;
        if (r <= 0) return PF_E_NET;
        memcpy(out + *len + done, tmp, (size_t)r);
        done += (size_t)r;
    }
    *len += done;
    return PF_OK;
}

/* Reads one chunk-size line (extensions allowed) and, for the terminating
 * zero chunk, the trailer lines.  *size == 0 means the body is complete. */
static PfResult read_chunk_frame(int fd, uint32_t deadline, char *line,
                                 size_t cap, unsigned long *size)
{
    char *semi;
    PfResult r = read_line(fd, line, cap, deadline);
    if (r != PF_OK) return r;
    semi = strchr(line, ';');
    if (semi) *semi = 0;
    if (!parse_size(line, 16, size)) return PF_E_PARSE;
    if (*size != 0) return PF_OK;
    for (;;) {
        r = read_line(fd, line, cap, deadline);
        if (r != PF_OK) return r;
        if (!line[0]) break;
    }
    return PF_OK;
}

static PfResult read_chunked(int fd, uint8_t *out, size_t cap, size_t *len,
                             uint32_t deadline, int *truncated, int prefix)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(fd, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        if (*len + size > cap) {
            if (!prefix) { *truncated = 1; return PF_E_MEM; }
            *truncated = 1;
            return read_body_n(fd, out, cap, len, cap - *len, deadline, truncated);
        }
        r = read_body_n(fd, out, cap, len, (size_t)size, deadline, truncated);
        if (r != PF_OK) return r;
        {
            char crlf[3];
            int rr = pf_net_recv(fd, crlf, 1, recv_timeout_ms());
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = pf_net_recv(fd, crlf, 1, recv_timeout_ms());
                if (rr <= 0) return PF_E_NET;
            }
        }
    }
}

/* ------------------------------------------------ streaming line body */
#define LINE_MAX 4096

typedef struct LineSink {
    PfHttpLineFn fn;
    void         *ctx;
    char          line[LINE_MAX];
    size_t        len;
    int           overflow;
    int           stopped;
} LineSink;

static void line_sink_emit(LineSink *s)
{
    size_t n = s->len;
    if (n > 0 && s->line[n - 1] == '\r') n--;
    s->line[n] = 0;
    if (!s->fn(s->ctx, s->line, n)) s->stopped = 1;
    s->len = 0;
    s->overflow = 0;
}

static void line_sink_feed(LineSink *s, const uint8_t *data, size_t n)
{
    size_t i;
    for (i = 0; i < n && !s->stopped; i++) {
        char c = (char)data[i];
        if (c == '\n') {
            line_sink_emit(s);
            continue;
        }
        if (s->overflow) continue;
        if (s->len + 1 >= sizeof(s->line)) {
            /* An over-long line is delivered truncated; its tail must not be
             * mistaken for the next line. */
            s->overflow = 1;
            s->line[s->len] = 0;
            if (!s->fn(s->ctx, s->line, s->len)) s->stopped = 1;
            s->len = 0;
            continue;
        }
        s->line[s->len++] = c;
    }
}

static PfResult read_lines_feed(int fd, size_t want, int until_close,
                                uint32_t deadline, LineSink *s)
{
    size_t done = 0;
    for (;;) {
        uint8_t tmp[IO_CHUNK];
        size_t chunk;
        int n;
        if (s->stopped) return PF_OK;
        if (deadline_passed(deadline)) return PF_E_TIMEOUT;
        if (!until_close) {
            if (done >= want) return PF_OK;
            chunk = PF_MINV(want - done, (size_t)IO_CHUNK);
        } else {
            chunk = sizeof(tmp);
        }
        n = pf_net_recv(fd, tmp, chunk, recv_timeout_ms());
        if (n == PF_E_TIMEOUT) return until_close ? PF_OK : PF_E_TIMEOUT;
        if (n == 0) return until_close ? PF_OK : PF_E_NET;
        if (n < 0) return PF_E_NET;
        line_sink_feed(s, tmp, (size_t)n);
        done += (size_t)n;
    }
}

static PfResult read_chunked_lines(int fd, uint32_t deadline, LineSink *s)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(fd, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        r = read_lines_feed(fd, (size_t)size, 0, deadline, s);
        if (r != PF_OK) return r;
        if (s->stopped) return PF_OK;
        {
            char crlf[2];
            int rr = pf_net_recv(fd, crlf, 1, recv_timeout_ms());
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = pf_net_recv(fd, crlf + 1, 1, recv_timeout_ms());
                if (rr <= 0) return PF_E_NET;
            }
        }
    }
}

/* ------------------------------------------------ streaming binary body */
typedef struct DataSink {
    PfHttpDataFn fn;
    void        *ctx;
    int          stopped;
} DataSink;

/* Reads `want` bytes when have_len is set, otherwise until the peer closes.
 * The 8 KB scratch buffer lives on the worker stack, not the heap. */
static PfResult read_data_feed(int fd, unsigned long want, int have_len,
                               uint32_t deadline, DataSink *s)
{
    unsigned long done = 0;
    for (;;) {
        uint8_t tmp[IO_CHUNK];
        size_t chunk = sizeof(tmp);
        int n;
        if (s->stopped) return PF_OK;
        if (have_len) {
            if (done >= want) return PF_OK;
            chunk = (size_t)PF_MINV(want - done, (unsigned long)sizeof(tmp));
        }
        if (deadline_passed(deadline)) return PF_E_TIMEOUT;
        n = pf_net_recv(fd, tmp, chunk, recv_timeout_ms());
        if (n == PF_E_TIMEOUT) return have_len ? PF_E_TIMEOUT : PF_OK;
        if (n == 0) return have_len ? PF_E_NET : PF_OK;
        if (n < 0) return PF_E_NET;
        done += (unsigned long)n;
        if (!s->fn(s->ctx, tmp, (size_t)n)) {
            s->stopped = 1;
            return PF_OK;
        }
    }
}

static PfResult read_chunked_data(int fd, uint32_t deadline, DataSink *s)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(fd, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        r = read_data_feed(fd, size, 1, deadline, s);
        if (r != PF_OK) return r;
        if (s->stopped) return PF_OK;
        {
            char crlf[2];
            int rr = pf_net_recv(fd, crlf, 1, recv_timeout_ms());
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = pf_net_recv(fd, crlf + 1, 1, recv_timeout_ms());
                if (rr <= 0) return PF_E_NET;
            }
        }
    }
}

static PfResult http_once(const PfConnConfig *conn, const char *method, const char *path,
                          const char *extra_headers, const void *body, size_t body_len,
                          uint8_t *out, size_t cap, int prefix,
                          PfHttpLineFn line_fn, void *line_ctx,
                          PfHttpDataFn data_fn, void *data_ctx,
                          PfHttpResult *res,
                          char *err, size_t errcap, int depth)
{
    int fd;
    PfStr req;
    char req_buf[4096];
    char headers[PF_HTTP_MAX_HEADER];
    size_t hn = 0;
    uint32_t deadline;
    int r;
    int header_done = 0;
    PfResult status;

    memset(res, 0, sizeof(*res));
    headers[0] = 0;
    if (out && cap > 0) out[0] = 0;
    if (!out && cap > 0) return PF_E_ARG;
    if (!conn || !conn->host[0] || !method || !path) return PF_E_ARG;
    /* A streamed playlist may be several megabytes; the per-receive timeout
     * still catches a dead connection. */
    deadline = port_now_us() +
               (line_fn ? (g_fetch_timeout_ms ? total_timeout_ms() : 240000u)
                        : total_timeout_ms()) * 1000u;
    if (conn->tls) {
        snprintf(err, errcap, "HTTPS is not supported; use HTTP on the LAN");
        return PF_E_UNSUPPORTED;
    }

    pf_str_init(&req, req_buf, sizeof(req_buf));
    pf_str_printf(&req,
                  "%s %s HTTP/1.1\r\n"
                  "Host: %s:%d\r\n"
                  "User-Agent: aglantha/%s\r\n"
                  "Accept: */*\r\n"
                  "Connection: close\r\n"
                  "%s",
                  method, path, conn->host, conn->port, PF_VERSION,
                  extra_headers ? extra_headers : "");
    if (body_len > 0)
        pf_str_printf(&req, "Content-Length: %lu\r\n\r\n", (unsigned long)body_len);
    else
        pf_str_put(&req, "\r\n");
    if (req.overflow) {
        snprintf(err, errcap, "request does not fit in one buffer");
        return PF_E_MEM;
    }

    fd = pf_net_connect(conn->host, conn->port, connect_timeout_ms(), err, errcap);
    if (fd < 0) return (PfResult)fd;

    r = pf_net_send(fd, req_buf, req.len, 6000);
    if (r < 0) {
        pf_net_close(fd);
        snprintf(err, errcap, "could not send request");
        return PF_E_NET;
    }
    if (body_len > 0) {
        r = pf_net_send(fd, body, body_len, 8000);
        if (r < 0) {
            pf_net_close(fd);
            snprintf(err, errcap, "could not send request body");
            return PF_E_NET;
        }
    }

    /* Read header block one line at a time (small and simple). */
    for (;;) {
        char line[512];
        size_t ln = 0;
        for (;;) {
            char c;
            if (deadline_passed(deadline)) {
                pf_net_close(fd);
                snprintf(err, errcap, "server timed out");
                return PF_E_TIMEOUT;
            }
            r = pf_net_recv(fd, &c, 1, recv_timeout_ms());
            if (r == PF_E_TIMEOUT) {
                pf_net_close(fd);
                snprintf(err, errcap, "server timed out");
                return PF_E_TIMEOUT;
            }
            if (r <= 0) {
                pf_net_close(fd);
                snprintf(err, errcap, "connection closed during response");
                return PF_E_NET;
            }
            if (c == '\n') {
                size_t m = ln;
                if (m > 0 && line[m - 1] == '\r') m--;
                line[m] = 0;
                break;
            }
            if (ln + 2 >= sizeof(line)) {
                pf_net_close(fd);
                snprintf(err, errcap, "malformed response");
                return PF_E_PARSE;
            }
            line[ln++] = c;
        }
        if (!line[0]) { header_done = 1; break; }
        if (hn + strlen(line) + 2 >= sizeof(headers)) {
            pf_net_close(fd);
            snprintf(err, errcap, "response headers too large");
            return PF_E_PARSE;
        }
        memcpy(headers + hn, line, strlen(line));
        hn += strlen(line);
        headers[hn++] = '\r';
        headers[hn++] = '\n';
        headers[hn] = 0;
    }
    if (!header_done) {
        pf_net_close(fd);
        return PF_E_PARSE;
    }

    /* Status line is the first header line. */
    if (strncmp(headers, "HTTP/", 5) != 0) {
        pf_net_close(fd);
        snprintf(err, errcap, "server did not speak HTTP");
        return PF_E_NOT_JELLYFIN;
    }
    {
        char *sp = strchr(headers, ' ');
        res->status = sp ? (int)strtol(sp + 1, NULL, 10) : 0;
    }
    header_value(headers, "Content-Type", res->content_type, sizeof(res->content_type));
    header_value(headers, "Location", res->location, sizeof(res->location));

    if ((res->status == 301 || res->status == 302 || res->status == 303 ||
         res->status == 307 || res->status == 308) && res->location[0] && depth < 2) {
        PfConnConfig next;
        char base_url[2048];
        char location[1024];
        char next_path[512];
        const char *next_headers = extra_headers;
        const char *next_method = "GET";
        const void *next_body = NULL;
        size_t next_body_len = 0;
        int n;
        pf_net_close(fd);
        /* Resolve the Location against the URL we actually requested so that
         * both root-relative and path-relative redirects work. */
        n = snprintf(base_url, sizeof(base_url), "http://%s:%d%s",
                     conn->host, conn->port, path);
        if (n < 0 || (size_t)n >= sizeof(base_url)) {
            snprintf(err, errcap, "redirect target is too large");
            return PF_E_MEM;
        }
        pf_url_resolve(base_url, res->location, location, sizeof(location));
        next = *conn;
        if (pf_conn_set_url(&next, location) != PF_OK) {
            snprintf(err, errcap, "unsupported redirect");
            return PF_E_NET;
        }
        pf_strlcpy(next_path, next.base_path[0] ? next.base_path : "/", sizeof(next_path));
        next.base_path[0] = 0;
        if (!same_origin(conn, &next)) next_headers = NULL;
        /* 307/308 keep the original method and body; 301/302/303 become GET. */
        if (res->status == 307 || res->status == 308) {
            next_method = method;
            next_body = body;
            next_body_len = body_len;
        }
        return http_once(&next, next_method, next_path, next_headers,
                         next_body, next_body_len,
                         out, cap, prefix, line_fn, line_ctx,
                         data_fn, data_ctx, res, err, errcap, depth + 1);
    }

    /* Body. */
    {
        char te[64];
        char cl[64];
        int chunked;
        int have_len;
        unsigned long want = 0;
        if (res->status == 204 || res->status == 304) {
            pf_net_close(fd);
            return res->status >= 400 ? PF_E_HTTP : PF_OK;
        }
        chunked = header_value(headers, "Transfer-Encoding", te, sizeof(te)) &&
                  strstr(te, "chunked");
        have_len = header_value(headers, "Content-Length", cl, sizeof(cl));
        if (have_len && !parse_size(cl, 10, &want)) {
            pf_net_close(fd);
            snprintf(err, errcap, "bad Content-Length");
            return PF_E_PARSE;
        }

        if (line_fn) {
            LineSink sink;
            if (res->status >= 400) {
                pf_net_close(fd);
                snprintf(err, errcap, "server: %d %s", res->status,
                         pf_http_status_text(res->status));
                return PF_E_HTTP;
            }
            if (res->status < 200 || res->status >= 400) {
                pf_net_close(fd);
                snprintf(err, errcap, "unexpected HTTP status %d",
                         res->status);
                return PF_E_HTTP;
            }
            memset(&sink, 0, sizeof(sink));
            sink.fn = line_fn;
            sink.ctx = line_ctx;
            if (chunked)
                status = read_chunked_lines(fd, deadline, &sink);
            else if (have_len)
                status = read_lines_feed(fd, (size_t)want, 0, deadline, &sink);
            else
                status = read_lines_feed(fd, 0, 1, deadline, &sink);
            pf_net_close(fd);
            if (status != PF_OK) {
                snprintf(err, errcap, "%s", pf_result_str(status));
                return status;
            }
            return PF_OK;
        }

        if (data_fn) {
            DataSink sink;
            if (res->status >= 400) {
                pf_net_close(fd);
                snprintf(err, errcap, "server: %d %s", res->status,
                         pf_http_status_text(res->status));
                return PF_E_HTTP;
            }
            if (res->status < 200 || res->status >= 400) {
                pf_net_close(fd);
                snprintf(err, errcap, "unexpected HTTP status %d",
                         res->status);
                return PF_E_HTTP;
            }
            memset(&sink, 0, sizeof(sink));
            sink.fn = data_fn;
            sink.ctx = data_ctx;
            if (chunked) {
                status = read_chunked_data(fd, deadline, &sink);
            } else {
                status = read_data_feed(fd, want, have_len, deadline, &sink);
                if (sink.stopped) res->truncated = 1;
            }
            pf_net_close(fd);
            if (status != PF_OK) {
                snprintf(err, errcap, "%s", pf_result_str(status));
                return status;
            }
            return PF_OK;
        }

        if (chunked) {
            status = read_chunked(fd, out, cap, &res->body_len, deadline,
                                  &res->truncated, prefix);
        } else if (have_len) {
            /* A prefix request only needs the beginning of a large body
             * (playlists repeat every segment URI); stop at the cap. */
            if (prefix && want > cap) {
                want = cap;
                res->truncated = 1;
            }
            status = read_body_n(fd, out, cap, &res->body_len, (size_t)want, deadline,
                                 &res->truncated);
        } else {
            /* read until close */
            for (;;) {
                uint8_t tmp[IO_CHUNK];
                int n;
                if (deadline_passed(deadline)) {
                    status = PF_E_TIMEOUT;
                    break;
                }
                n = pf_net_recv(fd, tmp, sizeof(tmp), recv_timeout_ms());
                if (n == 0) { status = PF_OK; break; }
                if (n == PF_E_TIMEOUT) { status = PF_OK; break; }
                if (n < 0) { status = PF_E_NET; break; }
                if (res->body_len + (size_t)n > cap) {
                    if (prefix) {
                        size_t room = cap - res->body_len;
                        memcpy(out + res->body_len, tmp, room);
                        res->body_len += room;
                        res->truncated = 1;
                        status = PF_OK;
                    } else {
                        res->truncated = 1;
                        status = PF_E_MEM;
                    }
                    break;
                }
                memcpy(out + res->body_len, tmp, (size_t)n);
                res->body_len += (size_t)n;
            }
        }
    }
    pf_net_close(fd);
    if (out && res->body_len < cap) out[res->body_len] = 0;
    if (status != PF_OK) {
        if (res->truncated) snprintf(err, errcap, "response too large");
        else snprintf(err, errcap, "%s", pf_result_str(status));
        return status;
    }
    if (res->status >= 400) {
        snprintf(err, errcap, "server: %d %s", res->status,
                 pf_http_status_text(res->status));
        return PF_E_HTTP;
    }
    if (res->status < 200 || res->status >= 400) {
        snprintf(err, errcap, "unexpected HTTP status %d", res->status);
        return PF_E_HTTP;
    }
    return PF_OK;
}

PfResult pf_http_request(const PfConnConfig *conn,
                         const char *method, const char *path,
                         const char *extra_headers,
                         const void *body, size_t body_len,
                         uint8_t *out, size_t cap, PfHttpResult *result,
                         char *err, size_t errcap)
{
    return pf_http_request_prefix(conn, method, path, extra_headers, body,
                                  body_len, out, cap, 0, result, err, errcap);
}

PfResult pf_http_request_prefix(const PfConnConfig *conn,
                                const char *method, const char *path,
                                const char *extra_headers,
                                const void *body, size_t body_len,
                                uint8_t *out, size_t cap, int prefix,
                                PfHttpResult *result,
                                char *err, size_t errcap)
{
    char local_err[160];
    if (!err) { err = local_err; errcap = sizeof(local_err); }
    if (errcap) err[0] = 0;
    return http_once(conn, method, path, extra_headers, body, body_len,
                     out, cap, prefix, NULL, NULL, NULL, NULL, result, err,
                     errcap, 0);
}

PfResult pf_http_get_lines(const PfConnConfig *conn, const char *path,
                           const char *extra_headers,
                           PfHttpLineFn fn, void *ctx,
                           PfHttpResult *result,
                           char *err, size_t errcap)
{
    char local_err[160];
    PfHttpResult local_result;
    if (!err) { err = local_err; errcap = sizeof(local_err); }
    if (errcap) err[0] = 0;
    if (!result) result = &local_result;
    if (!fn) {
        if (errcap) snprintf(err, errcap, "no line handler");
        return PF_E_ARG;
    }
    return http_once(conn, "GET", path, extra_headers, NULL, 0,
                     NULL, 0, 0, fn, ctx, NULL, NULL, result, err, errcap, 0);
}

PfResult pf_http_get_stream(const PfConnConfig *conn, const char *path,
                            const char *extra_headers,
                            PfHttpDataFn fn, void *ctx,
                            PfHttpResult *result,
                            char *err, size_t errcap)
{
    char local_err[160];
    PfHttpResult local_result;
    if (!err) { err = local_err; errcap = sizeof(local_err); }
    if (errcap) err[0] = 0;
    if (!result) result = &local_result;
    if (!fn) {
        if (errcap) snprintf(err, errcap, "no body handler");
        return PF_E_ARG;
    }
    return http_once(conn, "GET", path, extra_headers, NULL, 0,
                     NULL, 0, 0, NULL, NULL, fn, ctx, result, err, errcap, 0);
}
