/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TLS 1.2 over the plain socket / WireGuard transport.
 *
 * mbedTLS is used instead of the firmware's sceSsl: sceSsl stops at an older
 * TLS profile and cannot negotiate with GitHub's modern ECDHE suites.  The
 * trust anchors are a small curated set (see tls_roots.inc), not a full
 * Mozilla store.
 *
 * Certificate expiry is ignored only when the console clock is clearly unset
 * (a PSP without a configured date reports 2000-01-01).  Hostname and chain
 * verification always run.  The update path relies on this TLS link plus the
 * asset size and PBP magic; it has no signed manifest yet.
 */
#include "io/tls.h"
#include "io/net.h"
#include "port/port.h"
#include "base/mem.h"

#ifdef PF_HOST_BUILD
/* The host build and simulator deliberately do not carry mbedTLS: the host
 * tests and fake server use HTTP, and distro mbedTLS versions moved away from
 * the 2.28 API.  The real TLS client is compiled into the PSP EBOOT only. */
static PortMutex *g_tls_lock;

void pf_tls_lock_init(void)
{
    if (!g_tls_lock) port_mutex_init(&g_tls_lock);
}

void pf_tls_lock_shutdown(void)
{
    if (g_tls_lock) {
        port_mutex_destroy(g_tls_lock);
        g_tls_lock = NULL;
    }
}

static PfResult pf_tls_open_unlocked(int fd, const char *host,
                                     uint32_t timeout_ms, PfTls **out,
                                     char *err, size_t errcap)
{
    (void)fd;
    (void)host;
    (void)timeout_ms;
    if (out) *out = NULL;
    if (err && errcap)
        snprintf(err, errcap, "HTTPS is only available on the PSP");
    return PF_E_UNSUPPORTED;
}

PfResult pf_tls_open(int fd, const char *host, uint32_t timeout_ms, PfTls **out,
                     char *err, size_t errcap)
{
    PfResult r;
    if (g_tls_lock) port_mutex_lock(g_tls_lock);
    r = pf_tls_open_unlocked(fd, host, timeout_ms, out, err, errcap);
    if (g_tls_lock) port_mutex_unlock(g_tls_lock);
    return r;
}

int pf_tls_send(PfTls *t, const void *buf, size_t len)
{
    (void)t;
    (void)buf;
    (void)len;
    return PF_E_UNSUPPORTED;
}

int pf_tls_recv(PfTls *t, void *buf, size_t len)
{
    (void)t;
    (void)buf;
    (void)len;
    return PF_E_UNSUPPORTED;
}

void pf_tls_close(PfTls *t) { (void)t; }

#else

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <time.h>

#include "io/tls_roots.inc"

#define TLS_IO_TIMEOUT_MS 15000

struct PfTls {
    mbedtls_ssl_context ssl;
    int                 fd;
    uint32_t            timeout_ms;
};

static mbedtls_ssl_config      g_conf;
static mbedtls_x509_crt        g_roots;
static mbedtls_ctr_drbg_context g_drbg;
static int                     g_state;   /* 0 new, 1 ready, -1 failed */
static PortMutex              *g_tls_lock;

void pf_tls_lock_init(void)
{
    if (!g_tls_lock) port_mutex_init(&g_tls_lock);
}

void pf_tls_lock_shutdown(void)
{
    if (g_tls_lock) {
        port_mutex_destroy(g_tls_lock);
        g_tls_lock = NULL;
    }
}

static void tls_error(char *err, size_t errcap, const char *what, int rc)
{
    char name[96];
    if (!err || errcap == 0) return;
    mbedtls_strerror(rc, name, sizeof(name));
    snprintf(err, errcap, "%s: %s", what, name[0] ? name : "TLS error");
}

/* mbedTLS needs a seed for its CTR-DRBG.  A PSP has no user-accessible
 * CSPRNG; mix the clock, the stack address and the port's entropy helper.
 * This is the same practical limit the rest of the client documents. */
static int tls_entropy(void *ctx, unsigned char *out, size_t len)
{
    uint64_t wall = port_wall_seconds();
    uint32_t now = port_now_us();
    uintptr_t addr = (uintptr_t)&wall;
    size_t i;
    (void)ctx;
    for (i = 0; i < len; i++) {
        uint32_t mix = (uint32_t)wall ^ (uint32_t)(wall >> 32) ^ now ^
                       (uint32_t)addr ^ (uint32_t)i;
        mix = mix * 1664525u + 1013904223u;
        mix ^= port_now_us() >> (i & 15);
        mix ^= port_random();
        out[i] = (uint8_t)(mix >> 16);
    }
    return 0;
}

