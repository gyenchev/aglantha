/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Update manifest parsing and safe version comparison.
 *
 * Aglantha has no TLS (ACC-1 was not selected), so GitHub's HTTPS releases API
 * cannot be reached from the PSP.  The update source is instead a plain-HTTP
 * text manifest:
 *
 *     version=1.5.0
 *     url=http://192.168.1.10/aglantha/EBOOT.PBP
 *     size=1345678
 *     notes=Line one.
 *     notes=Line two.
 *
 * The parser is pure and testable; the worker owns the network and file I/O. */
#ifndef MODEL_UPDATE_H
#define MODEL_UPDATE_H

#include "base/base.h"

#define UPDATE_VERSION_MAX 32
#define UPDATE_NOTES_MAX 400
#define UPDATE_URL_MAX 300

typedef struct PfUpdateManifest {
    char          version[UPDATE_VERSION_MAX];
    char          url[UPDATE_URL_MAX];
    char          notes[UPDATE_NOTES_MAX];
    unsigned long size;          /* 0 when the manifest does not say */
} PfUpdateManifest;

/* Compares dotted numeric versions ("1.4.0", "v1.10.2", "1.4.0-beta").
 * Returns <0 when a < b, 0 when equal and >0 when a > b.  Missing parts are
 * zero, so "1.4" equals "1.4.0".  Non-numeric tails are ignored. */
int pf_version_compare(const char *a, const char *b);

/* Parses the text manifest above.  `len` may be the body length when the
 * buffer is not NUL-terminated.  Returns PF_OK, PF_E_PARSE for a malformed
 * manifest (missing version or url) and PF_E_UNSUPPORTED when the download URL
 * is HTTPS.  Unknown keys are ignored for forward compatibility. */
PfResult pf_update_parse_manifest(const char *text, size_t len,
                                  PfUpdateManifest *out);

/* File name written next to the EBOOT for a download URL: EBOOT.PBP.new for a
 * .pbp file, aglantha-psp.zip for a .zip.  The running EBOOT is never
 * replaced. */
void pf_update_target_name(const char *url, char *out, size_t cap);

#endif
