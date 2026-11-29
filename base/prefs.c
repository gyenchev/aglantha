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
    size_t pos = 0;
    char line[PF_PREF_KEY_MAX + PF_PREF_VAL_MAX + 8];
    while (pos < len) {
        size_t start = pos, n;
        char *s, *eq;
        while (pos < len && text[pos] != '\n') pos++;
        n = pos - start;
        if (pos < len) pos++;
        if (n >= sizeof(line)) continue;
        memcpy(line, text + start, n);
        line[n] = 0;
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
    size_t n = 0;
    int i;
    if (!p || !path) return PF_E_ARG;
    n += (size_t)snprintf(buf + n, sizeof(buf) - n, "# Aglantha preferences\n");
    for (i = 0; i < p->count && n < sizeof(buf) - 400; i++) {
        const char *v = p->entries[i].value;
        /* Values are single-line; newlines would break the format. */
        char clean[PF_PREF_VAL_MAX];
        pf_strlcpy(clean, v, sizeof(clean));
        pf_sanitize(clean);
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "%s=%s\n",
                              p->entries[i].key, clean);
    }
    return port_fs_write_file_atomic(path, buf, n) == 0 ? PF_OK : PF_E_IO;
}

int pf_prefs_changed(const PfPrefs *p) { return p ? p->dirty : 0; }
