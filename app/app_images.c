/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "port/port.h"

static int find_image_slot(App *a, const char *key)
{
    int i;
    for (i = 0; i < NW_POSTER_SLOTS; i++)
        if (a->imgs[i].state && !strcmp(a->imgs[i].key, key)) return i;
    return -1;
}

int app_poster_slot(App *a, const Item *item, int frame)
{
    char key[80];
    int idx, victim = -1, best = 0x7FFFFFFF, i;
    if (!a || !item || !item->image_tag[0] || !item->image_id[0]) return -1;
    snprintf(key, sizeof(key), "%s:%s:p", item->image_id, item->image_tag);
    idx = find_image_slot(a, key);
    if (idx >= 0) {
        if (a->imgs[idx].state == 2) {
            a->imgs[idx].last_used = frame;
            return idx;
        }
        if (a->imgs[idx].state == 3 &&
            (int32_t)(port_now_ms() - a->imgs[idx].retry_at) >= 0) {
            a->imgs[idx].state = 1;
            a->imgs[idx].last_used = frame;
            a->imgs[idx].req = ++a->img_req_counter;
            a->imgs[idx].dirty = 0;
            a->imgs[idx].retry_at = 0;
            if (a->worker)
                nw_request_image(a->worker, a->imgs[idx].req, item->image_id, 0,
                                 item->image_tag, idx);
        }
        return -1;
    }
    for (i = 0; i < NW_POSTER_SLOTS; i++) {
        if (a->imgs[i].state == 0) { victim = i; break; }
        if (a->imgs[i].state == 3 &&
            (int32_t)(port_now_ms() - a->imgs[i].retry_at) >= 0) {
            victim = i;
            break;
        }
        if (a->imgs[i].state == 2 && a->imgs[i].last_used != frame &&
            a->imgs[i].last_used < best) {
            best = a->imgs[i].last_used;
            victim = i;
        }
    }
    if (victim < 0) return -1;
    pf_strlcpy(a->imgs[victim].key, key, sizeof(a->imgs[victim].key));
    a->imgs[victim].state = 1;
    a->imgs[victim].last_used = frame;
    a->imgs[victim].req = ++a->img_req_counter;
    a->imgs[victim].dirty = 0;
    a->imgs[victim].retry_at = 0;
    if (a->worker)
        nw_request_image(a->worker, a->imgs[victim].req, item->image_id, 0,
                         item->image_tag, victim);
    return -1;
}

int app_backdrop_slot(App *a, const ItemDetail *d, int frame)
{
    char key[80];
    int req;
    if (!a || !d || !d->item.backdrop_tag[0] || !d->item.backdrop_id[0]) return -1;
    snprintf(key, sizeof(key), "%s:%s:b", d->item.backdrop_id, d->item.backdrop_tag);
    if (a->backdrop_img.state && !strcmp(a->backdrop_img.key, key)) {
        if (a->backdrop_img.state == 2) {
            a->backdrop_img.last_used = frame;
            return 0;
        }
        if (a->backdrop_img.state == 3 &&
            (int32_t)(port_now_ms() - a->backdrop_img.retry_at) >= 0) {
            a->backdrop_img.state = 1;
            a->backdrop_img.last_used = frame;
            a->backdrop_img.req = ++a->img_req_counter;
            a->backdrop_img.dirty = 0;
            a->backdrop_img.retry_at = 0;
            if (a->worker)
                nw_request_image(a->worker, a->backdrop_img.req,
                                 d->item.backdrop_id, 1,
                                 d->item.backdrop_tag, -1);
        }
        return -1;
    }
    if (a->backdrop_img.state == 3 &&
        (int32_t)(port_now_ms() - a->backdrop_img.retry_at) < 0)
        return -1;
    pf_strlcpy(a->backdrop_img.key, key, sizeof(a->backdrop_img.key));
    a->backdrop_img.state = 1;
    a->backdrop_img.last_used = frame;
    a->backdrop_img.req = ++a->img_req_counter;
    a->backdrop_img.dirty = 0;
    a->backdrop_img.retry_at = 0;
    req = a->backdrop_img.req;
    if (a->worker)
        nw_request_image(a->worker, req, d->item.backdrop_id, 1,
                         d->item.backdrop_tag, -1);
    return -1;
}

void app_upload_textures(App *a)
{
    int i;
    a->uploads_this_frame = 0;
    for (i = 0; i < NW_POSTER_SLOTS && a->uploads_this_frame < 2; i++) {
        if (a->imgs[i].state == 2 && a->imgs[i].dirty) {
            port_tex_upload(PORT_TEX_POSTER0 + i, a->poster_px[i],
                            NW_POSTER_W, NW_POSTER_TEX_H, PORT_FMT_RGB565);
            a->imgs[i].dirty = 0;
            a->uploads_this_frame++;
        }
    }
    if (a->backdrop_img.state == 2 && a->backdrop_img.dirty &&
        a->uploads_this_frame < 3) {
        port_tex_upload(PORT_TEX_BACKDROP, a->backdrop_px, NW_BACKDROP_TEX_W,
                        NW_BACKDROP_H, PORT_FMT_RGB565);
        a->backdrop_img.dirty = 0;
        a->uploads_this_frame++;
    }
    if (a->trick_dirty) {
        port_tex_upload(PORT_TEX_PREVIEW, a->preview_px, PF_TRICK_PREVIEW_W,
                        PF_TRICK_PREVIEW_H, PORT_FMT_RGB565);
        a->trick_dirty = 0;
    }
}

static void app_handle_image(App *a, const NwImageEvent *ev)
{
    int i;
    for (i = 0; i < NW_POSTER_SLOTS; i++) {
        if (a->imgs[i].state == 1 && a->imgs[i].req == ev->req) {
            a->imgs[i].state = ev->ok ? 2 : 3;
            a->imgs[i].dirty = ev->ok;
            if (!ev->ok) a->imgs[i].retry_at = port_now_ms() + 15000;
            return;
        }
    }
    if (a->backdrop_img.state == 1 && a->backdrop_img.req == ev->req) {
        a->backdrop_img.state = ev->ok ? 2 : 3;
        a->backdrop_img.dirty = ev->ok;
        if (!ev->ok) a->backdrop_img.retry_at = port_now_ms() + 15000;
    }
}

void app_take_images(App *a)
{
    NwImageEvent ie;
    while (nw_take_image(a->worker, &ie)) app_handle_image(a, &ie);
}
