/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/nw_internal.h"
#include "io/net.h"
#include "io/http.h"
#include "vpn/vpn.h"
#include "jelly/image.h"
#include "jelly/hls.h"
#include "jelly/mp4.h"
#include "jelly/videostream.h"
#include "jelly/audiostream.h"
#include "jelly/playback_cache.h"
#include "base/mem.h"
#include "base/log.h"
#include "port/port.h"

/* The worker's poster/backdrop scratch buffers are only needed while the
 * user is browsing.  The player frees them and the next image job allocates
 * them again, which keeps ~750 KB free during video playback. */
static int image_buffers_alloc(NetWorker *w)
{
    if (!w->img565)
        w->img565 = (uint16_t *)pf_mem_alloc(sizeof(uint16_t) *
                                             NW_BACKDROP_W * NW_BACKDROP_H);
    if (!w->imgbuf)
        w->imgbuf = (uint8_t *)pf_mem_alloc_aligned(NW_IMG_BUF_CAP, 64);
    if (!w->img565 || !w->imgbuf) {
        pf_mem_free(w->img565);
        pf_mem_free_aligned(w->imgbuf);
        w->img565 = NULL;
        w->imgbuf = NULL;
        return 0;
    }
    return 1;
}

static void image_buffers_free(NetWorker *w)
{
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    w->img565 = NULL;
    w->imgbuf = NULL;
}

/* The preload images run in the image lane, so they need their own scratch to
 * avoid racing a browsing image request. */
static int preload_buffers_alloc(NetWorker *w)
{
    if (!w->pre_img565)
        w->pre_img565 = (uint16_t *)pf_mem_alloc(sizeof(uint16_t) *
                                                 NW_POSTER_W * NW_POSTER_H);
    if (!w->pre_imgbuf)
        w->pre_imgbuf = (uint8_t *)pf_mem_alloc_aligned(NW_IMG_BUF_CAP, 64);
    if (!w->pre_img565 || !w->pre_imgbuf) {
        pf_mem_free(w->pre_img565);
        pf_mem_free_aligned(w->pre_imgbuf);
        w->pre_img565 = NULL;
        w->pre_imgbuf = NULL;
        return 0;
    }
    return 1;
}

void nw_job_browse(NetWorker *w)
{
    if (pf_atomic_load(&w->browse_paused)) {
        /* Image jobs already queued or running will free the buffers when
         * they finish; freeing now would leave them with dangling pointers. */
        nw_lock(w);
        if (w->lanes[NW_LANE_IMAGE].count == 0 && !w->img_busy) {
            image_buffers_free(w);
            pf_logf("worker: browse buffers released");
        }
        nw_unlock(w);
    } else {
        int ok;
        nw_lock(w);
        ok = image_buffers_alloc(w);
        nw_unlock(w);
        pf_logf("worker: browse buffers %s", ok ? "ready" : "unavailable");
    }
}

void nw_set_browse(NetWorker *w, int browsing)
{
    NetJob j;
    if (!w) return;
    pf_atomic_store(&w->browse_paused, browsing ? 0 : 1);
    memset(&j, 0, sizeof(j));
    j.kind = NJ_BROWSE;
    nw_enqueue(w, &j);
}

static void blit_bank(uint16_t *bank, int bank_w, int bank_h, const uint16_t *src,
                      int w, int h)
{
    int y, x;
    for (y = 0; y < h && y < bank_h; y++) {
        for (x = 0; x < w && x < bank_w; x++) bank[y * bank_w + x] = src[y * w + x];
        for (; x < bank_w; x++) bank[y * bank_w + x] = 0;
    }
    for (; y < bank_h; y++)
        for (x = 0; x < bank_w; x++) bank[y * bank_w + x] = 0;
}

/* Loads a poster/backdrop into w->img565, from the pack when possible.  The
 * server returns 128x192 posters / 480x256 backdrops; the pack stores the
 * decoded 16-bit image at exactly that size.  Returns 0 when the image is
 * unavailable; *cached is 0 when it was fetched but could not be stored. */