/* mbedTLS's built-in date check calls libc time(), which on the PSP is not
 * the RTC the rest of the client reads: a correctly set console still saw
 * "certificate validity starts in the future" because libc reported 1970.
 * Clear mbedTLS's date flags and re-check them against port_wall_seconds().
 * Chain and hostname checks are untouched.  When the RTC is clearly unset,
 * only the calendar flags are dropped. */
static int x509_time_cmp(const mbedtls_x509_time *a, const mbedtls_x509_time *b)
{
    if (a->year != b->year) return a->year < b->year ? -1 : 1;
    if (a->mon != b->mon) return a->mon < b->mon ? -1 : 1;
    if (a->day != b->day) return a->day < b->day ? -1 : 1;
    if (a->hour != b->hour) return a->hour < b->hour ? -1 : 1;
    if (a->min != b->min) return a->min < b->min ? -1 : 1;
    if (a->sec != b->sec) return a->sec < b->sec ? -1 : 1;
    return 0;
}

static void tls_now(mbedtls_x509_time *out)
{
    time_t t = (time_t)port_wall_seconds();
    struct tm tm;
    memset(out, 0, sizeof(*out));
    if (gmtime_r(&t, &tm) != NULL) {
        out->year = tm.tm_year + 1900;
        out->mon = tm.tm_mon + 1;
        out->day = tm.tm_mday;
        out->hour = tm.tm_hour;
        out->min = tm.tm_min;
        out->sec = tm.tm_sec;
    }
}

static int tls_check_time(void *data, mbedtls_x509_crt *crt, int depth,
                          uint32_t *flags)
{
    (void)data;
    (void)depth;
    if (!flags) return 0;
    *flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED |
                          MBEDTLS_X509_BADCERT_FUTURE);
    if (crt && port_wall_seconds() >= 1700000000ULL) {
        mbedtls_x509_time now;
        tls_now(&now);
        if (x509_time_cmp(&crt->valid_from, &now) > 0)
            *flags |= MBEDTLS_X509_BADCERT_FUTURE;
        if (x509_time_cmp(&crt->valid_to, &now) < 0)
            *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
    }
    return 0;
}

static int tls_init(char *err, size_t errcap)
{
    int rc;
    int parsed;
    size_t i;

    if (g_state > 0) return 1;
    if (g_state < 0) {
        snprintf(err, errcap, "TLS is unavailable on this console");
        return 0;
    }

    mbedtls_x509_crt_init(&g_roots);
    for (i = 0; i < PF_TLS_ROOTS_COUNT; i++) {
        parsed = mbedtls_x509_crt_parse(
            &g_roots, (const unsigned char *)PF_TLS_ROOTS_PEM[i],
            strlen(PF_TLS_ROOTS_PEM[i]) + 1);
        if (parsed < 0) {
            tls_error(err, errcap, "trust anchors", parsed);
            mbedtls_x509_crt_free(&g_roots);
            g_state = -1;
            return 0;
        }
    }

    mbedtls_ctr_drbg_init(&g_drbg);
    {
        static const char pers[] = "aglantha tls";
        rc = mbedtls_ctr_drbg_seed(&g_drbg, tls_entropy, NULL,
                                   (const unsigned char *)pers,
                                   sizeof(pers) - 1);
    }
    if (rc != 0) {
        tls_error(err, errcap, "random seed", rc);
        mbedtls_ctr_drbg_free(&g_drbg);
        mbedtls_x509_crt_free(&g_roots);
        g_state = -1;
        return 0;
    }

    mbedtls_ssl_config_init(&g_conf);
    rc = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        tls_error(err, errcap, "TLS config", rc);
        mbedtls_ssl_config_free(&g_conf);
        mbedtls_ctr_drbg_free(&g_drbg);
        mbedtls_x509_crt_free(&g_roots);
        g_state = -1;
        return 0;
    }

    mbedtls_ssl_conf_rng(&g_conf, mbedtls_ctr_drbg_random, &g_drbg);
    mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&g_conf, &g_roots, NULL);
    mbedtls_ssl_conf_verify(&g_conf, tls_check_time, NULL);
