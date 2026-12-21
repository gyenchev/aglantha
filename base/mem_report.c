/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Format the active large-block list for logs and Diagnostics. */
#include "base/base.h"
#include "port/port_sys.h"

#include <stdio.h>

int port_mem_summary(char *buf, size_t cap)
{
    uint32_t bytes[PORT_MEM_KIND_COUNT];
    PortMemUse uses[PORT_MEM_KIND_COUNT];
    char total_s[24];
    unsigned long long total = 0;
    int n, i, used = 0;
    size_t off;

    if (!buf || cap == 0) return 0;
    for (i = 0; i < PORT_MEM_KIND_COUNT; i++) bytes[i] = 0;
    n = port_mem_blocks(uses, PORT_MEM_KIND_COUNT);
    if (n > PORT_MEM_KIND_COUNT) n = PORT_MEM_KIND_COUNT;
    for (i = 0; i < n; i++) {
        if (uses[i].kind < 0 || uses[i].kind >= PORT_MEM_KIND_COUNT) continue;
        bytes[uses[i].kind] += uses[i].bytes;
    }
    for (i = 0; i < PORT_MEM_KIND_COUNT; i++) total += bytes[i];
    pf_format_size(total_s, sizeof(total_s), total);
    used = snprintf(buf, cap, "large %s", total_s);
    if (used < 0) used = 0;
    if ((size_t)used >= cap) return (int)(cap - 1);
    off = (size_t)used;
    for (i = 0; i < PORT_MEM_KIND_COUNT; i++) {
        char one[24];
        if (!bytes[i]) continue;
        pf_format_size(one, sizeof(one), bytes[i]);
        used = snprintf(buf + off, cap - off, "%s%s %s",
                        total > bytes[i] || off > 0 ? " · " : "",
                        port_mem_kind_name((PortMemKind)i), one);
        if (used < 0) {
            buf[off] = 0;
            break;
        }
        if ((size_t)used >= cap - off) return (int)(cap - 1);
        off += (size_t)used;
    }
    return (int)strlen(buf);
}
