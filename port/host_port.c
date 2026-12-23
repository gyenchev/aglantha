/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _DARWIN_C_SOURCE
#include "port/port.h"
#include <stdlib.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>

#include "port/host_api.h"
#include "base/log.h"
#include "base/ppm.h"
#include "jelly/videostream.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char g_data_dir[512];
static char g_cache_dir[512];
static int  g_inited;
static int  g_quit;
static int  g_suspend;
static int  g_cpu_mhz = 222;

static void ensure_dir(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) mkdir(path, 0755);
}

PfResult port_init(void)
{
    const char *env;
    if (g_inited) return PF_OK;
    signal(SIGPIPE, SIG_IGN);
    env = getenv("AGLANTHA_DATA");
    if (env && *env) pf_strlcpy(g_data_dir, env, sizeof(g_data_dir));
    else pf_strlcpy(g_data_dir, "run", sizeof(g_data_dir));
    ensure_dir(g_data_dir);
    snprintf(g_cache_dir, sizeof(g_cache_dir), "%s/cache", g_data_dir);
    ensure_dir(g_cache_dir);
    g_inited = 1;
    return PF_OK;
}

void port_shutdown(void)
{
    g_inited = 0;
}

const char *port_data_dir(void) { return g_data_dir[0] ? g_data_dir : "run"; }
const char *port_cache_dir(void) { return g_cache_dir[0] ? g_cache_dir : "run/cache"; }

/* The PSP may end the process the moment this returns; the hook lets a test
 * check that everything that had to be flushed already was. */
static void (*g_exit_saved_hook)(void *);
static void *g_exit_saved_ctx;

void host_set_exit_saved_hook(void (*fn)(void *), void *ctx)
{
    g_exit_saved_hook = fn;
    g_exit_saved_ctx = ctx;
}

void port_exit_saved(void)
{
    if (g_exit_saved_hook) g_exit_saved_hook(g_exit_saved_ctx);
}
int port_wants_quit(void)
{
    if (g_quit) { g_quit = 0; return 1; }
    return 0;
}
int port_on_psp(void) { return 0; }

static PortSuspendHook g_suspend_hook;
static void *g_suspend_ctx;

void port_set_suspend_hook(PortSuspendHook fn, void *ctx)
{
    g_suspend_hook = fn;
    g_suspend_ctx = ctx;
}

/* Host-side stand-in for the PSP power callback's PSP_POWER_CB_SUSPENDING. */
void host_suspend_before(void)
{
    if (g_suspend_hook) g_suspend_hook(g_suspend_ctx);
}
void host_suspend_simulate(void) { g_suspend = 1; }
int port_suspend_resumed(void)
{
    int v = g_suspend;
    g_suspend = 0;
    return v;
}

/* The host has no CFW loader.  The staged commit itself is portable and is
 * exercised directly by the tests. */
int port_update_launch(const char *staged_path)
{
    (void)staged_path;
    return PF_E_UNSUPPORTED;
}

uint32_t port_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL);
}

uint32_t port_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL);
}

uint64_t port_wall_seconds(void)
{
    return (uint64_t)time(NULL);
}

uint32_t port_random(void)
{
    static uint32_t state = 0x12345678u;
    state ^= port_now_us();
    state ^= (uint32_t)(uintptr_t)&state;
    state = state * 1664525u + 1013904223u;
    return state;
}

