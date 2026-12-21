/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal PSP user-partition memory manager.  Not part of the seam. */
#ifndef PORT_PSP_MEM_H
#define PORT_PSP_MEM_H

#include "base/base.h"
#include "port/port_sys.h"

/* All large partition blocks are named by owner and bounded by kind. */
void *psp_mem_alloc(PortMemKind kind, size_t bytes);
/* The Media Engine decoder block needs a 4 MB boundary. */
void *psp_mem_alloc_decoder(size_t bytes);
void  psp_mem_free(void *ptr);

#endif