#if defined(MBEDTLS_VERSION_NUMBER) && MBEDTLS_VERSION_NUMBER >= 0x03000000
    mbedtls_ssl_conf_min_tls_version(&g_conf, MBEDTLS_SSL_VERSION_TLS1_2);
#else
    mbedtls_ssl_conf_min_version(&g_conf, MBEDTLS_SSL_MAJOR_VERSION_3,
                                 MBEDTLS_SSL_MINOR_VERSION_3);
#endif

    g_state = 1;
    return 1;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    PfTls *t = (PfTls *)ctx;
    uint32_t timeout_ms = t->timeout_ms ? t->timeout_ms : TLS_IO_TIMEOUT_MS;
    int n = pf_net_send(t->fd, buf, len, (int)timeout_ms);
    if (n == PF_E_TIMEOUT) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    PfTls *t = (PfTls *)ctx;
    uint32_t timeout_ms = t->timeout_ms ? t->timeout_ms : TLS_IO_TIMEOUT_MS;
    int n = pf_net_recv(t->fd, buf, len, (int)timeout_ms);
    if (n == PF_E_TIMEOUT) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n;
}

static PfResult pf_tls_open_unlocked(int fd, const char *host,
                                     uint32_t timeout_ms, PfTls **out,
                                     char *err, size_t errcap)
{
    PfTls *t;
    int rc;

    if (out) *out = NULL;
    if (err && errcap) err[0] = 0;
    if (fd < 0 || !host || !host[0] || !out) return PF_E_ARG;
    if (!tls_init(err, errcap)) return PF_E_UNSUPPORTED;

    t = (PfTls *)pf_mem_calloc(1, sizeof(*t));
    if (!t) {
        snprintf(err, errcap, "Out of memory for TLS");
        return PF_E_MEM;
    }
    t->fd = fd;
    t->timeout_ms = timeout_ms;
    mbedtls_ssl_init(&t->ssl);

    rc = mbedtls_ssl_setup(&t->ssl, &g_conf);
    if (rc == 0)
        rc = mbedtls_ssl_set_hostname(&t->ssl, host);
    if (rc == 0)
        mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_recv, NULL);
    if (rc != 0) {
        tls_error(err, errcap, "TLS setup", rc);
        mbedtls_ssl_free(&t->ssl);
        pf_mem_free(t);
        return PF_E_NET;
    }

    while ((rc = mbedtls_ssl_handshake(&t->ssl)) != 0) {
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            port_wait_hook();
            continue;
        }
        tls_error(err, errcap, "TLS handshake", rc);
        {
            uint32_t flags = mbedtls_ssl_get_verify_result(&t->ssl);
            if (flags != 0 && err && errcap) {
                char info[160];
                mbedtls_x509_crt_verify_info(info, sizeof(info), "",
                                             flags);
                snprintf(err, errcap, "Certificate: %s", info);
            }
        }
        mbedtls_ssl_free(&t->ssl);
        pf_mem_free(t);
        return PF_E_NET;
    }

    *out = t;
    return PF_OK;
}

PfResult pf_tls_open(int fd, const char *host, uint32_t timeout_ms, PfTls **out,
                     char *err, size_t errcap)
{
    PfResult r;
    if (g_tls_lock) port_mutex_lock(g_tls_lock);
    r = pf_tls_open_unlocked(fd, host, timeout_ms, out, err, errcap);
    if (g_tls_lock) port_mutex_unlock(g_tls_lock);
    return r;
}

int pf_tls_send(PfTls *t, const void *buf, size_t len)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t done = 0;
    if (!t) return PF_E_ARG;
    while (done < len) {
        int n = mbedtls_ssl_write(&t->ssl, p + done, len - done);
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            port_wait_hook();
            continue;
        }
        if (n <= 0) return n;
        done += (size_t)n;
    }
    return (int)done;
}

int pf_tls_recv(PfTls *t, void *buf, size_t len)
{
    if (!t) return PF_E_ARG;
    for (;;) {
        int n = mbedtls_ssl_read(&t->ssl, (unsigned char *)buf, len);
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            port_wait_hook();
            continue;
        }
        if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        return n;
    }
}

void pf_tls_close(PfTls *t)
{
    if (!t) return;
    (void)mbedtls_ssl_close_notify(&t->ssl);
    mbedtls_ssl_free(&t->ssl);
    pf_mem_free(t);
}

#endif /* !PF_HOST_BUILD */
