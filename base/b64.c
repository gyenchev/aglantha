/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/b64.h"
#include "base/base.h"

#include <limits.h>

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int pf_b64_encode(const uint8_t *in, size_t len, char *out, size_t cap)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i, o = 0;
    if (!in || !out) return PF_E_ARG;
    for (i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        size_t rem = len - i;
        if (rem > 1) v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2) v |= (uint32_t)in[i + 2];
        if (o + 4 >= cap) return PF_E_MEM;
        out[o++] = tbl[(v >> 18) & 63u];
        out[o++] = tbl[(v >> 12) & 63u];
        out[o++] = rem > 1 ? tbl[(v >> 6) & 63u] : '=';
        out[o++] = rem > 2 ? tbl[v & 63u] : '=';
    }
    out[o] = 0;
    return (int)o;
}

int pf_b64_decode(const char *text, uint8_t *out, size_t out_cap)
{
    size_t len = 0;
    uint32_t acc = 0;
    int bits = 0;
    if (!text || !out) return PF_E_ARG;
    /* The result is returned as int, so more than INT_MAX bytes could not be
     * reported anyway; clamping also keeps len from overflowing any math. */
    if (out_cap > (size_t)INT_MAX) out_cap = (size_t)INT_MAX;
    for (; *text && *text != '='; text++) {
        int v;
        char c = *text;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        v = b64val(c);
        if (v < 0) return PF_E_PARSE;
        acc = (acc << 6) | (uint32_t)v;   /* unsigned: no signed-shift UB */
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (len >= out_cap) return PF_E_MEM;
            out[len++] = (uint8_t)((acc >> bits) & 0xFFu);
            acc &= (1u << bits) - 1u;     /* keep only the unemitted bits */
        }
    }
    return (int)len;
}
