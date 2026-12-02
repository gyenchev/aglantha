/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small JSON DOM parser.  All memory comes from a caller-provided arena. */
#ifndef PF_JSON_H
#define PF_JSON_H

#include "base/arena.h"

typedef enum {
    PF_JSON_NULL = 0,
    PF_JSON_BOOL,
    PF_JSON_NUMBER,
    PF_JSON_STRING,
    PF_JSON_ARRAY,
    PF_JSON_OBJECT
} PfJsonType;

typedef struct PfJson PfJson;
struct PfJson {
    PfJsonType type;
    PfJson    *next;
    char      *key;      /* member name for object children, else NULL */
    union {
        int    boolean;
        double number;
        struct { const char *ptr; size_t len; } string;
        struct { PfJson *first, *last; } kids;
    } v;
};

/* Parses exactly one JSON value; trailing whitespace allowed, anything else is
 * a parse error.  The source buffer may be freed after parsing (strings are
 * copied into the arena). */
PfResult pf_json_parse(const char *text, size_t len, PfArena *arena, PfJson **out);

PfJson     *pf_json_get(const PfJson *obj, const char *key);
PfJson     *pf_json_at(const PfJson *arr, int index);
int         pf_json_count(const PfJson *v);
const char *pf_json_str(const PfJson *v, const char *def);
long long   pf_json_int(const PfJson *v, long long def);
long long   pf_json_ll(const PfJson *v, long long def);  /* alias of pf_json_int */
double      pf_json_double(const PfJson *v, double def);
int         pf_json_bool(const PfJson *v, int def);

#endif