void port_random_bytes(void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        while (got < len) {
            ssize_t n = read(fd, p + got, len - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(fd);
    }
    /* /dev/urandom is present on macOS and Linux; keep a deterministic-ish
     * fallback for the rare container where it is not readable. */
    while (got < len) {
        uint32_t r = port_random();
        size_t n = len - got < sizeof(r) ? len - got : sizeof(r);
        memcpy(p + got, &r, n);
        got += n;
    }
}

void port_sleep_ms(int ms)
{
    if (ms <= 0) return;
    usleep((useconds_t)ms * 1000);
}

int port_cpu_mhz(void) { return g_cpu_mhz; }
int port_cpu_set(int mhz) { g_cpu_mhz = mhz; return mhz; }
void port_cpu_restore(void) { g_cpu_mhz = 222; }

/* ---------------------------------------------------------------- file I/O */
static int flags_to_posix(int flags)
{
    int f = 0;
    if ((flags & PORT_OPEN_READ) && (flags & PORT_OPEN_WRITE)) f |= O_RDWR;
    else if (flags & PORT_OPEN_WRITE) f |= O_WRONLY;
    else f |= O_RDONLY;
    if (flags & PORT_OPEN_CREATE) f |= O_CREAT;
    if (flags & PORT_OPEN_TRUNC) f |= O_TRUNC;
    if (flags & PORT_OPEN_APPEND) f |= O_APPEND;
    return f;
}

int port_fs_open(const char *path, int flags, int mode)
{
    int fd = open(path, flags_to_posix(flags), mode);
    return fd < 0 ? PF_E_IO : fd;
}

int port_fs_read(int fd, void *buf, int bytes)
{
    ssize_t n;
    if (fd < 0) return PF_E_IO;
    do { n = read(fd, buf, (size_t)bytes); } while (n < 0 && errno == EINTR);
    return n < 0 ? PF_E_IO : (int)n;
}

int port_fs_write(int fd, const void *buf, int bytes)
{
    const uint8_t *p = (const uint8_t *)buf;
    int done = 0;
    if (fd < 0) return PF_E_IO;
    while (done < bytes) {
        ssize_t n = write(fd, p + done, (size_t)(bytes - done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return PF_E_IO;
        }
        done += (int)n;
    }
    return done;
}

int64_t port_fs_seek(int fd, int64_t offset, int whence)
{
    off_t r = lseek(fd, (off_t)offset, whence);
    return r < 0 ? (int64_t)PF_E_IO : (int64_t)r;
}

int port_fs_close(int fd)
{
    return fd < 0 ? PF_E_IO : (close(fd) == 0 ? 0 : PF_E_IO);
}

int port_fs_mkdir(const char *path)
{
    struct stat st;
    if (mkdir(path, 0755) == 0) return 0;
    if (errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    return PF_E_IO;
}
int port_fs_rmdir(const char *path) { return rmdir(path) == 0 ? 0 : PF_E_IO; }
int port_fs_remove(const char *path) { return remove(path) == 0 ? 0 : PF_E_IO; }
int port_fs_rename(const char *from, const char *to)
{
    return rename(from, to) == 0 ? 0 : PF_E_IO;
}
void port_fs_sync(void) {}

int port_fs_stat(const char *path, uint32_t *size, int *is_dir)
{
    struct stat st;
    if (stat(path, &st) != 0) return PF_E_NOTFOUND;
    if (st.st_size < 0 || (uint64_t)st.st_size > 0xFFFFFFFFu)
        return PF_E_UNSUPPORTED;
    if (size) *size = (uint32_t)st.st_size;
    if (is_dir) *is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    return PF_OK;
}

int port_fs_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

int port_fs_list_dir(const char *path, PortDirFn fn, void *ctx)
{
    DIR *d;
    struct dirent *e;
    if (!path || !fn) return PF_E_ARG;
    d = opendir(path);
    if (!d) return PF_E_IO;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        fn(e->d_name, ctx);
    }
    closedir(d);
    return PF_OK;
}

int port_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    int fd = port_fs_open(path, PORT_OPEN_READ, 0);
    size_t total = 0;
    if (fd < 0) return PF_E_IO;
    while (total < cap) {
        size_t left = cap - total;
        int chunk = (int)(left > 256u * 1024u ? 256u * 1024u : left);
        int n = port_fs_read(fd, (uint8_t *)buf + total, chunk);
        if (n < 0) { port_fs_close(fd); return PF_E_IO; }
        if (n == 0) break;
        total += (size_t)n;
    }
    port_fs_close(fd);
    if (out_len) *out_len = total;
    return PF_OK;
}

int port_fs_write_file_atomic(const char *path, const void *buf, size_t len)
{
    char tmp[600];
    int fd;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fd = port_fs_open(tmp, PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0644);
    if (fd < 0) return PF_E_IO;
    if (port_fs_write(fd, buf, (int)len) != (int)len) {
        port_fs_close(fd);
        port_fs_remove(tmp);
        return PF_E_IO;
    }
    if (port_fs_close(fd) != 0) { port_fs_remove(tmp); return PF_E_IO; }
    if (port_fs_rename(tmp, path) != 0) { port_fs_remove(tmp); return PF_E_IO; }
    return 0;
}

/* ----------------------------------------------------------------- network */
static char g_fake_host[128];
static int  g_fake_port;

PfResult port_net_init(void) { return PF_OK; }
void port_net_shutdown(void) {}
/* Simulator: scripts can pull the link down to exercise the reconnect screen. */
static PortNetState g_net_state = PORT_NET_CONNECTED;
static int g_net_disconnect_calls;
static int g_net_app_disconnect;
void host_net_set(int state)
{
    g_net_app_disconnect = 0;
    g_net_state = (PortNetState)state;
}
int host_net_disconnect_count(void) { return g_net_disconnect_calls; }
PortNetState port_net_state(void) { return g_net_state; }
uint32_t port_net_generation(void) { return 0; }
static PortWaitHook g_wait_hook;
static void *g_wait_ctx;
static volatile int g_hook_lock, g_hook_users, g_hook_changing;

static void hook_lock(void)
{
    while (__sync_lock_test_and_set(&g_hook_lock, 1))
        port_sleep_ms(1);
}

static void hook_unlock(void)
{
    __sync_lock_release(&g_hook_lock);
}

void port_set_wait_hook(PortWaitHook fn, void *ctx)
{
    hook_lock();
    /* Stop new callbacks and wait for the ones in flight before changing the
     * context. */
    g_hook_changing = 1;
    while (g_hook_users) {
        hook_unlock();
        port_sleep_ms(1);
        hook_lock();
    }
    g_wait_hook = fn;
    g_wait_ctx = ctx;
    g_hook_changing = 0;
    hook_unlock();
}

void port_wait_hook(void)
{
    PortWaitHook fn;
    void *ctx;
    hook_lock();
    fn = g_hook_changing ? NULL : g_wait_hook;
    ctx = g_wait_ctx;
    if (fn) g_hook_users++;
    hook_unlock();
    if (fn) {
        fn(ctx);
        hook_lock();
        g_hook_users--;
        hook_unlock();
    }
}

PfResult port_net_ensure(int timeout_ms)
{
    (void)timeout_ms;
    if (g_net_app_disconnect && g_net_state == PORT_NET_DOWN) {
        g_net_app_disconnect = 0;
        g_net_state = PORT_NET_CONNECTED;
    }
    return PF_OK;
}
void port_net_set_preferred_profile(int id) { (void)id; }

static char g_net_name[64] = "Home Wi-Fi";

void host_net_set_name(const char *name)
{
    pf_strlcpy(g_net_name, name ? name : "", sizeof(g_net_name));
}

int port_net_connection_name(char *name, size_t cap)
{
    if (!name || cap == 0) return 0;
    name[0] = 0;
    if (!g_net_name[0]) return 0;
    pf_strlcpy(name, g_net_name, cap);
    return name[0] != 0;
}

int port_net_current_profile(char *name, size_t cap)
{
    if (name && cap) name[0] = 0;
    return 0;
}
int port_net_disconnect(void)
{
    g_net_disconnect_calls++;
    if (g_net_state != PORT_NET_DOWN) {
        g_net_state = PORT_NET_DOWN;
        g_net_app_disconnect = 1;
    }
    return PF_OK;
}
int port_net_connect_profile(int id) { (void)id; return PF_E_UNSUPPORTED; }
int port_wlan_switch_on(void) { return 1; }
void port_keep_awake(int active) { (void)active; }
int port_netconf_open(void) { return PF_E_UNSUPPORTED; }
int port_netconf_poll(void) { return 1; }

void host_set_fake_server(const char *host, int port)
{
    pf_strlcpy(g_fake_host, host ? host : "", sizeof(g_fake_host));
    g_fake_port = port;
}

int port_tcp_connect(const char *host, int portnum, int timeout_ms,
                     char *err, size_t errcap)
{
    struct addrinfo hints, *res = NULL, *rp;
    char portstr[16];
    int fd = -1;
    int rc;
    if (err && errcap) err[0] = 0;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portstr, sizeof(portstr), "%d", portnum);
    rc = getaddrinfo(host, portstr, &hints, &res);
    if (rc != 0) {
        if (err) snprintf(err, errcap, "cannot resolve %s", host);
        return PF_E_NET;
    }
    for (rp = res; rp; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
        if (rc == 0) break;
        if (errno == EINPROGRESS) {
            fd_set wfds;
            struct timeval tv;
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            tv.tv_sec = timeout_ms / 1000;
            tv.tv_usec = (timeout_ms % 1000) * 1000;
            rc = select(fd + 1, NULL, &wfds, NULL, &tv);
            if (rc > 0 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) == 0 &&
                soerr == 0)
                break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        if (err) snprintf(err, errcap, "cannot reach %s:%d", host, portnum);
        return PF_E_NET;
    }
    return fd;
}

