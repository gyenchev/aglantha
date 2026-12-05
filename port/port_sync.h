/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Kernel threads, mutexes and semaphores. */
#ifndef PORT_SYNC_H
#define PORT_SYNC_H

#include "base/base.h"

typedef struct PortMutex PortMutex;
typedef struct PortSema  PortSema;
typedef struct PortThread PortThread;

PfResult port_mutex_init(PortMutex **out);
void     port_mutex_destroy(PortMutex *m);
void     port_mutex_lock(PortMutex *m);
void     port_mutex_unlock(PortMutex *m);

PfResult port_sema_init(PortSema **out, int initial);
void     port_sema_destroy(PortSema *s);
void     port_sema_post(PortSema *s);
/* returns PF_OK when acquired, PF_E_TIMEOUT when the wait expired */
PfResult port_sema_wait(PortSema *s, int timeout_ms);

typedef void (*PortThreadFn)(void *arg);
PfResult port_thread_start(PortThread **out, const char *name, PortThreadFn fn,
                           void *arg, int stack_kb);
/* Bounded join; returns PF_E_TIMEOUT if the thread did not finish. */
PfResult port_thread_join(PortThread *t, int timeout_ms);
void     port_thread_destroy(PortThread *t);
unsigned port_thread_count(void);
/* True when the calling thread is the one identified by t.  Used to keep the
 * playback feed hook on its own network lane. */
int      port_thread_is_self(const PortThread *t);

#endif
