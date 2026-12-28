/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Minimal HTTP/1.1 client for the PSP.  Plain HTTP only; reuses idle direct
 * keep-alive connections, hard timeouts, Content-Length/chunked bodies, one
 * redirect. */
#ifndef IO_HTTP_H
#define IO_HTTP_H

#include "base/config.h"

#define PF_HTTP_MAX_HEADER 8192

/* Closes every idle pooled connection.  Call before tearing down the network,
 * VPN or TLS state, or between test servers. */
void pf_http_close_idle(void);

typedef struct PfHttpResult {
    int    status;
    size_t body_len;
    int    truncated;
    char   content_type[64];
    char   location[6144];
} PfHttpResult;

/* `path` must start with '/'.  `extra_headers` may be NULL or contain complete
 * "Name: value\r\n" lines.  The response body is stored in `out` (always
 * NUL-terminated when cap > 0).  Returns PF_E_HTTP for >=400 responses, with
 * the body still available for diagnostics. */
PfResult pf_http_request(const PfConnConfig *conn,
                         const char *method, const char *path,
                         const char *extra_headers,
                         const void *body, size_t body_len,
                         uint8_t *out, size_t cap, PfHttpResult *result,
                         char *err, size_t errcap);

/* Same, with a per-request inactivity/connect timeout in milliseconds.  0
 * keeps the normal defaults.  Used by the stream lane so it can return to
 * feeding the decoder without changing timeouts for the other lanes. */
PfResult pf_http_request_timeout(const PfConnConfig *conn, uint32_t timeout_ms,
                                 const char *method, const char *path,
                                 const char *extra_headers,
                                 const void *body, size_t body_len,
                                 uint8_t *out, size_t cap, PfHttpResult *result,
                                 char *err, size_t errcap);

/* As above, but `prefix != 0` accepts a body larger than `cap`: only the
 * first `cap` bytes are fetched, the connection is closed, and `truncated`
 * is set.  Used for playlists, where only the first segments are needed. */
PfResult pf_http_request_prefix(const PfConnConfig *conn,
                                const char *method, const char *path,
                                const char *extra_headers,
                                const void *body, size_t body_len,
                                uint8_t *out, size_t cap, int prefix,
                                PfHttpResult *result,
                                char *err, size_t errcap);

PfResult pf_http_request_prefix_timeout(const PfConnConfig *conn,
                                        uint32_t timeout_ms,
                                        const char *method, const char *path,
                                        const char *extra_headers,
                                        const void *body, size_t body_len,
                                        uint8_t *out, size_t cap, int prefix,
                                        PfHttpResult *result,
                                        char *err, size_t errcap);

/* Called once per response body line (CR/LF stripped).  Return 0 to stop
 * reading and close the connection; the request then succeeds. */
typedef int (*PfHttpLineFn)(void *ctx, const char *line, size_t len);

/* Called once per response body chunk, in order.  Return 0 to stop reading
 * early; the request then succeeds with `truncated` set.  Used to stream a
 * download to a file without buffering the whole body. */
typedef int (*PfHttpDataFn)(void *ctx, const uint8_t *data, size_t len);

/* Streams a response body line by line without buffering it.  Used for
 * playlists, which repeat a long query string per segment and can be many
 * megabytes for a feature film. */
PfResult pf_http_get_lines(const PfConnConfig *conn, const char *path,
                           const char *extra_headers,
                           PfHttpLineFn fn, void *ctx,
                           PfHttpResult *result,
                           char *err, size_t errcap);

PfResult pf_http_get_lines_timeout(const PfConnConfig *conn,
                                   uint32_t timeout_ms, const char *path,
                                   const char *extra_headers,
                                   PfHttpLineFn fn, void *ctx,
                                   PfHttpResult *result,
                                   char *err, size_t errcap);

/* Streams a binary response body to `fn` in 8 KB chunks; the whole body never
 * sits in RAM.  Used by the update download so a multi-MB EBOOT fits on the
 * PSP.  Supports chunked bodies and redirects. */
PfResult pf_http_get_stream(const PfConnConfig *conn, const char *path,
                            const char *extra_headers,
                            PfHttpDataFn fn, void *ctx,
                            PfHttpResult *result,
                            char *err, size_t errcap);

PfResult pf_http_get_stream_timeout(const PfConnConfig *conn,
                                    uint32_t timeout_ms, const char *path,
                                    const char *extra_headers,
                                    PfHttpDataFn fn, void *ctx,
                                    PfHttpResult *result,
                                    char *err, size_t errcap);

const char *pf_http_status_text(int status);

#endif
