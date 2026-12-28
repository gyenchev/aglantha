/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
#include "io/http.h"
#include "io/net.h"
#include "io/tls.h"
#include "port/port.h"
#include <stdlib.h>


#include <ctype.h>

#define RECV_TIMEOUT_MS 10000
#define CONNECT_TIMEOUT_MS 5000
#define TOTAL_TIMEOUT_MS 30000
#define IO_CHUNK 8192

/* A request may set a shorter inactivity/connect timeout (the stream lane
 * does) without changing the timeouts of every other network lane. */

/* One request's transport.  Plain sockets and TLS share the read/write/close
 * calls below, so the HTTP parser does not branch on the scheme. */
typedef struct HttpIo {
    int      fd;
    PfTls   *tls;
    uint32_t recv_ms;
} HttpIo;

static int io_send(HttpIo *io, const void *buf, size_t len, int timeout_ms)
{
    if (io->tls) return pf_tls_send(io->tls, buf, len);
    return pf_net_send(io->fd, buf, len, timeout_ms);
}

static int io_recv(HttpIo *io, void *buf, size_t len, int timeout_ms)
{
    if (io->tls) return pf_tls_recv(io->tls, buf, len);
    return pf_net_recv(io->fd, buf, len, timeout_ms);
}

static void io_close(HttpIo *io)
{
    if (io->tls) {
        pf_tls_close(io->tls);
        io->tls = NULL;
    }
    if (io->fd >= 0) {
        pf_net_close(io->fd);
        io->fd = -1;
    }
}

/* A few idle HTTP/1.1 connections, shared by the worker lanes.  The stream
 * lane fetches one HLS segment after another; reusing its socket stops a
 * fresh TCP handshake and connection teardown on every segment.  A slot is
 * only held while idle, never during a request, so the lock is tiny. */
#define HTTP_KEEP_SLOTS 8
#define HTTP_KEEP_IDLE_MS 30000

/* Connections routed through WireGuard are not pooled: the tunnel has only
 * four lwIP connection slots and vpn_stop() invalidates open slots. */
typedef struct HttpKeepSlot {
    int      used;
    int      fd;
    PfTls   *tls;
    int      port;
    int      tls_on;
    uint32_t idle_at;
    char     host[128];
} HttpKeepSlot;

static HttpKeepSlot g_keep[HTTP_KEEP_SLOTS];
static volatile int g_keep_lock;

static void keep_lock(void)
{
    while (__sync_lock_test_and_set(&g_keep_lock, 1))
        port_sleep_ms(1);
}

static void keep_unlock(void)
{
    __sync_lock_release(&g_keep_lock);
}

static void keep_close(int fd, PfTls *tls)
{
    if (tls) pf_tls_close(tls);
    if (fd >= 0) pf_net_close(fd);
}

static int keep_take(const PfConnConfig *conn, uint32_t recv_ms, HttpIo *out)
{
    int stale_fd[HTTP_KEEP_SLOTS];
    PfTls *stale_tls[HTTP_KEEP_SLOTS];
    int nstale = 0, found = 0, i;
    uint32_t now = port_now_ms();
    keep_lock();
    for (i = 0; i < HTTP_KEEP_SLOTS; i++) {
        HttpKeepSlot *s = &g_keep[i];
        if (!s->used) continue;
        if ((uint32_t)(now - s->idle_at) >= HTTP_KEEP_IDLE_MS) {
            stale_fd[nstale] = s->fd;
            stale_tls[nstale] = s->tls;
            nstale++;
            s->used = 0;
            s->fd = -1;
            s->tls = NULL;
            continue;
        }
        if (!found && s->port == conn->port && s->tls_on == conn->tls &&
            !strcasecmp(s->host, conn->host)) {
            out->fd = s->fd;
            out->tls = s->tls;
            out->recv_ms = recv_ms;
            found = 1;
            s->used = 0;
            s->fd = -1;
            s->tls = NULL;
        }
    }
    keep_unlock();
    for (i = 0; i < nstale; i++) keep_close(stale_fd[i], stale_tls[i]);
    return found;
}

