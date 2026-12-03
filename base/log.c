/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/log.h"
#include "port/port.h"

#include <stdarg.h>

#define LOG_BUF_CAP 8192
#define LOG_RING_CAP 4096
/* Keep the file bounded; reports read only the newest NF KB of it. */
#define LOG_FILE_CAP (64 * 1024)

static char   g_path[256];
static int    g_enabled;
static int    g_fd = -1;
static char   g_buf[LOG_BUF_CAP];
static size_t g_len;
static size_t g_written;   /* bytes in the open file, for the size cap */
static int    g_dropped;
static char   g_ring[LOG_RING_CAP];
static size_t g_ring_len;
static size_t g_ring_pos;
/* The worker, audio and main threads all log; without this the shared buffer
 * loses or interleaves lines. */
static PortMutex *g_lock;

static void lock_log(void)
{
    if (!g_lock) port_mutex_init(&g_lock);
    if (g_lock) port_mutex_lock(g_lock);
}

static void unlock_log(void)
{
    if (g_lock) port_mutex_unlock(g_lock);
}

static void flush_locked(void);

void pf_log_init(const char *path, int enabled)
{
    lock_log();
    pf_strlcpy(g_path, path ? path : "", sizeof(g_path));
    g_enabled = enabled ? 1 : 0;
    g_len = 0;
    g_written = 0;
    g_dropped = 0;
    g_ring_len = g_ring_pos = 0;
    if (g_fd >= 0) { port_fs_close(g_fd); g_fd = -1; }
    unlock_log();
}

void pf_log_set_enabled(int enabled)
{
    lock_log();
    if (!enabled) {
        flush_locked();
        if (g_fd >= 0) { port_fs_close(g_fd); g_fd = -1; }
    }
    g_enabled = enabled ? 1 : 0;
    unlock_log();
}

int pf_log_enabled(void)
{
    int enabled;
    lock_log();
    enabled = g_enabled;
    unlock_log();
    return enabled;
}

static void ring_add(const char *text, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        g_ring[g_ring_pos] = text[i];
        g_ring_pos = (g_ring_pos + 1) % LOG_RING_CAP;
        if (g_ring_len < LOG_RING_CAP) g_ring_len++;
    }
}

static void open_if_needed(void)
{
    uint32_t size = 0;
    int have;
    int flags = PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_APPEND;

    if (g_fd >= 0 || !g_enabled || !g_path[0]) return;
    /* Start a fresh file once the old one is full, so the card cannot fill
     * up over months of run history. */
    have = port_fs_stat(g_path, &size, NULL) == PF_OK;
    if (have && size >= LOG_FILE_CAP) {
        flags = PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC;
        size = 0;
    }
    g_fd = port_fs_open(g_path, flags, 0644);
    g_written = g_fd >= 0 ? (size_t)size : 0;
}

static void flush_locked(void)
{
    if (g_fd < 0 || g_len == 0) { g_len = 0; return; }
    if (port_fs_write(g_fd, g_buf, (int)g_len) != (int)g_len) {
        g_dropped++;
        port_fs_close(g_fd);
        g_fd = -1;
        g_written = 0;
    } else {
        g_written += g_len;
        if (g_written >= LOG_FILE_CAP) {
            /* The next line reopens through open_if_needed() and truncates. */
            port_fs_close(g_fd);
            g_fd = -1;
        }
    }
    g_len = 0;
}

void pf_log_flush(void)
{
    lock_log();
    flush_locked();
    unlock_log();
}

void pf_log_close(void)
{
    lock_log();
    flush_locked();
    if (g_fd >= 0) { port_fs_close(g_fd); g_fd = -1; }
    unlock_log();
}

void pf_logf(const char *fmt, ...)
{
    char line[512];
    int n;
    uint32_t ms;
    va_list ap;
    size_t need;

    lock_log();
    ms = port_now_ms();
    n = snprintf(line, sizeof(line), "[%u.%03u] ", (unsigned)(ms / 1000u), (unsigned)(ms % 1000u));
    if (n < 0) { unlock_log(); return; }
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    va_end(ap);
    n = (int)strlen(line);
    if (n < (int)sizeof(line) - 1) {
        line[n++] = '\n';
        line[n] = 0;
    }
    ring_add(line, (size_t)n);
    if (!g_enabled) { unlock_log(); return; }
    open_if_needed();
    if (g_fd < 0) { unlock_log(); return; }
    need = (size_t)n;
    if (g_len + need > sizeof(g_buf)) flush_locked();
    if (need > sizeof(g_buf)) { unlock_log(); return; }
    memcpy(g_buf + g_len, line, need);
    g_len += need;
    unlock_log();
}

/* cap is the size of out, so one byte always goes to the terminating NUL. */
void pf_log_ring(char *out, size_t cap)
{
    size_t i, copy;
    if (!out || cap == 0) return;
    lock_log();
    copy = PF_MINV(cap - 1u, g_ring_len);
    for (i = 0; i < copy; i++) {
        size_t idx = (g_ring_pos + LOG_RING_CAP - g_ring_len + i) % LOG_RING_CAP;
        out[i] = g_ring[idx];
    }
    out[copy] = 0;
    unlock_log();
}

int pf_log_dropped(void)
{
    int dropped;
    lock_log();
    dropped = g_dropped;
    unlock_log();
    return dropped;
}

void pf_log_clear(void)
{
    lock_log();
    if (g_fd >= 0) {
        port_fs_close(g_fd);
        g_fd = -1;
    }
    if (g_path[0]) port_fs_remove(g_path);
    g_len = 0;
    g_written = 0;
    g_dropped = 0;
    g_ring_len = g_ring_pos = 0;
    unlock_log();
}

size_t pf_log_tail(char *out, size_t cap)
{
    uint32_t size = 0;
    int64_t start;
    size_t got = 0;
    int fd;

    if (!out || cap == 0) return 0;
    out[0] = 0;
    lock_log();
    flush_locked();
    if (!g_path[0] || port_fs_stat(g_path, &size, NULL) != PF_OK || size == 0) {
        unlock_log();
        return 0;
    }
    start = (int64_t)size - (int64_t)(cap - 1);
    if (start < 0) start = 0;
    fd = port_fs_open(g_path, PORT_OPEN_READ, 0);
    if (fd < 0) {
        unlock_log();
        return 0;
    }
    if (start > 0 && port_fs_seek(fd, start, 0) < 0) {
        port_fs_close(fd);
        unlock_log();
        return 0;
    }
    while (got < cap - 1) {
        int n = port_fs_read(fd, out + got, (int)(cap - 1 - got));
        if (n <= 0) break;
        got += (size_t)n;
    }
    port_fs_close(fd);
    unlock_log();
    out[got] = 0;
    /* A tail starts mid-line; drop the partial first line. */
    if (start > 0) {
        char *nl = memchr(out, '\n', got);
        if (nl) {
            size_t skip = (size_t)(nl - out) + 1;
            memmove(out, out + skip, got - skip);
            got -= skip;
            out[got] = 0;
        }
    }
    return got;
}