static int image_load(NetWorker *w, ApiCtx *api, const char *id,
                      const char *tag, int backdrop, uint16_t *pixels,
                      uint8_t *buf, int *cached)
{
    char key[PF_CACHE_KEY_MAX];
    int wpx = backdrop ? NW_BACKDROP_W : NW_POSTER_W;
    int hpx = backdrop ? NW_BACKDROP_H : NW_POSTER_H;
    char err[API_ERR_MAX] = "";
    int ok = 0;

    if (cached) *cached = 0;
    poster_cache_key(key, sizeof(key), id, tag, backdrop);
    if (nw_cache_get(w, key, pixels, wpx, hpx)) {
        if (cached) *cached = 1;
        return 1;
    }
    {
        size_t len = 0;
        PfResult r;
        PfResult dr = PF_E_UNSUPPORTED;
        pf_logf("image %s: fetch %s", id, backdrop ? "backdrop" : "poster");
        pf_log_flush();
        r = api_fetch_image(api, id, backdrop, tag, buf,
                            NW_IMG_BUF_CAP, &len, err, sizeof(err));
        pf_logf("image %s: fetch rc %d, %u bytes", id, (int)r,
                (unsigned)len);
        pf_log_flush();
        if (r == PF_E_NOTFOUND) {
            pf_logf("image %s: not found", id);
        } else if (r == PF_OK && len > 0) {
            const uint8_t *rgba = NULL;
            int iw = 0, ih = 0;
            pf_logf("image %s: decode %u bytes", id, (unsigned)len);
            pf_log_flush();
            port_mutex_lock(w->jpeg_lock);
            dr = port_jpeg_decode(buf, len, &rgba, &iw, &ih);
            pf_logf("image %s: decode rc %d %dx%d", id, (int)dr, iw, ih);
            pf_log_flush();
            if (dr == PF_OK && rgba) {
                pf_image_scale_565(rgba, iw, ih, pixels, wpx, hpx, backdrop,
                                   0x0000);
                ok = 1;
                if (nw_cache_put(w, key, pixels, wpx, hpx)) {
                    w->last_put_ms = port_now_ms();
                    if (cached) *cached = 1;
                }
            }
            port_mutex_unlock(w->jpeg_lock);
            if (!ok) {
                pf_logf("image %s: JPEG decode failed (%d bytes, %d)", id,
                        (int)len, (int)dr);
            }
        } else {
            pf_logf("image %s: %s", id, err[0] ? err : pf_result_str(r));
        }
    }
    return ok;
}

/* Accounting for one dispatched preload image.  The API lane owns the list
 * walk; this runs on the image lane, so every shared field stays under lock.
 * The last completion either requeues the list job or frees the scratch. */
static void preload_image_done(NetWorker *w, int ok, int cached)
{
    int finish = 0, free_bufs = 0, requeue = 0;
    nw_lock(w);
    w->preload_done++;
    w->preload_pending--;
    if (ok && !cached) {
        finish = 1;   /* cache full: stop the run, keep draining the rest */
    } else if (!w->preload_active) {
        free_bufs = w->preload_pending == 0;
    } else if (w->preload_pending == 0) {
        requeue = 1;
    }
    if (free_bufs) {
        pf_mem_free(w->pre_img565);
        pf_mem_free_aligned(w->pre_imgbuf);
        w->pre_img565 = NULL;
        w->pre_imgbuf = NULL;
    }
    nw_unlock(w);
    if (finish) nw_preload_finish(w);
    if (requeue) nw_requeue_preload(w);
}

void nw_job_image(NetWorker *w, NetJob *j)
{
    int backdrop = j->backdrop;
    int wpx = backdrop ? NW_BACKDROP_W : NW_POSTER_W;
    int hpx = backdrop ? NW_BACKDROP_H : NW_POSTER_H;
    int ok = 0, cached = 0;

    if (j->preload) {
        /* Preload images run on the image lane: no poster bank, no image
         * event, and a short timeout so a dead poster socket only stalls
         * preload. */
        nw_sync_lane_api(w, NW_LANE_IMAGE);
        w->img_api.io_timeout_ms = 4000;
        ok = image_load(w, &w->img_api, j->id, j->tag, 0, w->pre_img565,
                        w->pre_imgbuf, &cached);
        w->img_api.io_timeout_ms = 0;
        preload_image_done(w, ok, cached);
        return;
    }
    if (!j->id[0]) {
        nw_post_image(w, j->req, j->slot, 0, j->id, backdrop);
        return;
    }
    nw_sync_lane_api(w, NW_LANE_IMAGE);
    nw_lock(w);
    w->img_busy = 1;
    if (!image_buffers_alloc(w)) {
        w->img_busy = 0;
        nw_unlock(w);
        nw_post_image(w, j->req, j->slot, 0, j->id, backdrop);
        return;
    }
    nw_unlock(w);
    ok = image_load(w, &w->img_api, j->id, j->tag, backdrop, w->img565,
                    w->imgbuf, &cached);
    if (ok && cached && nw_cache_dirty(w)) {
        /* Persist the index with the payload instead of relying on the idle
         * timer; a crash or forced exit must not turn every cached thumbnail
         * into a redownload. */
        nw_cache_flush(w);
        w->last_flush_ms = w->last_put_ms;
    }

    if (ok) {
        if (backdrop)
            blit_bank(w->backdrop_bank, NW_BACKDROP_TEX_W, NW_BACKDROP_H, w->img565,
                      wpx, hpx);
        else if (j->slot >= 0 && j->slot < NW_POSTER_SLOTS)
            blit_bank(w->poster_bank + j->slot * NW_POSTER_W * NW_POSTER_TEX_H,
                      NW_POSTER_W, NW_POSTER_TEX_H, w->img565, wpx, hpx);
    }
    nw_post_image(w, j->req, j->slot, ok, j->id, backdrop);
    nw_lock(w);
    w->img_busy = 0;
    if (pf_atomic_load(&w->browse_paused)) image_buffers_free(w);
    nw_unlock(w);
}