static int wait_fd(int fd, int for_write, int timeout_ms)
{
    fd_set set;
    struct timeval tv;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return select(fd + 1, for_write ? NULL : &set, for_write ? &set : NULL, NULL, &tv);
}

int port_tcp_send(int fd, const void *buf, size_t len, int timeout_ms)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    uint32_t start = port_now_ms();
    while (done < len) {
        ssize_t n = send(fd, p + done, len - done, 0);
        if (n > 0) { done += (size_t)n; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            uint32_t spent = port_now_ms() - start;
            int remain = timeout_ms - (int)spent;
            if (remain <= 0) return PF_E_TIMEOUT;
            if (wait_fd(fd, 1, remain) <= 0) return PF_E_TIMEOUT;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return PF_E_NET;
    }
    return (int)done;
}

int port_tcp_recv(int fd, void *buf, size_t len, int timeout_ms)
{
    ssize_t n;
    if (wait_fd(fd, 0, timeout_ms) <= 0) return PF_E_TIMEOUT;
    do { n = recv(fd, buf, len, 0); } while (n < 0 && errno == EINTR);
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? PF_E_TIMEOUT : PF_E_NET;
    return (int)n;
}

void port_tcp_close(int fd)
{
    if (fd >= 0) close(fd);
}

/* -------------------------------------------------------------------- UDP */
int port_udp_open(int port, char *err, size_t errcap)
{
    struct sockaddr_in sa;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        if (err) pf_strlcpy(err, "Could not open UDP socket", errcap);
        return PF_E_NET;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        if (err) pf_strlcpy(err, "Could not bind UDP socket", errcap);
        return PF_E_NET;
    }
    return fd;
}

int port_udp_resolve(const char *host, uint32_t *addr_be, char *err, size_t errcap)
{
    struct addrinfo hints, *res = NULL;
    if (!host || !addr_be) return PF_E_ARG;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        if (err) snprintf(err, errcap, "Cannot resolve %s", host);
        return PF_E_NET;
    }
    *addr_be = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
    return PF_OK;
}

int port_udp_sendto(int fd, uint32_t addr_be, int port, const void *buf,
                    size_t len, int timeout_ms)
{
    struct sockaddr_in sa;
    uint32_t start = port_now_ms();
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = addr_be;
    sa.sin_port = htons((uint16_t)port);
    for (;;) {
        ssize_t n = sendto(fd, buf, len, 0, (struct sockaddr *)&sa, sizeof(sa));
        if (n == (ssize_t)len) return (int)n;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int remain = timeout_ms - (int)(port_now_ms() - start);
            if (remain <= 0) return PF_E_TIMEOUT;
            if (wait_fd(fd, 1, remain) <= 0) return PF_E_TIMEOUT;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return PF_E_NET;
    }
}

int port_udp_recvfrom(int fd, void *buf, size_t len, int timeout_ms,
                      uint32_t *from_addr_be, int *from_port)
{
    uint32_t start = port_now_ms();
    for (;;) {
        struct sockaddr_in sa;
        socklen_t sl = sizeof(sa);
        ssize_t n = recvfrom(fd, buf, len, 0, (struct sockaddr *)&sa, &sl);
        if (n >= 0) {
            if (from_addr_be) *from_addr_be = sa.sin_addr.s_addr;
            if (from_port) *from_port = ntohs(sa.sin_port);
            return (int)n;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            int remain = timeout_ms - (int)(port_now_ms() - start);
            if (remain <= 0) return PF_E_TIMEOUT;
            if (wait_fd(fd, 0, remain) <= 0) return PF_E_TIMEOUT;
            continue;
        }
        if (errno == EINTR) continue;
        return PF_E_NET;
    }
}

void port_udp_close(int fd)
{
    if (fd >= 0) close(fd);
}

/* ---------------------------------------------------------------- graphics */
typedef struct {
    uint8_t *pixels;
    int w, h;
    PortTexFormat fmt;
    int valid;
    int owned;   /* A8 textures alias the caller's buffer */
} HostTex;

static HostTex g_tex[PORT_MAX_TEX];
static uint16_t g_fb[PORT_SCREEN_W * PORT_SCREEN_H];
static int g_clip_x, g_clip_y, g_clip_w = PORT_SCREEN_W, g_clip_h = PORT_SCREEN_H;
static int g_capture_every;
static char g_capture_dir[256];

