/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded string builder and small path/line helpers.
 *
 * The builder functions return PF_OK (0) on success and PF_E_MEM (-3) when the
 * append did not fit.  Once overflowed the builder keeps accepting calls but
 * always reports PF_E_MEM; the buffer stays NUL-terminated whenever cap > 0. */
#ifndef PF_STR_H
#define PF_STR_H

#include <stddef.h>

typedef struct PfStr {
    char  *buf;
    size_t cap;
    size_t len;
    int    overflow;
} PfStr;

void pf_str_init(PfStr *s, char *buf, size_t cap);
int  pf_str_put(PfStr *s, const char *text);
int  pf_str_putc(PfStr *s, char c);
#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
int  pf_str_printf(PfStr *s, const char *fmt, ...);
int  pf_str_bytes(PfStr *s, const void *data, size_t n);

/* Joins path components with a single '/', skipping empty parts.  The result
 * is always NUL-terminated when cap > 0 and is truncated to fit.  Returns the
 * resulting length (without the NUL), like pf_strlcpy. */
size_t pf_path_join(char *dst, size_t cap, const char *a, const char *b);
size_t pf_path_join3(char *dst, size_t cap, const char *a, const char *b,
                     const char *c);

/* Pointer to the text after the last '/', or the whole path when there is no
 * slash.  Returns "" for NULL.  Trailing slashes are not trimmed. */
const char *pf_path_basename(const char *path);

/* Reads one line from *cursor, trimming the trailing CR/LF run.  The line is
 * always NUL-terminated when cap > 0 and is truncated to fit.  Returns 1 when
 * a line was read and 0 at end of text. */
int pf_line_next(const char **cursor, char *line, size_t cap);

#endif