/* ------------------------------------------------ poster cache preload */
/* Walks every item the server returns and fills the poster cache in small
 * batches.  The job re-queues itself at the back of the queue, so browsing
 * image and list jobs still get through instead of waiting an hour. */
#define NW_PRELOAD_TYPES \
    "Movie,Series,Season,Episode,Video,MusicVideo,BoxSet,MusicAlbum,MusicArtist"
#define NW_PRELOAD_BATCH 4

static ListData preload_page;   /* API lane only */

/* Preload progress is saved at page boundaries in cache/preload.txt so a
 * stopped run can continue instead of starting the walk again. */
static int preload_cursor_path(char *path, size_t cap)
{
    return nw_path_join_checked(path, cap, port_cache_dir(), "preload.txt");
}

void nw_preload_cursor_save(int next, int total)
{
    char path[340];
    char text[64];
    int n;
    if (!preload_cursor_path(path, sizeof(path))) return;
    if (next <= 0) {
        port_fs_remove(path);
        return;
    }
    n = snprintf(text, sizeof(text), "%d %d\n", next, total);
    if (n > 0 && (size_t)n < sizeof(text))
        port_fs_write_file_atomic(path, text, (size_t)n);
}

int nw_preload_cursor_load(int *next, int *total)
{
    char path[340];
    char text[64];
    size_t len = 0;
    int n = 0, t = 0;
    if (next) *next = 0;
    if (total) *total = 0;
    if (!preload_cursor_path(path, sizeof(path))) return 0;
    if (port_fs_read_file(path, text, sizeof(text) - 1, &len) != PF_OK)
        return 0;
    text[len] = 0;
    if (sscanf(text, "%d %d", &n, &t) != 2) return 0;
    if (n <= 0 || t < 0 || (t > 0 && n >= t)) return 0;
    if (next) *next = n;
    if (total) *total = t;
    return 1;
}

void nw_preload_cursor_clear(void)
{
    char path[340];
    if (preload_cursor_path(path, sizeof(path))) port_fs_remove(path);
}

void nw_preload_finish(NetWorker *w)
{
    int was_active, pending, clear_cursor = 0;
    if (!w) return;
    if (nw_cache_dirty(w)) {
        nw_cache_flush(w);
        w->last_flush_ms = w->last_put_ms;
    }
    nw_lock(w);
    was_active = w->preload_active;
    w->preload_active = 0;
    w->preload_page_valid = 0;
    w->preload_index = 0;
    /* Keep the last completed page in the cursor; a new run resumes there. */
    if (w->preload_total > 0 && w->preload_done >= w->preload_total)
        clear_cursor = 1;
    /* Dispatched image jobs still hold these pointers; the last completion
     * frees them once it is safe. */
    pending = w->preload_pending;
    if (pending == 0) {
        pf_mem_free(w->pre_img565);
        pf_mem_free_aligned(w->pre_imgbuf);
        w->pre_img565 = NULL;
        w->pre_imgbuf = NULL;
    }
    nw_unlock(w);
    if (clear_cursor) nw_preload_cursor_clear();
    if (was_active)
        pf_logf("preload: stopped at %d/%d", w->preload_done,
                w->preload_total);
}