static uint8_t c5to8(uint16_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static uint8_t c6to8(uint16_t v) { return (uint8_t)((v << 2) | (v >> 4)); }

static uint16_t rgb565(int r, int g, int b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

uint16_t port_image_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return rgb565(r, g, b);
}
void port_set_font_smoothing(int on) { (void)on; }

PfResult port_gfx_init(void)
{
    /* A second init (the tests start the UI more than once) must release the
     * textures owned by the previous run, not just forget their pointers. */
    port_gfx_shutdown();
    memset(g_tex, 0, sizeof(g_tex));
    memset(g_fb, 0, sizeof(g_fb));
    return PF_OK;
}

void port_gfx_shutdown(void)
{
    int i;
    for (i = 0; i < PORT_MAX_TEX; i++) {
        if (g_tex[i].owned) free(g_tex[i].pixels);
        memset(&g_tex[i], 0, sizeof(g_tex[i]));
    }
}

void port_gfx_begin(void) {}
void port_gfx_finish(void) {}
void port_gfx_present(void)
{
    if (g_capture_every > 0) {
        static int frame;
        frame++;
        if (frame % g_capture_every == 0) {
            char path[400];
            snprintf(path, sizeof(path), "%s/frame_%05d.ppm", g_capture_dir, frame);
            host_gfx_capture_ppm(path);
        }
    }
}
void port_gfx_end(void)
{
    port_gfx_finish();
    port_gfx_present();
}

void host_gfx_set_capture_every(int frame_interval, const char *dir)
{
    g_capture_every = frame_interval;
    if (dir) pf_strlcpy(g_capture_dir, dir, sizeof(g_capture_dir));
}

void port_clear(uint16_t color)
{
    int i;
    for (i = 0; i < PORT_SCREEN_W * PORT_SCREEN_H; i++) g_fb[i] = color;
    (void)g_clip_x; (void)g_clip_y; (void)g_clip_w; (void)g_clip_h;
}

void port_clip(int x, int y, int w, int h)
{
    g_clip_x = PF_MAXV(0, x);
    g_clip_y = PF_MAXV(0, y);
    g_clip_w = PF_MINV(w, PORT_SCREEN_W - g_clip_x);
    g_clip_h = PF_MINV(h, PORT_SCREEN_H - g_clip_y);
    if (g_clip_w < 0) g_clip_w = 0;
    if (g_clip_h < 0) g_clip_h = 0;
}

void port_clip_reset(void)
{
    g_clip_x = 0; g_clip_y = 0; g_clip_w = PORT_SCREEN_W; g_clip_h = PORT_SCREEN_H;
}

static void blend_pixel(int x, int y, int r, int g, int b, int a)
{
    uint16_t dst;
    int dr, dg, db;
    if (x < g_clip_x || y < g_clip_y || x >= g_clip_x + g_clip_w || y >= g_clip_y + g_clip_h)
        return;
    if (a >= 255) { g_fb[y * PORT_SCREEN_W + x] = rgb565(r, g, b); return; }
    if (a <= 0) return;
    dst = g_fb[y * PORT_SCREEN_W + x];
    dr = c5to8((dst >> 11) & 31);
    dg = c6to8((dst >> 5) & 63);
    db = c5to8(dst & 31);
    dr = (r * a + dr * (255 - a)) / 255;
    dg = (g * a + dg * (255 - a)) / 255;
    db = (b * a + db * (255 - a)) / 255;
    g_fb[y * PORT_SCREEN_W + x] = rgb565(dr, dg, db);
}

void port_rect(int x, int y, int w, int h, uint16_t color)
{
    int r = c5to8((color >> 11) & 31);
    int g = c6to8((color >> 5) & 63);
    int b = c5to8(color & 31);
    int yy, xx;
    for (yy = y; yy < y + h; yy++)
        for (xx = x; xx < x + w; xx++)
            blend_pixel(xx, yy, r, g, b, 255);
}

void port_rect_alpha(int x, int y, int w, int h, uint16_t color, uint8_t alpha)
{
    int r = c5to8((color >> 11) & 31);
    int g = c6to8((color >> 5) & 63);
    int b = c5to8(color & 31);
    int yy, xx;
    for (yy = y; yy < y + h; yy++)
        for (xx = x; xx < x + w; xx++)
            blend_pixel(xx, yy, r, g, b, alpha);
}

void port_ribbon_alpha(int x, int w, const int16_t *top,
                       const int16_t *bottom, uint16_t color, uint8_t alpha)
{
    int r = c5to8((color >> 11) & 31);
    int g = c6to8((color >> 5) & 63);
    int b = c5to8(color & 31);
    int i, yy;
    if (!top || !bottom || w <= 0 || alpha == 0) return;
    for (i = 0; i < w; i++) {
        int y0 = ((int)top[i] + (int)top[i + 1]) / 2;
        int y1 = ((int)bottom[i] + (int)bottom[i + 1]) / 2;
        for (yy = y0; yy < y1; yy++)
            blend_pixel(x + i, yy, r, g, b, alpha);
    }
}

void port_tex_upload(int slot, const void *pixels, int w, int h, PortTexFormat fmt)
{
    size_t bpp = fmt == PORT_FMT_RGBA8888 ? 4u : fmt == PORT_FMT_A8 ? 1u : 2u;
    if (slot < 0 || slot >= PORT_MAX_TEX || !pixels || w <= 0 || h <= 0) return;
    if (g_tex[slot].owned) free(g_tex[slot].pixels);
    if (fmt == PORT_FMT_A8) {
        /* The dynamic font atlas is written in place; alias it. */
        g_tex[slot].pixels = (uint8_t *)pixels;
        g_tex[slot].owned = 0;
    } else {
        g_tex[slot].pixels = (uint8_t *)malloc((size_t)w * (size_t)h * bpp);
        if (!g_tex[slot].pixels) { g_tex[slot].valid = 0; g_tex[slot].owned = 0; return; }
        memcpy(g_tex[slot].pixels, pixels, (size_t)w * (size_t)h * bpp);
        g_tex[slot].owned = 1;
    }
    g_tex[slot].w = w;
    g_tex[slot].h = h;
    g_tex[slot].fmt = fmt;
    g_tex[slot].valid = 1;
}

void port_tex_dirty(int slot, int x, int y, int w, int h)
{
    (void)slot; (void)x; (void)y; (void)w; (void)h;
}

void port_draw_quads(int slot, const PortQuad *quads, int count)
{
    HostTex *t;
    int qi;
    if (slot < 0 || slot >= PORT_MAX_TEX) return;
    t = &g_tex[slot];
    if (!t->valid || !t->pixels) return;
    for (qi = 0; qi < count; qi++) {
        const PortQuad *q = &quads[qi];
        int qr = c5to8((q->color >> 11) & 31);
        int qg = c6to8((q->color >> 5) & 63);
        int qb = c5to8(q->color & 31);
        int x, y;
        int u0 = q->u0, u1 = q->u1, v0 = q->v0, v1 = q->v1;
        if (q->w <= 0 || q->h <= 0) continue;
        for (y = 0; y < q->h; y++) {
            int py = q->y + y;
            int ty;
            if (py < g_clip_y || py >= g_clip_y + g_clip_h) continue;
            ty = v0 + (int)((int64_t)(v1 - v0) * y / q->h);
            ty = ty * t->h / 65536;
            if (ty < 0) ty = 0;
            if (ty >= t->h) ty = t->h - 1;
            for (x = 0; x < q->w; x++) {
                int px = q->x + x;
                int tx;
                int r, g, b, a;
                if (px < g_clip_x || px >= g_clip_x + g_clip_w) continue;
                tx = u0 + (int)((int64_t)(u1 - u0) * x / q->w);
                tx = tx * t->w / 65536;
                if (tx < 0) tx = 0;
                if (tx >= t->w) tx = t->w - 1;
                if (t->fmt == PORT_FMT_RGBA8888) {
                    const uint8_t *p = t->pixels + ((size_t)ty * t->w + tx) * 4;
                    r = p[0]; g = p[1]; b = p[2];
                    a = p[3] * q->alpha / 255;
                } else if (t->fmt == PORT_FMT_A8) {
                    const uint8_t *p = t->pixels + ((size_t)ty * t->w + tx);
                    r = 255; g = 255; b = 255;
                    a = *p * q->alpha / 255;
                } else {
                    const uint8_t *p = t->pixels + ((size_t)ty * t->w + tx) * 2;
                    uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
                    r = c5to8((v >> 11) & 31);
                    g = c6to8((v >> 5) & 63);
                    b = c5to8(v & 31);
                    a = q->alpha;
                }
                r = r * qr / 255;
                g = g * qg / 255;
                b = b * qb / 255;
                blend_pixel(px, py, r, g, b, a);
            }
        }
    }
}

int host_gfx_capture_ppm(const char *path)
{
    return pf_ppm_write((const uint8_t *)g_fb, PORT_SCREEN_W,
                        PORT_SCREEN_W, PORT_SCREEN_H, path);
}

/* ------------------------------------------------------------------- input */
static uint32_t g_held, g_prev, g_taps;
static int g_ax, g_ay;

void port_input_poll(PortInput *in)
{
    uint32_t pressed, released;
    if (!in) return;
    pressed = (g_held ^ g_prev) & g_held;
    released = (g_held ^ g_prev) & g_prev;
    g_prev = g_held;
    pressed |= g_taps;
    in->held = g_held;
    in->pressed = pressed;
    in->released = released;
    in->analog_x = g_ax;
    in->analog_y = g_ay;
    g_taps = 0;
}

void host_input_set_held(uint32_t mask) { g_held = mask; }
void host_input_tap(PfKey key) { g_taps |= PFK_BIT(key); g_taps &= ~0x80000000u; }
void host_input_analog(int x, int y) { g_ax = x; g_ay = y; }

/* ---------------------------------------------------------------- threads */
struct PortMutex { pthread_mutex_t m; };
struct PortSema { pthread_mutex_t m; pthread_cond_t c; int count; };
struct PortThread {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t done_cond;
    PortThreadFn fn;
    void *arg;
    int done;
    char name[32];
};

static volatile unsigned g_threads;

PfResult port_mutex_init(PortMutex **out)
{
    PortMutex *m = (PortMutex *)calloc(1, sizeof(PortMutex));
    if (!m) return PF_E_MEM;
    pthread_mutex_init(&m->m, NULL);
    *out = m;
    return PF_OK;
}

void port_mutex_destroy(PortMutex *m)
{
    if (!m) return;
    pthread_mutex_destroy(&m->m);
    free(m);
}

void port_mutex_lock(PortMutex *m) { if (m) pthread_mutex_lock(&m->m); }
void port_mutex_unlock(PortMutex *m) { if (m) pthread_mutex_unlock(&m->m); }

PfResult port_sema_init(PortSema **out, int initial)
{
    PortSema *s = (PortSema *)calloc(1, sizeof(PortSema));
    if (!s) return PF_E_MEM;
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->count = initial;
    *out = s;
    return PF_OK;
}

void port_sema_destroy(PortSema *s)
{
    if (!s) return;
    pthread_cond_destroy(&s->c);
    pthread_mutex_destroy(&s->m);
    free(s);
}

void port_sema_post(PortSema *s)
{
    if (!s) return;
    pthread_mutex_lock(&s->m);
    s->count++;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
}

PfResult port_sema_wait(PortSema *s, int timeout_ms)
{
    struct timespec ts;
    int rc = 0;
    if (!s) return PF_E_ARG;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&s->m);
    while (s->count == 0 && rc == 0)
        rc = pthread_cond_timedwait(&s->c, &s->m, &ts);
    if (s->count > 0) s->count--;
    pthread_mutex_unlock(&s->m);
    return rc == 0 ? PF_OK : PF_E_TIMEOUT;
}

