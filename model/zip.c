/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/zip.h"
#include "base/mem.h"
#include "base/str.h"
#include "port/port.h"

#include <zlib.h>

#define ZIP_EOCD_SIG    0x06054b50u
#define ZIP_CENTRAL_SIG 0x02014b50u
#define ZIP_LOCAL_SIG   0x04034b50u

#define ZIP_EOCD_MAX    65557u   /* 22-byte record + 65535-byte comment */
#define ZIP_NAME_MAX    512
#define ZIP_PATH_MAX    512
#define ZIP_MAX_ENTRY   4096u
#define ZIP_MAX_FILE    (8u * 1024u * 1024u)
#define ZIP_MAX_TOTAL   (16u * 1024u * 1024u)

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_exact(int fd, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        int n = port_fs_read(fd, p + done, (int)(len - done));
        if (n <= 0) return 0;
        done += (size_t)n;
    }
    return 1;
}

static int read_at(int fd, uint32_t off, void *buf, size_t len)
{
    if (port_fs_seek(fd, (int64_t)off, 0) < 0) return 0;
    return read_exact(fd, buf, len);
}

static void ensure_parents(const char *path)
{
    char tmp[ZIP_PATH_MAX];
    size_t i, n = path ? strlen(path) : 0;
    if (n == 0 || n >= sizeof(tmp)) return;
    memcpy(tmp, path, n + 1);
    for (i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            (void)port_fs_mkdir(tmp);
            tmp[i] = '/';
        }
    }
}

/* Rejects absolute names, drive/backslash forms and `..` segments. */
static int safe_name(const char *name)
{
    const char *p = name;
    if (!name || !name[0] || name[0] == '/' || name[0] == '\\') return 0;
    if (strchr(name, '\\') || strchr(name, ':')) return 0;
    while (*p) {
        const char *seg = p;
        while (*p && *p != '/') p++;
        if (p == seg) return 0;
        if (p - seg == 2 && seg[0] == '.' && seg[1] == '.') return 0;
        if (p - seg == 1 && seg[0] == '.') return 0;
        if (*p == '/') p++;
    }
    return 1;
}

static int write_all(int fd, const uint8_t *data, size_t len)
{
    while (len > 0) {
        int n = port_fs_write(fd, data, (int)len);
        if (n <= 0) return 0;
        data += n;
        len -= (size_t)n;
    }
    return 1;
}

