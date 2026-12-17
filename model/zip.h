/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Minimal ZIP extractor for release packages.
 *
 * The release asset is the same `aglantha-psp.zip` users install by hand, so
 * the updater can ship fonts and future files along with the EBOOT.  Current
 * zips are rooted at the game folder (`EBOOT.PBP`, `fonts/`); zips from older
 * releases carry a `PSP/GAME/AGLANTHA/` prefix and still extract.  Only the
 * two methods the release job produces are supported: stored and raw deflate
 * (zlib is already linked).  Extraction is streamed; the archive is never
 * held in RAM. */
#ifndef MODEL_ZIP_H
#define MODEL_ZIP_H

#include "base/base.h"

/* Optional progress callback; `done` and `total` are compressed archive
 * bytes.  Called while entries are extracted and once at completion. */
typedef void (*PfZipProgress)(void *ud, unsigned long done,
                              unsigned long total);

/* Extracts `zip_path` below `dest_dir`.  When `prefix` is non-empty, entry
 * names starting with it have it stripped; otherwise names are used as-is.
 * Absolute paths, `..` segments, backslashes and drive prefixes are rejected.
 * Returns PF_OK, PF_E_PARSE for a malformed/unsupported archive, PF_E_IO for
 * file errors, PF_E_MEM when the archive expands past the caps. */
PfResult pf_zip_extract(const char *zip_path, const char *dest_dir,
                        const char *prefix, PfZipProgress progress, void *ud,
                        char *err, size_t errcap);

#endif
