/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/utf8.h"
#include "base/base.h"

/* Windows-1251 bytes 0x80..0xFF.  Kept in sync with the private table in
 * jelly/subtitle.c; that file still owns the encoding-detection path. */
static const uint16_t cp1251_hi[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x0098, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
    0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
    0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
    0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427,
    0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437,
    0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
    0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
    0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F
};

int pf_utf8_encode(char *out, uint32_t cp)
{
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

int pf_utf8_next(const char *s, size_t n, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    uint32_t v, min;
    int need, i;
    if (!s || n == 0) return 0;
    if (p[0] < 0x80u) {
        if (cp) *cp = p[0];
        return 1;
    }
    if ((p[0] & 0xE0u) == 0xC0u) {
        need = 1;
        v = p[0] & 0x1Fu;
        min = 0x80u;
    } else if ((p[0] & 0xF0u) == 0xE0u) {
        need = 2;
        v = p[0] & 0x0Fu;
        min = 0x800u;
    } else if ((p[0] & 0xF8u) == 0xF0u) {
        need = 3;
        v = p[0] & 0x07u;
        min = 0x10000u;
    } else {
        return 0;
    }
    if ((size_t)need >= n) return 0;
    for (i = 1; i <= need; i++) {
        if ((p[i] & 0xC0u) != 0x80u) return 0;
        v = (v << 6) | (uint32_t)(p[i] & 0x3Fu);
    }
    if (v < min || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) return 0;
    if (cp) *cp = v;
    return need + 1;
}

int pf_utf8_valid(const char *s, size_t n)
{
    size_t i = 0;
    if (!s) return n == 0;
    while (i < n) {
        int used = pf_utf8_next(s + i, n - i, NULL);
        if (used <= 0) return 0;
        i += (size_t)used;
    }
    return 1;
}

/* Moved verbatim from port/psp_port.c so the OSK conversion can be tested on
 * the host.  The deliberate limitations (no 3/4-byte sequences, no surrogate
 * pairing) are part of the PSP dialog's observable behaviour. */
size_t pf_utf8_to_utf16(const char *src, uint16_t *out, size_t cap)
{
    size_t n = 0;
    while (src && *src && n + 1 < cap) {
        unsigned char c = (unsigned char)*src++;
        if (c < 0x80) out[n++] = c;
        else if ((c & 0xE0) == 0xC0 && *src) {
            unsigned cp = (unsigned)(((c & 0x1F) << 6) |
                                     ((unsigned char)*src++ & 0x3F));
            out[n++] = cp < 0x10000 ? (uint16_t)cp : (uint16_t)'?';
        } else out[n++] = (uint16_t)'?';
    }
    if (cap) out[n] = 0;
    return n;
}

size_t pf_utf16_to_utf8(const uint16_t *src, size_t n, char *out, size_t cap)
{
    size_t i, o = 0;
    for (i = 0; src && i < n && src[i]; i++) {
        unsigned cp = src[i];
        if (o + 4 >= cap) break;
        if (cp < 0x80) out[o++] = (char)cp;
        else if (cp < 0x800) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    if (cap) out[o] = 0;
    return o;
}

int pf_cp1251_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap,
                      size_t *out_len)
{
    size_t i, o = 0;
    if (out_len) *out_len = 0;
    if (!dst && cap) return PF_E_ARG;
    if (cap) dst[0] = 0;
    if (!src) return PF_OK;
    for (i = 0; i < n; i++) {
        uint32_t cp = src[i] >= 0x80u ? cp1251_hi[src[i] - 0x80u] : src[i];
        char tmp[4];
        int used = pf_utf8_encode(tmp, cp);
        if (o + (size_t)used >= cap) {
            if (cap) dst[o < cap ? o : cap - 1] = 0;
            if (out_len) *out_len = o;
            return PF_E_MEM;
        }
        for (int k = 0; k < used; k++) dst[o + (size_t)k] = tmp[k];
        o += (size_t)used;
    }
    if (cap) dst[o] = 0;
    if (out_len) *out_len = o;
    return PF_OK;
}
