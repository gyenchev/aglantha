/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/prefs.h"
#include "port/port.h"

void pf_prefs_clear(PfPrefs *p)
{
    memset(p, 0, sizeof(*p));
}

const char *pf_prefs_get(const PfPrefs *p, const char *key, const char *def)
{
    int i;
    if (!p || !key) return def;
    for (i = 0; i < p->count; i++)
        if (!strcmp(p->entries[i].key, key)) return p->entries[i].value;
    return def;
}

int pf_prefs_get_int(const PfPrefs *p, const char *key, int def)
{
    const char *v = pf_prefs_get(p, key, NULL);
    return v ? pf_parse_int(v, def) : def;
}

int pf_prefs_set(PfPrefs *p, const char *key, const char *value)
{
    int i;
    if (!p || !key || !value) return PF_E_ARG;
    if (strlen(key) >= PF_PREF_KEY_MAX) return PF_E_ARG;
    for (i = 0; i < p->count; i++) {
        if (!strcmp(p->entries[i].key, key)) {
            if (strcmp(p->entries[i].value, value)) {
                pf_strlcpy(p->entries[i].value, value, sizeof(p->entries[i].value));
                p->dirty = 1;
            }
            return PF_OK;
        }
    }
    if (p->count >= PF_PREFS_MAX) return PF_E_MEM;
    pf_strlcpy(p->entries[p->count].key, key, sizeof(p->entries[0].key));
    pf_strlcpy(p->entries[p->count].value, value, sizeof(p->entries[0].value));
    p->count++;
    p->dirty = 1;
    return PF_OK;
}

int pf_prefs_set_int(PfPrefs *p, const char *key, int value)
{
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%d", value);
    return pf_prefs_set(p, key, tmp);
}

int pf_prefs_erase(PfPrefs *p, const char *key)
{
    int i;
    if (!p || !key) return PF_E_ARG;
    for (i = 0; i < p->count; i++) {
        if (!strcmp(p->entries[i].key, key)) {
            int j;
            for (j = i; j + 1 < p->count; j++) p->entries[j] = p->entries[j + 1];
            p->count--;
            memset(&p->entries[p->count], 0, sizeof(p->entries[0]));
            p->dirty = 1;
            return PF_OK;
        }
    }
    return PF_E_NOTFOUND;
}

void pf_prefs_parse(PfPrefs *p, const char *text, size_t len)
{
    const char *cursor = text;
    char line[PF_PREF_KEY_MAX + PF_PREF_VAL_MAX + 8];
    if (!p || !text) return;
    while (cursor && (size_t)(cursor - text) < len) {
        const char *raw = cursor;
        size_t n;
        char *s, *eq;
        if (!pf_line_next(&cursor, line, sizeof(line))) break;
        n = strlen(line);
        /* A line that did not fit the buffer is skipped whole, like the old
         * parser did, instead of being read as a truncated value. */
        if (n + 1 == sizeof(line) && raw[n] && raw[n] != '\r' && raw[n] != '\n')
            continue;
        s = pf_trim(line);
        if (!*s || *s == '#' || *s == ';') continue;
        eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        {
            char key[PF_PREF_KEY_MAX];
            char *val = pf_trim(eq + 1);
            size_t vlen;
            pf_strlcpy(key, pf_trim(s), sizeof(key));
            vlen = strlen(val);
            if (vlen >= 2 &&
                ((val[0] == '"' && val[vlen - 1] == '"') ||
                 (val[0] == '\'' && val[vlen - 1] == '\''))) {
                val[vlen - 1] = 0;
                val++;
            }
            pf_prefs_set(p, key, val);
        }
    }
}

PfResult pf_prefs_load(PfPrefs *p, const char *path)
{
    static char buf[16384];
    size_t len = 0;
    int r;
    if (!p || !path) return PF_E_ARG;
    memset(buf, 0, sizeof(buf));
    r = port_fs_read_file(path, buf, sizeof(buf) - 1, &len);
    if (r != PF_OK) return (PfResult)r;
    buf[len] = 0;
    pf_prefs_parse(p, buf, len);
    p->dirty = 0;
    return PF_OK;
}

PfResult pf_prefs_save(const PfPrefs *p, const char *path)
{
    static char buf[20000];
    PfStr s;
    int i;
    if (!p || !path) return PF_E_ARG;
    pf_str_init(&s, buf, sizeof(buf));
    pf_str_put(&s, "# Aglantha preferences\n");
    for (i = 0; i < p->count && !s.overflow; i++) {
        /* Values are single-line; newlines would break the format. */
        char clean[PF_PREF_VAL_MAX];
        pf_strlcpy(clean, p->entries[i].value, sizeof(clean));
        pf_sanitize(clean);
        pf_str_printf(&s, "%s=%s\n", p->entries[i].key, clean);
    }
    /* Never write a partial file: the caller keeps the old one. */
    if (s.overflow) return PF_E_MEM;
    return port_fs_write_file_atomic(path, buf, s.len) == 0 ? PF_OK : PF_E_IO;
}

int pf_prefs_changed(const PfPrefs *p) { return p ? p->dirty : 0; }