static void *host_thread_main(void *p)
{
    PortThread *t = (PortThread *)p;
    t->fn(t->arg);
    pthread_mutex_lock(&t->lock);
    t->done = 1;
    pthread_cond_broadcast(&t->done_cond);
    pthread_mutex_unlock(&t->lock);
    __sync_fetch_and_sub(&g_threads, 1);
    return NULL;
}

PfResult port_thread_start(PortThread **out, const char *name, PortThreadFn fn,
                           void *arg, int stack_kb)
{
    PortThread *t;
    pthread_attr_t attr;
    (void)stack_kb;
    if (!out || !fn) return PF_E_ARG;
    t = (PortThread *)calloc(1, sizeof(PortThread));
    if (!t) return PF_E_MEM;
    t->fn = fn;
    t->arg = arg;
    pf_strlcpy(t->name, name ? name : "worker", sizeof(t->name));
    if (pthread_mutex_init(&t->lock, NULL) != 0) {
        free(t);
        return PF_E_MEM;
    }
    if (pthread_cond_init(&t->done_cond, NULL) != 0) {
        pthread_mutex_destroy(&t->lock);
        free(t);
        return PF_E_MEM;
    }
    pthread_attr_init(&attr);
    /* Use a fixed floor instead of the platform default: glibc gives threads
     * 8 MB and hides oversized frames, while musl (Alpine, used by the release
     * container) gives only 128 KB, which overflowed the network worker.  The
     * host also needs more than the PSP's 192 KB for the libc resolver and
     * http redirect recursion.  Sanitizers inflate frames with redzones, so
     * they keep the platform default. */
#if !defined(PF_ASAN)
    {
        size_t bytes = (size_t)(stack_kb > 0 ? stack_kb : 0) * 1024u;
        if (bytes < 1024u * 1024u) bytes = 1024u * 1024u;
        (void)pthread_attr_setstacksize(&attr, bytes);
    }
#endif
    __sync_fetch_and_add(&g_threads, 1);
    if (pthread_create(&t->thread, &attr, host_thread_main, t) != 0) {
        __sync_fetch_and_sub(&g_threads, 1);
        pthread_attr_destroy(&attr);
        pthread_cond_destroy(&t->done_cond);
        pthread_mutex_destroy(&t->lock);
        free(t);
        return PF_E_MEM;
    }
    pthread_attr_destroy(&attr);
    *out = t;
    return PF_OK;
}

PfResult port_thread_join(PortThread *t, int timeout_ms)
{
    struct timespec deadline;
    int rc = 0;
    int done;
    if (!t) return PF_E_ARG;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&t->lock);
    while (!t->done && rc == 0)
        rc = pthread_cond_timedwait(&t->done_cond, &t->lock, &deadline);
    done = t->done;
    pthread_mutex_unlock(&t->lock);
    if (!done) return PF_E_TIMEOUT;
    pthread_join(t->thread, NULL);
    return PF_OK;
}

void port_thread_destroy(PortThread *t)
{
    if (!t) return;
    pthread_cond_destroy(&t->done_cond);
    pthread_mutex_destroy(&t->lock);
    free(t);
}
unsigned port_thread_count(void) { return g_threads; }

int port_thread_is_self(const PortThread *t)
{
    return t && pthread_equal(pthread_self(), t->thread);
}

/* -------------------------------------------------------------------- jpeg */
PfResult port_av_ensure(void) { return PF_OK; }
#ifndef PF_HAVE_JPEG
PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h)
{
    (void)data; (void)len; (void)rgba; (void)w; (void)h;
    return PF_E_UNSUPPORTED;
}
#else
#include <jpeglib.h>
#include <setjmp.h>

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
} JpegErr;

static void jpeg_error_exit(j_common_ptr cinfo)
{
    JpegErr *e = (JpegErr *)cinfo->err;
    longjmp(e->jb, 1);
}

