/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/json.h"

#include <stdlib.h>

typedef struct {
    const char *p;
    const char *end;
    PfArena    *arena;
    int         depth;
    const char *err;
} Parser;

static void skip_ws(Parser *ps)
{
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ps->p++;
        else break;
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex4(Parser *ps, unsigned *out)
{
    unsigned v = 0;
    int i;
    if (ps->end - ps->p < 4) return 0;
    for (i = 0; i < 4; i++) {
        int h = hexval(ps->p[i]);
        if (h < 0) return 0;
        v = (v << 4) | (unsigned)h;
    }
    ps->p += 4;
    *out = v;
    return 1;
}

static void put_utf8(char *dst, size_t *n, unsigned cp)
{
    if (cp < 0x80) {
        dst[(*n)++] = (char)cp;
    } else if (cp < 0x800) {
        dst[(*n)++] = (char)(0xC0 | (cp >> 6));
        dst[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        dst[(*n)++] = (char)(0xE0 | (cp >> 12));
        dst[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[(*n)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        dst[(*n)++] = (char)(0xF0 | (cp >> 18));
        dst[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        dst[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
}

/* Scans a string and returns an arena-allocated unescaped copy. */
static int parse_string_raw(Parser *ps, char **out, size_t *outlen)
{
    const char *start;
    size_t cap;
    char *dst;
    size_t n = 0;

    if (ps->p >= ps->end || *ps->p != '"') { ps->err = "expected string"; return 0; }
    ps->p++;
    start = ps->p;
    /* Find closing quote and compute a safe upper bound. */
    {
        const char *q = start;
        while (q < ps->end && *q != '"') {
            if (*q == '\\' && q + 1 < ps->end) q++;
            q++;
        }
        if (q >= ps->end) { ps->err = "unterminated string"; return 0; }
        cap = (size_t)(q - start) + 1;
    }
    dst = (char *)pf_arena_alloc(ps->arena, cap + 1);
    if (!dst) { ps->err = "arena full"; return 0; }

    while (ps->p < ps->end && *ps->p != '"') {
        unsigned char c = (unsigned char)*ps->p++;
        if (c == '\\') {
            char e;
            if (ps->p >= ps->end) { ps->err = "bad escape"; return 0; }
            e = *ps->p++;
            switch (e) {
            case '"':  dst[n++] = '"'; break;
            case '\\': dst[n++] = '\\'; break;
            case '/':  dst[n++] = '/'; break;
            case 'b':  dst[n++] = '\b'; break;
            case 'f':  dst[n++] = '\f'; break;
            case 'n':  dst[n++] = '\n'; break;
            case 'r':  dst[n++] = '\r'; break;
            case 't':  dst[n++] = '\t'; break;
            case 'u': {
                unsigned cp;
                if (!parse_hex4(ps, &cp)) { ps->err = "bad \\u"; return 0; }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned lo;
                    if (ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u') {
                        ps->p += 2;
                        if (!parse_hex4(ps, &lo) || lo < 0xDC00 || lo > 0xDFFF) {
                            ps->err = "bad surrogate";
                            return 0;
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        cp = '?';
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = '?';
                }
                if (n + 4 >= cap) { ps->err = "string too long"; return 0; }
                put_utf8(dst, &n, cp);
                break;
            }
            default:
                ps->err = "bad escape";
                return 0;
            }
        } else {
            if (c < 0x20) { ps->err = "control in string"; return 0; }
            dst[n++] = (char)c;
        }
        if (n >= cap) { ps->err = "string too long"; return 0; }
    }
    if (ps->p >= ps->end) { ps->err = "unterminated string"; return 0; }
    ps->p++; /* closing quote */
    dst[n] = 0;
    *out = dst;
    if (outlen) *outlen = n;
    return 1;
}

static PfJson *parse_value(Parser *ps);

static PfJson *new_node(Parser *ps, PfJsonType type)
{
    PfJson *n = (PfJson *)pf_arena_alloc(ps->arena, sizeof(PfJson));
    if (!n) { ps->err = "arena full"; return NULL; }
    n->type = type;
    return n;
}

static int parse_number(Parser *ps, PfJson *node)
{
    const char *start = ps->p;
    char tmp[64];
    size_t n = 0;
    char *endp = NULL;
    double d;
    if (ps->p < ps->end && (*ps->p == '-' || *ps->p == '+')) ps->p++;
    while (ps->p < ps->end) {
        char c = *ps->p;
        if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' ||
            c == '+' || c == '-') {
            if (n + 1 < sizeof(tmp)) tmp[n++] = c;
            ps->p++;
        } else {
            break;
        }
    }
    if (ps->p == start) { ps->err = "bad number"; return 0; }
    tmp[n] = 0;
    d = strtod(tmp, &endp);
    if (!endp || *endp) { ps->err = "bad number"; return 0; }
    node->v.number = d;
    return 1;
}

static PfJson *parse_array(Parser *ps)
{
    PfJson *node = new_node(ps, PF_JSON_ARRAY);
    if (!node) return NULL;
    ps->p++; /* [ */
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') { ps->p++; return node; }
    for (;;) {
        PfJson *item = parse_value(ps);
        if (!item) return NULL;
        if (node->v.kids.last) node->v.kids.last->next = item;
        else node->v.kids.first = item;
        node->v.kids.last = item;
        skip_ws(ps);
        if (ps->p >= ps->end) { ps->err = "unterminated array"; return NULL; }
        if (*ps->p == ',') { ps->p++; skip_ws(ps); continue; }
        if (*ps->p == ']') { ps->p++; return node; }
        ps->err = "expected , or ]";
        return NULL;
    }
}

static PfJson *parse_object(Parser *ps)
{
    PfJson *node = new_node(ps, PF_JSON_OBJECT);
    if (!node) return NULL;
    ps->p++; /* { */
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') { ps->p++; return node; }
    for (;;) {
        char *key = NULL;
        size_t keylen = 0;
        PfJson *item;
        skip_ws(ps);
        if (!parse_string_raw(ps, &key, &keylen)) return NULL;
        (void)keylen;
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') { ps->err = "expected :"; return NULL; }
        ps->p++;
        item = parse_value(ps);
        if (!item) return NULL;
        item->key = key;
        if (node->v.kids.last) node->v.kids.last->next = item;
        else node->v.kids.first = item;
        node->v.kids.last = item;
        skip_ws(ps);
        if (ps->p >= ps->end) { ps->err = "unterminated object"; return NULL; }
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == '}') { ps->p++; return node; }
        ps->err = "expected , or }";
        return NULL;
    }
}

static PfJson *parse_value(Parser *ps)
{
    PfJson *node;
    skip_ws(ps);
    if (ps->p >= ps->end) { ps->err = "unexpected end"; return NULL; }
    if (++ps->depth > 40) { ps->err = "too deep"; return NULL; }
    switch (*ps->p) {
    case '{': node = parse_object(ps); break;
    case '[': node = parse_array(ps); break;
    case '"': {
        char *s = NULL;
        size_t n = 0;
        if (!parse_string_raw(ps, &s, &n)) return NULL;
        node = new_node(ps, PF_JSON_STRING);
        if (!node) return NULL;
        node->v.string.ptr = s;
        node->v.string.len = n;
        break;
    }
    case 't':
        if (ps->end - ps->p >= 4 && !memcmp(ps->p, "true", 4)) {
            ps->p += 4;
            node = new_node(ps, PF_JSON_BOOL);
            if (node) node->v.boolean = 1;
        } else { ps->err = "bad literal"; return NULL; }
        break;
    case 'f':
        if (ps->end - ps->p >= 5 && !memcmp(ps->p, "false", 5)) {
            ps->p += 5;
            node = new_node(ps, PF_JSON_BOOL);
            if (node) node->v.boolean = 0;
        } else { ps->err = "bad literal"; return NULL; }
        break;
    case 'n':
        if (ps->end - ps->p >= 4 && !memcmp(ps->p, "null", 4)) {
            ps->p += 4;
            node = new_node(ps, PF_JSON_NULL);
        } else { ps->err = "bad literal"; return NULL; }
        break;
    default:
        node = new_node(ps, PF_JSON_NUMBER);
        if (node && !parse_number(ps, node)) return NULL;
        break;
    }
    ps->depth--;
    return node;
}

PfResult pf_json_parse(const char *text, size_t len, PfArena *arena, PfJson **out)
{
    Parser ps;
    PfJson *root;
    if (!text || !arena || !out) return PF_E_ARG;
    *out = NULL;
    ps.p = text;
    ps.end = text + len;
    ps.arena = arena;
    ps.depth = 0;
    ps.err = NULL;
    root = parse_value(&ps);
    if (!root) return arena->failed ? PF_E_MEM : PF_E_PARSE;
    skip_ws(&ps);
    if (ps.p != ps.end) return PF_E_PARSE;
    *out = root;
    return PF_OK;
}

PfJson *pf_json_get(const PfJson *obj, const char *key)
{
    PfJson *it;
    if (!obj || obj->type != PF_JSON_OBJECT || !key) return NULL;
    for (it = obj->v.kids.first; it; it = it->next) {
        if (it->key && !strcmp(it->key, key)) return it;
    }
    return NULL;
}

PfJson *pf_json_at(const PfJson *arr, int index)
{
    PfJson *it;
    int i = 0;
    if (!arr || (arr->type != PF_JSON_ARRAY && arr->type != PF_JSON_OBJECT) || index < 0)
        return NULL;
    for (it = arr->v.kids.first; it; it = it->next, i++)
        if (i == index) return it;
    return NULL;
}

int pf_json_count(const PfJson *v)
{
    PfJson *it;
    int n = 0;
    if (!v || (v->type != PF_JSON_ARRAY && v->type != PF_JSON_OBJECT)) return 0;
    for (it = v->v.kids.first; it; it = it->next) n++;
    return n;
}

const char *pf_json_str(const PfJson *v, const char *def)
{
    if (!v) return def;
    if (v->type == PF_JSON_STRING) return v->v.string.ptr;
    return def;
}

long long pf_json_int(const PfJson *v, long long def)
{
    if (!v) return def;
    if (v->type == PF_JSON_NUMBER) return (long long)v->v.number;
    if (v->type == PF_JSON_BOOL) return v->v.boolean;
    if (v->type == PF_JSON_STRING) return pf_parse_ll(v->v.string.ptr, def);
    return def;
}

double pf_json_double(const PfJson *v, double def)
{
    if (!v) return def;
    if (v->type == PF_JSON_NUMBER) return v->v.number;
    if (v->type == PF_JSON_STRING) return strtod(v->v.string.ptr, NULL);
    return def;
}

int pf_json_bool(const PfJson *v, int def)
{
    if (!v) return def;
    if (v->type == PF_JSON_BOOL) return v->v.boolean;
    if (v->type == PF_JSON_NUMBER) return v->v.number != 0.0;
    if (v->type == PF_JSON_STRING)
        return !strcmp(v->v.string.ptr, "true") || !strcmp(v->v.string.ptr, "1");
    return def;
}