static PfResult extract_data(int zip_fd, uint32_t data_off, uint16_t method,
                             uint32_t csize, uint32_t usize, uint32_t crc_expected,
                             const char *dest, uint32_t *total,
                             unsigned long zip_size, PfZipProgress progress,
                             void *progress_ud, char *err, size_t errcap)
{
    uint8_t in[8192];
    uint8_t out[8192];
    uint32_t remaining = csize;
    uint32_t produced = 0;
    uLong crc = crc32(0L, Z_NULL, 0);
    z_stream zs;
    int have_z = 0;
    int out_fd;
    PfResult r = PF_OK;

    if (usize > ZIP_MAX_FILE || *total + usize > ZIP_MAX_TOTAL) {
        snprintf(err, errcap, "the package is too large");
        return PF_E_MEM;
    }
    out_fd = port_fs_open(dest, PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                                     PORT_OPEN_TRUNC, 0666);
    if (out_fd < 0) {
        snprintf(err, errcap, "could not write %s", dest);
        return PF_E_IO;
    }
    if (port_fs_seek(zip_fd, (int64_t)data_off, 0) < 0) {
        port_fs_close(out_fd);
        return PF_E_IO;
    }

    if (method == 8) {
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            port_fs_close(out_fd);
            snprintf(err, errcap, "could not start the decompressor");
            return PF_E_MEM;
        }
        have_z = 1;
    }

    while (remaining > 0) {
        size_t chunk = remaining < sizeof(in) ? remaining : sizeof(in);
        int n = port_fs_read(zip_fd, in, (int)chunk);
        if (n <= 0) {
            snprintf(err, errcap, "the package is truncated");
            r = PF_E_PARSE;
            break;
        }
        remaining -= (uint32_t)n;
        if (progress) {
            unsigned long done = (unsigned long)data_off +
                                 (unsigned long)(csize - remaining);
            if (done > zip_size) done = zip_size;
            progress(progress_ud, done, zip_size);
        }

        if (method == 0) {
            if (!write_all(out_fd, in, (size_t)n)) {
                snprintf(err, errcap, "could not write %s", dest);
                r = PF_E_IO;
                break;
            }
            crc = crc32(crc, in, (uInt)n);
            produced += (uint32_t)n;
            if (produced > usize) {
                snprintf(err, errcap, "the package entry is inconsistent");
                r = PF_E_PARSE;
                break;
            }
        } else {
            zs.next_in = in;
            zs.avail_in = (uInt)n;
            while (zs.avail_in > 0) {
                int zr;
                size_t have;
                zs.next_out = out;
                zs.avail_out = (uInt)sizeof(out);
                zr = inflate(&zs, Z_NO_FLUSH);
                if (zr != Z_OK && zr != Z_STREAM_END) {
                    snprintf(err, errcap, "the package is corrupt");
                    r = PF_E_PARSE;
                    break;
                }
                have = sizeof(out) - zs.avail_out;
                if (have > 0) {
                    if (!write_all(out_fd, out, have)) {
                        snprintf(err, errcap, "could not write %s", dest);
                        r = PF_E_IO;
                        break;
                    }
                    crc = crc32(crc, out, (uInt)have);
                    produced += (uint32_t)have;
                    if (produced > usize) {
                        snprintf(err, errcap,
                                 "the package entry is inconsistent");
                        r = PF_E_PARSE;
                        break;
                    }
                }
                if (zr == Z_STREAM_END) break;
                if (have == 0 && zs.avail_in == 0) break;
            }
            if (r != PF_OK) break;
        }
    }

    if (have_z) inflateEnd(&zs);
    port_fs_close(out_fd);

    if (r == PF_OK) {
        if (produced != usize) {
            snprintf(err, errcap, "the package entry has the wrong size");
            r = PF_E_PARSE;
        } else if ((uint32_t)crc != crc_expected) {
            snprintf(err, errcap, "the package entry failed its checksum");
            r = PF_E_PARSE;
        }
    }
    if (r != PF_OK) port_fs_remove(dest);
    else *total += produced;
    return r;
}