static void jpeg_output_message(j_common_ptr cinfo)
{
    char buf[JMSG_LENGTH_MAX];
    (*cinfo->err->format_message)(cinfo, buf);
    (void)buf;
}

static uint8_t *g_jpeg_out;
static size_t g_jpeg_cap;

PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h)
{
    struct jpeg_decompress_struct cinfo;
    JpegErr jerr;
    size_t need;
    if (!data || !len || !rgba || !w || !h) return PF_E_ARG;
    memset(&cinfo, 0, sizeof(cinfo));
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_error_exit;
    jerr.pub.output_message = jpeg_output_message;
    if (setjmp(jerr.jb)) {
        jpeg_destroy_decompress(&cinfo);
        return PF_E_PARSE;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)(uintptr_t)data, (unsigned long)len);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return PF_E_PARSE;
    }
    cinfo.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&cinfo);
    if (cinfo.output_width == 0 || cinfo.output_height == 0 ||
        cinfo.output_width > 2048 || cinfo.output_height > 1024) {
        jpeg_destroy_decompress(&cinfo);
        return PF_E_UNSUPPORTED;
    }
    need = (size_t)cinfo.output_width * cinfo.output_height * 4u;
    if (need > g_jpeg_cap) {
        uint8_t *np = (uint8_t *)realloc(g_jpeg_out, need);
        if (!np) { jpeg_destroy_decompress(&cinfo); return PF_E_MEM; }
        g_jpeg_out = np;
        g_jpeg_cap = need;
    }
    while (cinfo.output_scanline < cinfo.output_height) {
        uint8_t *row = g_jpeg_out + (size_t)cinfo.output_scanline *
                                     cinfo.output_width * 4u;
        JSAMPROW rows[1];
        rows[0] = row;
        jpeg_read_scanlines(&cinfo, rows, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *rgba = g_jpeg_out;
    *w = (int)cinfo.output_width;
    *h = (int)cinfo.output_height;
    return PF_OK;
}
#endif

/* ------------------------------------------------------------------- video */
#define HOST_MEM_SLOTS 8
typedef struct HostMemSlot {
    void *ptr;
    size_t bytes;
    PortMemKind kind;
} HostMemSlot;

static HostMemSlot g_mem_slots[HOST_MEM_SLOTS];
static volatile int g_mem_lock;

static void host_mem_lock(void)
{
    while (__sync_lock_test_and_set(&g_mem_lock, 1))
        ;
}

static void host_mem_unlock(void) { __sync_lock_release(&g_mem_lock); }

void *port_mem_alloc_large(PortMemKind kind, size_t bytes)
{
    size_t used = 0;
    int free_slot = -1;
    int i;
    void *p;
    if (kind < 0 || kind >= PORT_MEM_KIND_COUNT || bytes == 0 ||
        bytes > port_mem_kind_limit(kind))
        return NULL;
    host_mem_lock();
    for (i = 0; i < HOST_MEM_SLOTS; i++) {
        if (!g_mem_slots[i].ptr) {
            if (free_slot < 0) free_slot = i;
        } else if (g_mem_slots[i].kind == kind) {
            used += g_mem_slots[i].bytes;
        }
    }
    if (free_slot < 0 || used + bytes > port_mem_kind_limit(kind)) {
        host_mem_unlock();
        return NULL;
    }
    p = malloc(bytes);
    if (!p) {
        host_mem_unlock();
        return NULL;
    }
    g_mem_slots[free_slot].ptr = p;
    g_mem_slots[free_slot].bytes = bytes;
    g_mem_slots[free_slot].kind = kind;
    host_mem_unlock();
    return p;
}

void port_mem_free_large(void *ptr)
{
    int i;
    if (!ptr) return;
    host_mem_lock();
    for (i = 0; i < HOST_MEM_SLOTS; i++) {
        if (g_mem_slots[i].ptr != ptr) continue;
        free(g_mem_slots[i].ptr);
        g_mem_slots[i].ptr = NULL;
        g_mem_slots[i].bytes = 0;
        break;
    }
    host_mem_unlock();
}

int port_mem_blocks(PortMemUse *out, int cap)
{
    int i, count = 0;
    host_mem_lock();
    for (i = 0; i < HOST_MEM_SLOTS; i++) {
        if (!g_mem_slots[i].ptr) continue;
        if (out && count < cap) {
            out[count].kind = g_mem_slots[i].kind;
            out[count].bytes = (uint32_t)g_mem_slots[i].bytes;
        }
        count++;
    }
    host_mem_unlock();
    return count;
}

uint32_t port_mem_static_bytes(void) { return 0; }

/* The host has no Media Engine.  By default playback stays unsupported so the
 * tests and old screenshot scripts see the historical stub.  With
 * AGLANTHA_HOST_VIDEO=1 the integration suite opts into a small wall-clock
 * decoder stand-in: it validates and consumes a real PfVideoStream window,
 * advances position/frames from elapsed time, honors pause and reports
 * end/error like the PSP decoder.  No pixels are produced. */
#define HOST_DEC_BYTES (2u * 1024u * 1024u)
#define HOST_SAMPLE_CAP (256u * 1024u)

typedef struct HostVideo {
    int         active;
    PfVideoStream *stream;
    int         src_w, src_h;
    uint32_t    position_ms;
    uint32_t    last_wall_ms;
    int         paused;
    int         seek_ms;
    int         frames;
    int         finished;
    int         failed;
    char        err[160];
} HostVideo;

static HostVideo g_host_video;
static uint8_t g_host_sample[HOST_SAMPLE_CAP] __attribute__((aligned(64)));
static char g_host_video_err[160];
static void *g_dec_block;
static int g_dec_reserved;
static volatile int g_video_lock;

static void video_lock(void)
{
    while (__sync_lock_test_and_set(&g_video_lock, 1))
        port_sleep_ms(1);
}

static void video_unlock(void) { __sync_lock_release(&g_video_lock); }

static int host_video_enabled(void)
{
    const char *env = getenv("AGLANTHA_HOST_VIDEO");
    return env && *env && strcmp(env, "0") != 0;
}

static void host_close_active(void)
{
    void *block = NULL;
    video_lock();
    if (g_host_video.active) block = g_dec_block;
    memset(&g_host_video, 0, sizeof(g_host_video));
    if (block) {
        g_dec_block = NULL;
        g_dec_reserved = 0;
    }
    video_unlock();
    port_mem_free_large(block);
}

int host_video_reserved(void)
{
    int held;
    video_lock();
    held = g_dec_block != NULL;
    video_unlock();
    return held;
}

int host_video_active(void)
{
    int active;
    video_lock();
    active = g_host_video.active;
    video_unlock();
    return active;
}

PfResult port_video_reserve_decoder(void)
{
    void *block;
    video_lock();
    if (g_dec_block) {
        video_unlock();
        return PF_OK;
    }
    block = port_mem_alloc_large(PORT_MEM_DECODER, HOST_DEC_BYTES);
    if (!block) {
        video_unlock();
        pf_logf("video: cannot reserve %u KB decoder block",
                (unsigned)(HOST_DEC_BYTES / 1024u));
        return PF_E_MEM;
    }
    g_dec_block = block;
    g_dec_reserved = 1;
    video_unlock();
    pf_logf("video: decoder block %u KB reserved at %p",
            (unsigned)(HOST_DEC_BYTES / 1024u), block);
    return PF_OK;
}

void port_video_release_reserved(void)
{
    void *block = NULL;
    video_lock();
    if (g_dec_reserved && g_dec_block) {
        block = g_dec_block;
        g_dec_block = NULL;
        g_dec_reserved = 0;
    }
    video_unlock();
    port_mem_free_large(block);
}

static uint32_t host_video_now(void) { return port_now_ms(); }

static void host_video_tick(void)
{
    HostVideo *v = &g_host_video;
    PfVideoStream *s;
    uint32_t now;
    if (!v->active || v->finished || v->failed) return;
    s = v->stream;
    now = host_video_now();
    if (v->paused) {
        v->last_wall_ms = now;
        return;
    }
    {
        uint32_t elapsed = now - v->last_wall_ms;
        if ((int32_t)elapsed > 0) v->position_ms += elapsed;
        v->last_wall_ms = now;
    }
    for (;;) {
        const PfVideoStreamSample *next;
        PfVideoStreamSample meta;
        const uint8_t *data = NULL;
        size_t len = 0;
        int taken;

        if (!s || s->magic != PF_VSTREAM_MAGIC) {
            v->failed = 1;
            pf_strlcpy(v->err, "video stream is not valid", sizeof(v->err));
            break;
        }
        if (s->failed) {
            v->failed = 1;
            pf_strlcpy(v->err, "playback interrupted", sizeof(v->err));
            break;
        }
        if (s->abort) {
            v->finished = 1;
            break;
        }
        if (s->read_samples == s->write_samples) {
            if (s->end) v->finished = 1;
            break;
        }
        __sync_synchronize();
        next = (const PfVideoStreamSample *)((const uint8_t *)s + s->table_off) +
               (s->read_samples % s->table_cap);
        if ((int32_t)(next->pts_ms - v->position_ms) > 0) break;
        memset(&meta, 0, sizeof(meta));
        taken = pf_vstream_take(s, g_host_sample, sizeof(g_host_sample),
                                &data, &len, &meta);
        if (taken == -3) {
            v->failed = 1;
            pf_strlcpy(v->err, "playback interrupted", sizeof(v->err));
            break;
        }
        if (taken == -1) {
            if (s->end) v->finished = 1;
            break;
        }
        if (taken < 0) {
            v->failed = 1;
            pf_strlcpy(v->err, "video sample exceeds decoder buffer",
                       sizeof(v->err));
            break;
        }
        if (taken == 0) break;
        if ((int)meta.pts_ms >= v->seek_ms) v->frames++;
    }
}

PfResult port_video_open(const void *window, const void *audio, size_t len,
                         int seek_ms)
{
    PfVideoStream *stream = (PfVideoStream *)(uintptr_t)window;
    void *block = NULL;
    (void)audio;

    host_close_active();
    if (!host_video_enabled()) {
        port_video_release_reserved();
        return PF_E_UNSUPPORTED;
    }
    if (!stream || len < sizeof(*stream) ||
        stream->magic != PF_VSTREAM_MAGIC || stream->sps_len <= 0 ||
        stream->pps_len <= 0 || stream->data_off > len) {
        port_video_release_reserved();
        pf_strlcpy(g_host_video_err, "invalid video stream",
                   sizeof(g_host_video_err));
        return PF_E_ARG;
    }
    video_lock();
    if (g_dec_block) {
        block = g_dec_block;
        g_dec_reserved = 0;
    } else {
        block = port_mem_alloc_large(PORT_MEM_DECODER, HOST_DEC_BYTES);
        if (block) g_dec_block = block;
    }
    if (!block) {
        video_unlock();
        port_video_release_reserved();
        pf_strlcpy(g_host_video_err, "out of memory for the decoder block",
                   sizeof(g_host_video_err));
        return PF_E_MEM;
    }
    memset(&g_host_video, 0, sizeof(g_host_video));
    g_host_video.active = 1;
    g_host_video.stream = stream;
    g_host_video.src_w = stream->width > 0 ? stream->width : 480;
    g_host_video.src_h = stream->height > 0 ? stream->height : 272;
    g_host_video.seek_ms = seek_ms > 0 ? seek_ms : 0;
    g_host_video.position_ms = (uint32_t)g_host_video.seek_ms;
    g_host_video.last_wall_ms = host_video_now();
    g_host_video_err[0] = 0;
    video_unlock();
    pf_logf("video: host stream %dx%d, %u bytes window, seek %d ms",
            g_host_video.src_w, g_host_video.src_h, (unsigned)len, seek_ms);
    return PF_OK;
}

const void *port_video_frame(int *src_w, int *src_h)
{
    if (src_w) *src_w = 0;
    if (src_h) *src_h = 0;
    return NULL;
}

void port_video_draw(int x, int y, int w, int h)
{
    (void)x; (void)y; (void)w; (void)h;
}

void port_video_pause(int paused)
{
    video_lock();
    if (g_host_video.active) {
        host_video_tick();
        g_host_video.paused = paused ? 1 : 0;
        g_host_video.last_wall_ms = host_video_now();
    }
    video_unlock();
}

int port_video_position_ms(void)
{
    int pos;
    video_lock();
    host_video_tick();
    pos = g_host_video.active ? (int)g_host_video.position_ms : 0;
    video_unlock();
    return pos;
}

int port_video_frames(void)
{
    int frames;
    video_lock();
    host_video_tick();
    frames = g_host_video.active ? g_host_video.frames : 0;
    video_unlock();
    return frames;
}

int port_video_finished(void)
{
    int finished;
    video_lock();
    host_video_tick();
    finished = g_host_video.active ? g_host_video.finished : 0;
    video_unlock();
    return finished;
}

int port_video_failed(void)
{
    int failed;
    video_lock();
    host_video_tick();
    failed = g_host_video.active ? g_host_video.failed : 0;
    video_unlock();
    return failed;
}

const char *port_video_error(void)
{
    const char *err;
    video_lock();
    err = g_host_video.active ? g_host_video.err : g_host_video_err;
    video_unlock();
    return err;
}

void port_video_close(void)
{
    host_close_active();
    port_video_release_reserved();
}

/* ----------------------------------------------------------- deferred ports */
static unsigned g_audio_calls, g_decode_calls;

int port_audio_open(int rate, int channels)
{
    (void)rate; (void)channels;
    g_audio_calls++;
    return PF_E_UNSUPPORTED;
}

void port_audio_close(void) {}
int port_decode_open(int width, int height)
{
    (void)width; (void)height;
    g_decode_calls++;
    return PF_E_UNSUPPORTED;
}

void port_decode_close(void) {}
unsigned port_audio_calls(void) { return g_audio_calls; }
unsigned port_decode_calls(void) { return g_decode_calls; }

void port_audio_set_boost_db(int db) { (void)db; }

/* ------------------------------------------------ simulated system volume */
/* Off by default: the tests and the plain simulator have no hardware volume.
 * The screenshot script enables it, and `vol up|down` in a script behaves like
 * the PSP's own volume keys. */
static int g_volume = -1;
static int g_volume_mute;

void host_volume_enable(int value)
{
    if (value < 0) g_volume = -1;
    else g_volume = value > 30 ? 30 : value;
}

void host_volume_mute(int on) { g_volume_mute = on ? 1 : 0; }

void host_volume_press(int delta)
{
    if (g_volume < 0) return;
    g_volume += delta;
    if (g_volume < 0) g_volume = 0;
    if (g_volume > 30) g_volume = 30;
}

int port_volume_get(void) { return g_volume; }

int port_volume_get_mute(void)
{
    return g_volume < 0 ? -1 : g_volume_mute;
}

int port_volume_set(int value)
{
    if (g_volume < 0 || value < 0 || value > 30) return -1;
    g_volume = value;
    return 0;
}

/* ------------------------------------------------------- audio-only player */
static const uint8_t *g_audio_data;
static int g_audio_active;
static int g_audio_paused;
static int g_audio_failed;
static int g_audio_pos_ms;
static uint32_t g_audio_tick;
static int g_audio_duration_ms = 1;
static int g_audio_hint_ms;
static char g_audio_err[96];

static void audio_tick(void)
{
    uint32_t now;
    int elapsed;
    if (!g_audio_active || g_audio_paused) return;
    now = port_now_ms();
    elapsed = (int)(now - g_audio_tick);
    if (elapsed <= 0) return;
    g_audio_tick = now;
    g_audio_pos_ms += elapsed;
    if (g_audio_pos_ms >= g_audio_duration_ms) {
        g_audio_pos_ms = g_audio_duration_ms;
        g_audio_active = 0;
    }
}

void port_audio_set_duration_hint(int ms)
{
    g_audio_hint_ms = ms > 0 ? ms : 0;
}

PfResult port_audio_play_file(const void *data, size_t len, int start_ms)
{
    if (!data || len == 0) return PF_E_ARG;
    g_audio_data = (const uint8_t *)data;
    g_audio_active = 1;
    g_audio_paused = 0;
    g_audio_failed = 0;
    /* 128 kbps stereo is the transcode target; the real PSP asks sceMp3. */
    if (g_audio_hint_ms > 0)
        g_audio_duration_ms = g_audio_hint_ms;
    else
        g_audio_duration_ms = (int)((uint64_t)len * 1000u / 16000u);
    if (g_audio_duration_ms < 1) g_audio_duration_ms = 1;
    g_audio_pos_ms = start_ms > 0 ? start_ms : 0;
    if (g_audio_pos_ms >= g_audio_duration_ms) g_audio_pos_ms = 0;
    g_audio_tick = port_now_ms();
    g_audio_err[0] = 0;
    return PF_OK;
}

void port_audio_stop(void)
{
    g_audio_active = 0;
    g_audio_data = NULL;
    g_audio_pos_ms = 0;
}

void port_audio_pause(int paused)
{
    audio_tick();
    g_audio_paused = paused ? 1 : 0;
    g_audio_tick = port_now_ms();
}

void port_audio_seek(int ms)
{
    if (ms < 0) ms = 0;
    if (ms > g_audio_duration_ms) ms = g_audio_duration_ms;
    g_audio_pos_ms = ms;
    g_audio_tick = port_now_ms();
}

int port_audio_position_ms(void)
{
    audio_tick();
    return g_audio_pos_ms;
}

int port_audio_finished(void)
{
    audio_tick();
    return !g_audio_active && g_audio_data != NULL && g_audio_pos_ms >= g_audio_duration_ms;
}

int port_audio_failed(void) { return g_audio_failed; }
int port_audio_playing(void) { audio_tick(); return g_audio_active; }
const char *port_audio_error(void) { return g_audio_err; }

/* --------------------------------------------------------------------- osk */
static int g_osk_pending;
static char g_osk_value[256];

PfResult port_osk_open(const PortOskDesc *desc)
{
    const char *env = getenv("AGLANTHA_OSK_TEXT");
    (void)desc;
    if (!env) return PF_E_UNSUPPORTED;
    pf_strlcpy(g_osk_value, env, sizeof(g_osk_value));
    g_osk_pending = 1;
    return PF_OK;
}

int port_osk_poll(char *out, size_t cap)
{
    if (!g_osk_pending) return PF_E_UNSUPPORTED;
    g_osk_pending = 0;
    pf_strlcpy(out, g_osk_value, cap);
    return 1;
}

void port_memory_info(uint32_t *free_bytes, uint32_t *max_block)
{
    if (free_bytes) *free_bytes = 16u * 1024u * 1024u;
    if (max_block) *max_block = 8u * 1024u * 1024u;
}

const char *port_platform_name(void) { return "host"; }

void port_nickname(char *buf, size_t cap) { pf_strlcpy(buf, "Desk PSP", cap); }

int port_hw_id(uint8_t *out, size_t cap)
{
    /* The host has no console identity; tests set AGLANTHA_HW_ID to act as a
     * different device.  A fixed default keeps the simulator deterministic. */
    const char *id = getenv("AGLANTHA_HW_ID");
    size_t n;
    if (!out || cap == 0) return 0;
    if (!id || !*id) id = "aglantha-host-device-0";
    n = strlen(id);
    if (n > cap) n = cap;
    memcpy(out, id, n);
    return (int)n;
}

int port_battery(int *pct, int *charging)
{
    const char *env = getenv("AGLANTHA_BATTERY");
    int p = env && *env ? atoi(env) : 100;
    if (!pct || !charging) return 0;
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    *pct = p;
    *charging = getenv("AGLANTHA_CHARGING") != NULL;
    return 1;
}

int port_debug_capture(const char *path)
{
    return host_gfx_capture_ppm(path);
}
