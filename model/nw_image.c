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

/* The preload runs in the API lane, so it needs its own scratch to avoid
 * racing a browsing image request in the image lane. */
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

void nw_job_image(NetWorker *w, NetJob *j)
{
    int backdrop = j->backdrop;
    int wpx = backdrop ? NW_BACKDROP_W : NW_POSTER_W;
    int hpx = backdrop ? NW_BACKDROP_H : NW_POSTER_H;
    int ok = 0, cached = 0;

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

static void preload_finish(NetWorker *w)
{
    if (nw_cache_dirty(w)) {
        nw_cache_flush(w);
        w->last_flush_ms = w->last_put_ms;
    }
    nw_lock(w);
    w->preload_active = 0;
    w->preload_page_valid = 0;
    w->preload_index = 0;
    w->preload_start = 0;
    nw_unlock(w);
    pf_mem_free(w->pre_img565);
    pf_mem_free_aligned(w->pre_imgbuf);
    w->pre_img565 = NULL;
    w->pre_imgbuf = NULL;
    pf_logf("preload: stopped at %d/%d", w->preload_done, w->preload_total);
}

void nw_job_preload(NetWorker *w, NetJob *j)
{
    int batch = 0;
    (void)j;
    if (!w || !w->preload_active) return;
    if (pf_atomic_load(&w->preload_abort) || !w->cache ||
        !preload_buffers_alloc(w)) {
        preload_finish(w);
        return;
    }
    while (batch < NW_PRELOAD_BATCH) {
        char err[API_ERR_MAX] = "";
        const Item *it;
        int cached = 0;
        if (!w->preload_page_valid) {
            PfResult r = api_list(&w->api, "", 1, NW_PRELOAD_TYPES, NULL,
                                  w->preload_start, PF_LIST_ITEMS, PF_SORT_NAME,
                                  PF_FILTER_ALL, &preload_page, err,
                                  sizeof(err));
            if (r != PF_OK) {
                pf_logf("preload: list failed: %s",
                        err[0] ? err : pf_result_str(r));
                preload_finish(w);
                return;
            }
            nw_lock(w);
            w->preload_total = preload_page.total;
            w->preload_index = 0;
            w->preload_page_valid = 1;
            nw_unlock(w);
            if (preload_page.count <= 0) {
                preload_finish(w);
                return;
            }
        }
        if (w->preload_index >= preload_page.count) {
            w->preload_start += preload_page.count;
            w->preload_page_valid = 0;
            if (w->preload_total > 0 && w->preload_start >= w->preload_total) {
                preload_finish(w);
                return;
            }
            continue;
        }
        it = &preload_page.items[w->preload_index];
        w->preload_index++;
        nw_lock(w);
        w->preload_done++;
        nw_unlock(w);
        if (it->image_id[0] && it->image_tag[0]) {
            int ok;
            /* A dead poster socket must not sit on the API lane for the full
             * catalogue budget; the next preload run retries it. */
            w->api.io_timeout_ms = 10000;
            ok = image_load(w, &w->api, it->image_id, it->image_tag, 0,
                            w->pre_img565, w->pre_imgbuf, &cached);
            w->api.io_timeout_ms = 0;
            if (ok && !cached) {
                pf_logf("preload: poster cache full at %d/%d",
                        w->preload_done, w->preload_total);
                preload_finish(w);
                return;
            }
        }
        batch++;
        if (pf_atomic_load(&w->preload_abort)) {
            preload_finish(w);
            return;
        }
    }
    if (nw_cache_dirty(w)) {
        nw_cache_flush(w);
        w->last_flush_ms = w->last_put_ms;
    }
    nw_requeue_preload(w);
}
