/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TLS 1.2 client for the HTTP transport.
 *
 * The PSP's own sceSsl cannot complete a handshake with GitHub (TLS 1.2
 * with modern ECDHE suites), so this wraps mbedTLS over the same TCP/VPN
 * socket the plain-HTTP client uses.  One connection at a time; the network
 * worker owns all callers.
 */
#ifndef IO_TLS_H
#define IO_TLS_H

#include "base/base.h"

typedef struct PfTls PfTls;

/* Serialises mbedTLS global state (the shared DRBG) across network lanes. */
void pf_tls_lock_init(void);
void pf_tls_lock_shutdown(void);

/* Wraps an already-connected socket.  `host` is used for SNI and certificate
 * hostname verification.  `timeout_ms` bounds each handshake/record I/O; 0
 * keeps the default.  On failure `*out` is untouched and `err` explains why.
 * The caller still owns `fd`. */
PfResult pf_tls_open(int fd, const char *host, uint32_t timeout_ms, PfTls **out,
                     char *err, size_t errcap);

/* Bytes sent/received, or a negative PF_E_* / mbedTLS error. */
int  pf_tls_send(PfTls *t, const void *buf, size_t len);
int  pf_tls_recv(PfTls *t, void *buf, size_t len);

/* Sends close_notify when possible and frees the session; does not close the
 * socket. */
void pf_tls_close(PfTls *t);

#endif