static int keep_put(HttpIo *io, const PfConnConfig *conn)
{
    int i, stored = 0;
    uint32_t now = port_now_ms();
    keep_lock();
    for (i = 0; i < HTTP_KEEP_SLOTS; i++) {
        HttpKeepSlot *s = &g_keep[i];
        if (s->used) continue;
        s->used = 1;
        s->fd = io->fd;
        s->tls = io->tls;
        s->port = conn->port;
        s->tls_on = conn->tls;
        pf_strlcpy(s->host, conn->host, sizeof(s->host));
        s->idle_at = now ? now : 1;
        io->fd = -1;
        io->tls = NULL;
        stored = 1;
        break;
    }
    keep_unlock();
    return stored;
}

static void io_release(HttpIo *io, const PfConnConfig *conn, int keep)
{
    if (keep && keep_put(io, conn)) return;
    io_close(io);
}

void pf_http_close_idle(void)
{
    int fds[HTTP_KEEP_SLOTS], i, n = 0;
    PfTls *tlss[HTTP_KEEP_SLOTS];
    keep_lock();
    for (i = 0; i < HTTP_KEEP_SLOTS; i++) {
        HttpKeepSlot *s = &g_keep[i];
        if (!s->used) continue;
        fds[n] = s->fd;
        tlss[n] = s->tls;
        n++;
        s->used = 0;
        s->fd = -1;
        s->tls = NULL;
    }
    keep_unlock();
    for (i = 0; i < n; i++) keep_close(fds[i], tlss[i]);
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

static PfResult read_line(HttpIo *io, char *buf, size_t cap, uint32_t deadline)
{
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        int r;
        if (deadline_passed(deadline)) return PF_E_TIMEOUT;
        r = io_recv(io, &c, 1, io->recv_ms);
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

static PfResult read_response_headers(HttpIo *io, char *headers, size_t cap,
                                      uint32_t deadline, char *err,
                                      size_t errcap)
{
    size_t hn = 0;
    for (;;) {
        char line[6144];
        size_t len;
        PfResult r = read_line(io, line, sizeof(line), deadline);
        if (r != PF_OK) {
            if (r == PF_E_TIMEOUT)
                snprintf(err, errcap, "server timed out");
            else if (r == PF_E_NET)
                snprintf(err, errcap, "connection closed during response");
            else
                snprintf(err, errcap, "malformed response");
            return r;
        }
        if (!line[0]) {
            headers[hn] = 0;
            return PF_OK;
        }
        len = strlen(line);
        if (hn + len + 2 >= cap) {
            snprintf(err, errcap, "response headers too large");
            return PF_E_PARSE;
        }
        memcpy(headers + hn, line, len);
        hn += len;
        headers[hn++] = '\r';
        headers[hn++] = '\n';
        headers[hn] = 0;
    }
}

static int response_keep_alive(const char *headers)
{
    char conn[128];
    if (strncmp(headers, "HTTP/1.1", 8) != 0) return 0;
    if (header_value(headers, "Connection", conn, sizeof(conn)) &&
        pf_strcasestr(conn, "close"))
        return 0;
    return 1;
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

static PfResult read_body_n(HttpIo *io, uint8_t *out, size_t cap, size_t *len,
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
        r = io_recv(io, tmp, chunk, io->recv_ms);
        if (r == PF_E_TIMEOUT) return PF_E_TIMEOUT;
        if (r <= 0) return PF_E_NET;
        /* The SD feeder rides the wait hook.  Pump it when data arrives too,
         * not only when a socket times out, or a slow or throttled segment
         * download leaves the decoder ring un-fed for its whole length. */
        port_wait_hook();
        memcpy(out + *len + done, tmp, (size_t)r);
        done += (size_t)r;
    }
    *len += done;
    return PF_OK;
}

/* Reads one chunk-size line (extensions allowed) and, for the terminating
 * zero chunk, the trailer lines.  *size == 0 means the body is complete. */
static PfResult read_chunk_frame(HttpIo *io, uint32_t deadline, char *line,
                                 size_t cap, unsigned long *size)
{
    char *semi;
    PfResult r = read_line(io, line, cap, deadline);
    if (r != PF_OK) return r;
    semi = strchr(line, ';');
    if (semi) *semi = 0;
    if (!parse_size(line, 16, size)) return PF_E_PARSE;
    if (*size != 0) return PF_OK;
    for (;;) {
        r = read_line(io, line, cap, deadline);
        if (r != PF_OK) return r;
        if (!line[0]) break;
    }
    return PF_OK;
}

static PfResult read_chunked(HttpIo *io, uint8_t *out, size_t cap, size_t *len,
                             uint32_t deadline, int *truncated, int prefix)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(io, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        if (*len + size > cap) {
            if (!prefix) { *truncated = 1; return PF_E_MEM; }
            *truncated = 1;
            return read_body_n(io, out, cap, len, cap - *len, deadline, truncated);
        }
        r = read_body_n(io, out, cap, len, (size_t)size, deadline, truncated);
        if (r != PF_OK) return r;
        {
            char crlf[3];
            int rr = io_recv(io, crlf, 1, io->recv_ms);
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = io_recv(io, crlf, 1, io->recv_ms);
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

static PfResult read_lines_feed(HttpIo *io, size_t want, int until_close,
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
        n = io_recv(io, tmp, chunk, io->recv_ms);
        if (n == PF_E_TIMEOUT) return until_close ? PF_OK : PF_E_TIMEOUT;
        if (n == 0) return until_close ? PF_OK : PF_E_NET;
        if (n < 0) return PF_E_NET;
        port_wait_hook();
        line_sink_feed(s, tmp, (size_t)n);
        done += (size_t)n;
    }
}

static PfResult read_chunked_lines(HttpIo *io, uint32_t deadline, LineSink *s)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(io, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        r = read_lines_feed(io, (size_t)size, 0, deadline, s);
        if (r != PF_OK) return r;
        if (s->stopped) return PF_OK;
        {
            char crlf[2];
            int rr = io_recv(io, crlf, 1, (int)io->recv_ms);
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = io_recv(io, crlf + 1, 1, (int)io->recv_ms);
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
 * The scratch buffer lives on the worker stack, not the heap. */
static PfResult read_data_feed(HttpIo *io, unsigned long want, int have_len,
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
        n = io_recv(io, tmp, chunk, (int)io->recv_ms);
        if (n == PF_E_TIMEOUT) return have_len ? PF_E_TIMEOUT : PF_OK;
        if (n == 0) return have_len ? PF_E_NET : PF_OK;
        if (n < 0) return PF_E_NET;
        port_wait_hook();
        done += (unsigned long)n;
        if (!s->fn(s->ctx, tmp, (size_t)n)) {
            s->stopped = 1;
            return PF_OK;
        }
    }
}

static PfResult read_chunked_data(HttpIo *io, uint32_t deadline, DataSink *s)
{
    for (;;) {
        char line[64];
        unsigned long size = 0;
        PfResult r = read_chunk_frame(io, deadline, line, sizeof(line), &size);
        if (r != PF_OK) return r;
        if (size == 0) return PF_OK;
        r = read_data_feed(io, size, 1, deadline, s);
        if (r != PF_OK) return r;
        if (s->stopped) return PF_OK;
        {
            char crlf[2];
            int rr = io_recv(io, crlf, 1, (int)io->recv_ms);
            if (rr <= 0) return PF_E_NET;
            if (crlf[0] == '\r') {
                rr = io_recv(io, crlf + 1, 1, (int)io->recv_ms);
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
                          char *err, size_t errcap, int depth,
                          uint32_t timeout_ms)
{
    HttpIo hio;
    PfStr req;
    char req_buf[8192];
    char headers[PF_HTTP_MAX_HEADER];
    uint32_t deadline;
    uint32_t body_deadline;
    uint32_t recv_ms = timeout_ms ? timeout_ms : RECV_TIMEOUT_MS;
    uint32_t connect_ms = timeout_ms ? timeout_ms : CONNECT_TIMEOUT_MS;
    uint32_t header_budget = timeout_ms
                                 ? (timeout_ms * 3u > 15000u ? timeout_ms * 3u
                                                             : 15000u)
                                 : TOTAL_TIMEOUT_MS;
    uint32_t body_budget = timeout_ms
                               ? (timeout_ms * 6u > 30000u ? timeout_ms * 6u
                                                           : 30000u)
                               : TOTAL_TIMEOUT_MS;
    uint32_t stream_budget = timeout_ms ? body_budget : 240000u;
    int r, attempt, retryable, vpn;
    PfResult status;

    memset(res, 0, sizeof(*res));
    headers[0] = 0;
    if (out && cap > 0) out[0] = 0;
    if (!out && cap > 0) return PF_E_ARG;
    if (!conn || !conn->host[0] || !method || !path) return PF_E_ARG;
    vpn = !conn->no_vpn && pf_net_is_vpn();
    retryable = !strcmp(method, "GET") || !strcmp(method, "HEAD");

    pf_str_init(&req, req_buf, sizeof(req_buf));
    pf_str_printf(&req,
                  "%s %s HTTP/1.1\r\n"
                  "Host: %s:%d\r\n"
                  "User-Agent: aglantha/%s\r\n"
                  "Accept: */*\r\n"
                  "Connection: keep-alive\r\n"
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

    /* The header budget covers connect, TLS handshake and the response
     * headers from request start.  A streamed playlist or EBOOT may be
     * several megabytes; the per-receive timeout still catches a dead
     * connection. */
    for (attempt = 0;; attempt++) {
        int reused = 0;
        deadline = port_now_us() + header_budget * 1000u;
        hio.fd = -1;
        hio.tls = NULL;
        hio.recv_ms = recv_ms;
        if (attempt == 0 && !vpn && keep_take(conn, recv_ms, &hio)) {
            reused = 1;
        } else {
            int fd = pf_net_connect(conn->host, conn->port, (int)connect_ms,
                                    vpn, err, errcap);
            if (fd < 0) return (PfResult)fd;
            hio.fd = fd;
            if (conn->tls) {
                PfResult tr = pf_tls_open(fd, conn->host, hio.recv_ms,
                                          &hio.tls, err, errcap);
                if (tr != PF_OK) {
                    pf_net_close(fd);
                    return tr;
                }
            }
        }
        r = io_send(&hio, req_buf, req.len, 6000);
        if (r < 0) {
            io_close(&hio);
            if (reused && retryable && r == PF_E_NET) {
                if (errcap) err[0] = 0;
                continue;
            }
            snprintf(err, errcap, "could not send request");
            return PF_E_NET;
        }
        if (body_len > 0) {
            r = io_send(&hio, body, body_len, 8000);
            if (r < 0) {
                io_close(&hio);
                if (reused && retryable && r == PF_E_NET) {
                    if (errcap) err[0] = 0;
                    continue;
                }
                snprintf(err, errcap, "could not send request body");
                return PF_E_NET;
            }
        }
        headers[0] = 0;
        status = read_response_headers(&hio, headers, sizeof(headers),
                                       deadline, err, errcap);
        if (status != PF_OK) {
            io_close(&hio);
            if (reused && retryable && status == PF_E_NET) {
                if (errcap) err[0] = 0;
                continue;
            }
            return status;
        }
        break;
    }

    /* Body budget starts once the headers are in, so a slow handshake cannot
     * eat the transfer time.  Streams keep the longer total. */
    body_deadline = port_now_us() +
                    ((line_fn || data_fn) ? stream_budget : body_budget) * 1000u;

    /* Status line is the first header line. */
    if (strncmp(headers, "HTTP/", 5) != 0) {
        io_close(&hio);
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
        char base_url[6144];
        char location[6144];
        char next_path[6144];
        const char *next_headers = extra_headers;
        const char *next_method = "GET";
        const void *next_body = NULL;
        size_t next_body_len = 0;
        int n;
        io_close(&hio);
        /* Resolve the Location against the URL we actually requested so that
         * both root-relative and path-relative redirects work. */
        n = snprintf(base_url, sizeof(base_url), "%s://%s:%d%s",
                     conn->tls ? "https" : "http", conn->host, conn->port,
                     path);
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
        if (conn->tls && !next.tls) {
            snprintf(err, errcap, "refusing an HTTPS to HTTP redirect");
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
                         data_fn, data_ctx, res, err, errcap, depth + 1,
                         timeout_ms);
    }

    /* Body. */
    {
        char te[64];
        char cl[64];
        int chunked;
        int have_len;
        int can_keep = response_keep_alive(headers);
        int keep_response = can_keep;
        unsigned long want = 0;
        if (res->status == 204 || res->status == 304) {
            io_release(&hio, conn, !vpn && can_keep);
            return res->status >= 400 ? PF_E_HTTP : PF_OK;
        }
        chunked = header_value(headers, "Transfer-Encoding", te, sizeof(te)) &&
                  strstr(te, "chunked");
        have_len = header_value(headers, "Content-Length", cl, sizeof(cl));
        if (have_len && !parse_size(cl, 10, &want)) {
            io_close(&hio);
            snprintf(err, errcap, "bad Content-Length");
            return PF_E_PARSE;
        }
        if (!chunked && !have_len) keep_response = 0;

        if (line_fn) {
            LineSink sink;
            if (res->status >= 400) {
                io_close(&hio);
                snprintf(err, errcap, "server: %d %s", res->status,
                         pf_http_status_text(res->status));
                return PF_E_HTTP;
            }
            if (res->status < 200 || res->status >= 400) {
                io_close(&hio);
                snprintf(err, errcap, "unexpected HTTP status %d",
                         res->status);
                return PF_E_HTTP;
            }
            memset(&sink, 0, sizeof(sink));
            sink.fn = line_fn;
            sink.ctx = line_ctx;
            if (chunked)
                status = read_chunked_lines(&hio, body_deadline, &sink);
            else if (have_len)
                status = read_lines_feed(&hio, (size_t)want, 0, body_deadline,
                                         &sink);
            else
                status = read_lines_feed(&hio, 0, 1, body_deadline, &sink);
            io_release(&hio, conn,
                       !vpn && can_keep && status == PF_OK && !sink.stopped &&
                           (chunked || have_len));
            if (status != PF_OK) {
                snprintf(err, errcap, "%s", pf_result_str(status));
                return status;
            }
            return PF_OK;
        }

        if (data_fn) {
            DataSink sink;
            if (res->status >= 400) {
                io_close(&hio);
                snprintf(err, errcap, "server: %d %s", res->status,
                         pf_http_status_text(res->status));
                return PF_E_HTTP;
            }
            if (res->status < 200 || res->status >= 400) {
                io_close(&hio);
                snprintf(err, errcap, "unexpected HTTP status %d",
                         res->status);
                return PF_E_HTTP;
            }
            memset(&sink, 0, sizeof(sink));
            sink.fn = data_fn;
            sink.ctx = data_ctx;
            if (chunked) {
                status = read_chunked_data(&hio, body_deadline, &sink);
            } else {
                status = read_data_feed(&hio, want, have_len, body_deadline,
                                        &sink);
                if (sink.stopped) res->truncated = 1;
            }
            io_release(&hio, conn,
                       !vpn && can_keep && status == PF_OK && !sink.stopped &&
                           (chunked || have_len));
            if (status != PF_OK) {
                snprintf(err, errcap, "%s", pf_result_str(status));
                return status;
            }
            return PF_OK;
        }

        if (chunked) {
            status = read_chunked(&hio, out, cap, &res->body_len, body_deadline,
                                  &res->truncated, prefix);
        } else if (have_len) {
            /* A prefix request only needs the beginning of a large body
             * (playlists repeat every segment URI); stop at the cap. */
            if (prefix && want > cap) {
                want = cap;
                res->truncated = 1;
            }
            status = read_body_n(&hio, out, cap, &res->body_len, (size_t)want,
                                 body_deadline, &res->truncated);
        } else {
            /* read until close */
            for (;;) {
                uint8_t tmp[IO_CHUNK];
                int n;
                if (deadline_passed(body_deadline)) {
                    status = PF_E_TIMEOUT;
                    break;
                }
                n = io_recv(&hio, tmp, sizeof(tmp), hio.recv_ms);
                if (n == 0) { status = PF_OK; break; }
                if (n == PF_E_TIMEOUT) { status = PF_OK; break; }
                if (n < 0) { status = PF_E_NET; break; }
                port_wait_hook();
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
        io_release(&hio, conn,
                   !vpn && keep_response && status == PF_OK &&
                       !res->truncated);
    }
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
    return pf_http_request_timeout(conn, 0, method, path, extra_headers,
                                   body, body_len, out, cap, result, err,
                                   errcap);
}

PfResult pf_http_request_timeout(const PfConnConfig *conn, uint32_t timeout_ms,
                                 const char *method, const char *path,
                                 const char *extra_headers,
                                 const void *body, size_t body_len,
                                 uint8_t *out, size_t cap, PfHttpResult *result,
                                 char *err, size_t errcap)
{
    return pf_http_request_prefix_timeout(conn, timeout_ms, method, path,
                                          extra_headers, body, body_len, out,
                                          cap, 0, result, err, errcap);
}

PfResult pf_http_request_prefix(const PfConnConfig *conn,
                                const char *method, const char *path,
                                const char *extra_headers,
                                const void *body, size_t body_len,
                                uint8_t *out, size_t cap, int prefix,
                                PfHttpResult *result,
                                char *err, size_t errcap)
{
    return pf_http_request_prefix_timeout(conn, 0, method, path, extra_headers,
                                          body, body_len, out, cap, prefix,
                                          result, err, errcap);
}

PfResult pf_http_request_prefix_timeout(const PfConnConfig *conn,
                                        uint32_t timeout_ms,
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
                     errcap, 0, timeout_ms);
}

PfResult pf_http_get_lines(const PfConnConfig *conn, const char *path,
                           const char *extra_headers,
                           PfHttpLineFn fn, void *ctx,
                           PfHttpResult *result,
                           char *err, size_t errcap)
{
    return pf_http_get_lines_timeout(conn, 0, path, extra_headers, fn, ctx,
                                     result, err, errcap);
}

PfResult pf_http_get_lines_timeout(const PfConnConfig *conn,
                                   uint32_t timeout_ms, const char *path,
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
                     NULL, 0, 0, fn, ctx, NULL, NULL, result, err, errcap, 0,
                     timeout_ms);
}

PfResult pf_http_get_stream(const PfConnConfig *conn, const char *path,
                            const char *extra_headers,
                            PfHttpDataFn fn, void *ctx,
                            PfHttpResult *result,
                            char *err, size_t errcap)
{
    return pf_http_get_stream_timeout(conn, 0, path, extra_headers, fn, ctx,
                                      result, err, errcap);
}

PfResult pf_http_get_stream_timeout(const PfConnConfig *conn,
                                    uint32_t timeout_ms, const char *path,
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
                     NULL, 0, 0, NULL, NULL, fn, ctx, result, err, errcap, 0,
                     timeout_ms);
}
