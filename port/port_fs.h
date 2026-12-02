/* SPDX-License-Identifier: GPL-3.0-or-later */
/* File and directory access on the Memory Stick / host filesystem. */
#ifndef PORT_FS_H
#define PORT_FS_H

#include "base/base.h"

enum {
    PORT_OPEN_READ    = 1 << 0,
    PORT_OPEN_WRITE   = 1 << 1,
    PORT_OPEN_CREATE  = 1 << 2,
    PORT_OPEN_TRUNC   = 1 << 3,
    PORT_OPEN_APPEND  = 1 << 4
};

int      port_fs_open(const char *path, int flags, int mode);
int      port_fs_read(int fd, void *buf, int bytes);
int      port_fs_write(int fd, const void *buf, int bytes);
int64_t  port_fs_seek(int fd, int64_t offset, int whence);
int      port_fs_close(int fd);
/* Creates a directory; an existing directory is success (idempotent). */
int      port_fs_mkdir(const char *path);
int      port_fs_rmdir(const char *path);
int      port_fs_remove(const char *path);
int      port_fs_rename(const char *from, const char *to);
/* Flushes the card's write cache before a staged launch or a rename commit. */
void     port_fs_sync(void);
/* Fills the 32-bit size/is_dir outputs.  Returns PF_E_UNSUPPORTED (or another
 * error) instead of truncating when the size does not fit 32 bits. */
int      port_fs_stat(const char *path, uint32_t *size, int *is_dir);
int      port_fs_exists(const char *path);
/* Reads the whole file (or cap bytes, whichever is smaller) with a bounded
 * loop: a short read does not end the transfer.  out_len receives the count;
 * a read error returns PF_E_IO. */
int      port_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
/* Writes via a temporary file and rename.  On the PSP's FAT driver a rename
 * over an existing file can fail, so the fallback removes the old file first;
 * that window is not atomic on the Memory Stick. */
int      port_fs_write_file_atomic(const char *path, const void *buf, size_t len);
/* Lists a directory, calling fn for each entry name (no path, no . or ..). */
typedef void (*PortDirFn)(const char *name, void *ctx);
int      port_fs_list_dir(const char *path, PortDirFn fn, void *ctx);

#endif
