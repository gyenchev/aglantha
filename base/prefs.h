/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded key/value preferences file.  A single text file, written atomically
 * and only when something changed. */
#ifndef PF_PREFS_H
#define PF_PREFS_H

#include "base/base.h"

#define PF_PREFS_MAX 96
#define PF_PREF_KEY_MAX 48
#define PF_PREF_VAL_MAX 320

typedef struct PfPref {
    char key[PF_PREF_KEY_MAX];
    char value[PF_PREF_VAL_MAX];
} PfPref;

typedef struct PfPrefs {
    PfPref entries[PF_PREFS_MAX];
    int    count;
    int    dirty;
} PfPrefs;

void        pf_prefs_clear(PfPrefs *p);
const char *pf_prefs_get(const PfPrefs *p, const char *key, const char *def);
int         pf_prefs_get_int(const PfPrefs *p, const char *key, int def);
int         pf_prefs_set(PfPrefs *p, const char *key, const char *value);
int         pf_prefs_set_int(PfPrefs *p, const char *key, int value);
int         pf_prefs_erase(PfPrefs *p, const char *key);
/* Parses text (used for both settings and jellyfin.txt style files). */
void        pf_prefs_parse(PfPrefs *p, const char *text, size_t len);
PfResult    pf_prefs_load(PfPrefs *p, const char *path);
PfResult    pf_prefs_save(const PfPrefs *p, const char *path);
int         pf_prefs_changed(const PfPrefs *p);

#endif