PfResult pf_zip_extract(const char *zip_path, const char *dest_dir,
                        const char *prefix, PfZipProgress progress, void *ud,
                        char *err, size_t errcap)
{
    int fd;
    uint32_t size = 0;
    uint8_t *tail = NULL;
    uint32_t tail_len;
    uint32_t eocd = 0;
    uint32_t cd_off, cd_size;
    uint32_t total = 0;
    int entries, i;
    int is_dir = 0;
    PfResult r = PF_E_PARSE;
    size_t prefix_len = prefix ? strlen(prefix) : 0;

    if (err && errcap) err[0] = 0;
    if (!zip_path || !dest_dir) return PF_E_ARG;
    fd = port_fs_open(zip_path, PORT_OPEN_READ, 0);
    if (fd < 0) {
        snprintf(err, errcap, "could not open the package");
        return PF_E_IO;
    }
    if (port_fs_stat(zip_path, &size, &is_dir) != PF_OK || is_dir || size < 22) {
        snprintf(err, errcap, "the package is not a ZIP file");
        port_fs_close(fd);
        return PF_E_PARSE;
    }

    tail_len = size < ZIP_EOCD_MAX ? size : ZIP_EOCD_MAX;
    tail = (uint8_t *)pf_mem_alloc(tail_len);
    if (!tail) {
        port_fs_close(fd);
        snprintf(err, errcap, "no memory to read the package");
        return PF_E_MEM;
    }
    if (!read_at(fd, size - tail_len, tail, tail_len)) {
        snprintf(err, errcap, "could not read the package");
        r = PF_E_IO;
        goto done;
    }
    for (i = (int)tail_len - 22; i >= 0; i--) {
        if (rd32(tail + i) == ZIP_EOCD_SIG &&
            rd16(tail + i + 20) == tail_len - (uint32_t)i - 22) {
            eocd = (uint32_t)i;
            break;
        }
    }
    if (i < 0) {
        snprintf(err, errcap, "the package has no ZIP directory");
        goto done;
    }

    entries = rd16(tail + eocd + 10);
    cd_size = rd32(tail + eocd + 12);
    cd_off = rd32(tail + eocd + 16);
    if (entries < 0 || entries > (int)ZIP_MAX_ENTRY ||
        cd_off > size || cd_size > size - cd_off) {
        snprintf(err, errcap, "the package directory is invalid");
        goto done;
    }

    for (i = 0; i < entries; i++) {
        uint8_t hdr[46];
        char name[ZIP_NAME_MAX];
        uint16_t method, name_len, extra_len, comment_len, flags;
        uint32_t crc, csize, usize, local_off;
        uint32_t data_off, name_off, advance;
        uint8_t local[30];
        const char *rel;
        char dest[ZIP_PATH_MAX];
        int is_entry_dir;

        if (!read_at(fd, cd_off, hdr, sizeof(hdr)) ||
            rd32(hdr) != ZIP_CENTRAL_SIG) {
            snprintf(err, errcap, "the package directory is malformed");
            goto done;
        }
        flags = rd16(hdr + 8);
        method = rd16(hdr + 10);
        crc = rd32(hdr + 16);
        csize = rd32(hdr + 20);
        usize = rd32(hdr + 24);
        name_len = rd16(hdr + 28);
        extra_len = rd16(hdr + 30);
        comment_len = rd16(hdr + 32);
        local_off = rd32(hdr + 42);
        name_off = cd_off + 46u;
        advance = 46u + name_len + extra_len + comment_len;
        if (name_off > size || advance > size - cd_off ||
            name_len == 0 || name_len >= sizeof(name)) {
            snprintf(err, errcap, "the package entry is malformed");
            goto done;
        }
        cd_off += advance;
        if (!read_at(fd, name_off, name, name_len)) {
            snprintf(err, errcap, "could not read a package entry");
            r = PF_E_IO;
            goto done;
        }
        name[name_len] = 0;
        if (flags & 1) {
            snprintf(err, errcap, "encrypted packages are not supported");
            goto done;
        }
        if (method != 0 && method != 8) {
            snprintf(err, errcap, "the package uses an unsupported method");
            goto done;
        }
        if (csize == 0xFFFFFFFFu || usize == 0xFFFFFFFFu) {
            snprintf(err, errcap, "ZIP64 packages are not supported");
            goto done;
        }

        rel = name;
        /* Current zips are rooted at the game folder, so their names are used
         * as-is; older zips carry the install prefix and are stripped. */
        if (prefix_len && strncmp(rel, prefix, prefix_len) == 0)
            rel += prefix_len;
        else if (strncmp(rel, "PSP/", 4) == 0)
            continue;   /* a different install root: ignore */
        if (!rel[0]) continue;
        is_entry_dir = (name[name_len - 1] == '/');
        if (!safe_name(rel)) {
            snprintf(err, errcap, "the package contains an unsafe path");
            goto done;
        }
        if (strlen(dest_dir) + strlen(rel) + 2 >= sizeof(dest)) {
            snprintf(err, errcap, "a package path is too long");
            r = PF_E_MEM;
            goto done;
        }
        pf_path_join(dest, sizeof(dest), dest_dir, rel);
        if (is_entry_dir) {
            ensure_parents(dest);
            (void)port_fs_mkdir(dest);
            continue;
        }

        if (!read_at(fd, local_off, local, sizeof(local)) ||
            rd32(local) != ZIP_LOCAL_SIG) {
            snprintf(err, errcap, "a package entry has no local header");
            goto done;
        }
        data_off = local_off + 30 + rd16(local + 26) + rd16(local + 28);
        if (data_off > size || csize > size - data_off) {
            snprintf(err, errcap, "a package entry is out of bounds");
            goto done;
        }
        ensure_parents(dest);
        if (progress) {
            unsigned long done = data_off;
            if (done > size) done = size;
            progress(ud, done, size);
        }
        r = extract_data(fd, data_off, method, csize, usize, crc, dest,
                         &total, size, progress, ud, err, errcap);
        if (r != PF_OK) goto done;
    }

    r = PF_OK;
    if (progress) progress(ud, size, size);
done:
    if (tail) pf_mem_free(tail);
    port_fs_close(fd);
    return r;
}