void nw_job_preload(NetWorker *w, NetJob *j)
{
    int batch = 0, dispatched = 0, pending;
    (void)j;
    if (!w || !w->preload_active) return;
    if (pf_atomic_load(&w->preload_abort) || !w->cache) {
        nw_preload_finish(w);
        return;
    }
    if (w->preload_start == 0 && w->preload_done == 0 &&
        !w->preload_page_valid) {
        int next = 0, total = 0;
        if (nw_preload_cursor_load(&next, &total)) {
            int entries = 0;
            nw_cache_stats(w, &entries, NULL, NULL, NULL, NULL);
            if (entries <= 0) {
                /* The pack was rebuilt or cleared; the cursor is stale. */
                nw_preload_cursor_clear();
            } else {
                w->preload_start = next;
                w->preload_done = next;
                w->preload_total = total;
                pf_logf("preload: resuming at %d/%d", next, total);
            }
        }
    }
    nw_lock(w);
    if (!w->preload_active || !preload_buffers_alloc(w)) {
        nw_unlock(w);
        nw_preload_finish(w);
        return;
    }
    nw_unlock(w);
    while (batch < NW_PRELOAD_BATCH) {
        char err[API_ERR_MAX] = "";
        const Item *it;
        if (!w->preload_page_valid) {
            PfResult r = api_list(&w->api, "", 1, NW_PRELOAD_TYPES, NULL,
                                  w->preload_start, PF_LIST_ITEMS, PF_SORT_NAME,
                                  PF_FILTER_ALL, &preload_page, err,
                                  sizeof(err));
            if (r != PF_OK) {
                pf_logf("preload: list failed: %s",
                        err[0] ? err : pf_result_str(r));
                nw_preload_finish(w);
                return;
            }
            nw_lock(w);
            w->preload_total = preload_page.total;
            w->preload_index = 0;
            w->preload_page_valid = 1;
            nw_unlock(w);
            if (preload_page.count <= 0) {
                nw_preload_finish(w);
                return;
            }
        }
        if (w->preload_index >= preload_page.count) {
            int next = w->preload_start + preload_page.count;
            w->preload_start = next;
            w->preload_page_valid = 0;
            if (w->preload_total > 0 && next >= w->preload_total)
                nw_preload_cursor_clear();
            else
                nw_preload_cursor_save(next, w->preload_total);
            nw_lock(w);
            pending = w->preload_pending;
            nw_unlock(w);
            /* The images from this page still own the scratch; the last one
             * to land requeues the list job. */
            if (pending > 0) return;
            if (w->preload_total > 0 && next >= w->preload_total) {
                nw_preload_finish(w);
                return;
            }
            continue;
        }
        it = &preload_page.items[w->preload_index];
        w->preload_index++;
        if (!it->image_id[0] || !it->image_tag[0]) {
            /* Nothing to fetch, so the item is already done. */
            nw_lock(w);
            w->preload_done++;
            nw_unlock(w);
        } else {
            NetJob ij;
            memset(&ij, 0, sizeof(ij));
            ij.kind = NJ_IMAGE;
            ij.preload = 1;
            ij.slot = -1;
            pf_strlcpy(ij.id, it->image_id, sizeof(ij.id));
            pf_strlcpy(ij.tag, it->image_tag, sizeof(ij.tag));
            nw_lock(w);
            /* Stopping the run frees the scratch, so look at both together:
             * either this job owns a pending slot or it must not dispatch. */
            if (!w->preload_active) {
                nw_unlock(w);
                return;
            }
            w->preload_pending++;
            nw_unlock(w);
            if (nw_enqueue(w, &ij) != 0) {
                nw_lock(w);
                w->preload_pending--;
                nw_unlock(w);
                /* The image lane is saturated; stop cleanly rather than
                 * spinning on a full queue. */
                nw_preload_finish(w);
                return;
            }
            dispatched++;
        }
        batch++;
        if (pf_atomic_load(&w->preload_abort)) {
            nw_preload_finish(w);
            return;
        }
    }
    if (nw_cache_dirty(w)) {
        nw_cache_flush(w);
        w->last_flush_ms = w->last_put_ms;
    }
    nw_lock(w);
    pending = w->preload_pending;
    nw_unlock(w);
    /* A dispatched image requeues when it lands; a batch with nothing to fetch
     * must carry on by itself. */
    if (dispatched == 0 && pending == 0) nw_requeue_preload(w);
}
