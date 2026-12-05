/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GitHub release metadata, the pending-update file and the staged EBOOT
 * commit.  The parser and the commit protocol are pure portable code so they
 * can be unit-tested without a network or a Memory Stick. */
#ifndef MODEL_UPDATE_H
#define MODEL_UPDATE_H

#include "base/base.h"

/* The public GitHub releases endpoint.  The host build may override it with
 * AGLANTHA_UPDATE_API so the simulator and tests can point at the fake
 * server. */
#define PF_UPDATE_API_URL \
    "https://api.github.com/repos/gyenchev/aglantha/releases?per_page=10"
#define PF_UPDATE_API_ENV "AGLANTHA_UPDATE_API"

#define PF_UPDATE_MAX_RELEASES 8
#define PF_UPDATE_TAG_MAX 32
#define PF_UPDATE_VERSION_MAX 32
#define PF_UPDATE_NAME_MAX 64
#define PF_UPDATE_DATE_MAX 20
#define PF_UPDATE_NOTES_MAX 4096
#define PF_UPDATE_URL_MAX 300
#define PF_UPDATE_PATH_MAX 320
#define PF_UPDATE_PENDING_MAX 1024

/* One stable release that has an EBOOT.PBP asset. */
typedef struct PfUpdateRelease {
    char          tag[PF_UPDATE_TAG_MAX];       /* displayed as GitHub wrote it */
    char          version[PF_UPDATE_VERSION_MAX]; /* tag without a leading v */
    char          name[PF_UPDATE_NAME_MAX];
    char          date[PF_UPDATE_DATE_MAX];     /* YYYY-MM-DD of published_at */
    char          notes[PF_UPDATE_NOTES_MAX];   /* body, paragraphs kept */
    char          url[PF_UPDATE_URL_MAX];       /* browser_download_url */
    unsigned long size;                         /* asset size in bytes */
    int           package;                      /* 1 = aglantha-psp.zip, 0 = bare EBOOT */
} PfUpdateRelease;

typedef struct PfUpdateList {
    PfUpdateRelease releases[PF_UPDATE_MAX_RELEASES];
    int             count;
} PfUpdateList;

/* Contents of <data>/update.pending.  All paths are absolute on the PSP; the
 * stored values are informational and the commit derives the live paths from
 * its data directory. */
typedef struct PfUpdatePending {
    char          version[PF_UPDATE_VERSION_MAX];
    unsigned long size;
    char          target[PF_UPDATE_PATH_MAX];
    char          staged[PF_UPDATE_PATH_MAX];
    char          tmp[PF_UPDATE_PATH_MAX];
    char          pkg[PF_UPDATE_PATH_MAX];      /* extracted release tree */
    int           package;                      /* 1 = apply pkg files too */
} PfUpdatePending;

enum {
    PF_UPDATE_NOTHING = 0,   /* no pending file, or a stale one was cleaned */
    PF_UPDATE_COMMITTED = 1
};

/* Compares dotted numeric versions ("1.2.3", "v1.10.2", "1.2.3-beta").
 * Returns <0 when a < b, 0 when equal and >0 when a > b.  Missing parts are
 * zero, so "1.2" equals "1.2.0".  Non-numeric tails are ignored. */
int pf_version_compare(const char *a, const char *b);

/* Resolves the API URL: the environment override on the host build, the
 * GitHub URL otherwise. */
const char *pf_update_api_url(void);

/* Parses a GitHub /releases array.  Drafts, prereleases and releases without
 * an EBOOT.PBP asset are skipped.  API order is preserved, so the first entry
 * is the latest stable release.  Notes keep single newlines and one blank line
 * between paragraphs, collapsed whitespace and are truncated. */
PfResult pf_update_parse_releases(const char *json, size_t len,
                                  PfUpdateList *out);

/* A PBP asset starts with 00 50 42 50. */
int pf_pbp_magic_ok(const uint8_t *data, size_t len);

/* Checks a downloaded asset: the magic is required; when `expected` is
 * non-zero the byte count must match exactly. */
int pf_update_asset_ok(const uint8_t *head, size_t head_len,
                       unsigned long actual, unsigned long expected);

/* Formats/parses the pending file:
 *
 *     v1
 *     version=1.5.0
 *     size=1345678
 *     target=ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP
 *     staged=ms0:/PSP/GAME/AGLANTHA/staging/EBOOT.PBP
 *     tmp=ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP.tmp
 *
 * phase=1 is implicit. */
PfResult pf_update_pending_format(const PfUpdatePending *p, char *out,
                                  size_t cap);
PfResult pf_update_pending_parse(const char *text, size_t len,
                                 PfUpdatePending *out);

/* Removes <data>/update.pending, <data>/EBOOT.PBP.tmp and
 * <data>/staging/EBOOT.PBP, then the staging directory.  The .bak copy is
 * deliberately kept for manual recovery. */
void pf_update_clean_staging(const char *data_dir);

/* Applies the non-EBOOT files from the extracted release tree (fonts and any
 * future package files).  Called before the font loader opens the files.  It
 * must never overwrite settings, secrets, cache, logs or the EBOOT itself.
 * Returns PF_OK when applied or when there is nothing to apply, and a negative
 * PfResult when a file could not be copied. */
PfResult pf_update_apply_files(const char *data_dir, char *detail, size_t dcap);

/* Copies one package file through a temporary sibling and replaces the
 * destination.  Shared with the worker, which stages the zip EBOOT. */
PfResult pf_update_copy_file(const char *src, const char *dst, char *detail,
                             size_t dcap);

/* Swaps EBOOT.PBP.tmp into EBOOT.PBP after the staged build has drawn its
 * first frames.  Returns PF_UPDATE_COMMITTED after the swap, PF_UPDATE_NOTHING
 * when there was nothing to do (stale files are cleaned), or a negative
 * PfResult on failure.  On success `version` receives the new version. */
int pf_update_commit_eboot(const char *data_dir, char *version, size_t vcap,
                           char *detail, size_t dcap);

/* Applies the package files and then commits the EBOOT.  Kept as one call for
 * tests and as the documented full sequence. */
int pf_update_commit(const char *data_dir, char *version, size_t vcap,
                     char *detail, size_t dcap);

#endif
