/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Base-layer host tests. Included by test_main.c. */

#include <limits.h>

#include "base/log.h"
#include "jelly/playback.h"
#include "jelly/playback_cache.h"
#include "jelly/hls.h"
#include "jelly/videostream.h"
#include "jelly/audiostream.h"
#include "jelly/mp4.h"
#include "jelly/psmf.h"
#include "jelly/image.h"
#include "jelly/jpegdim.h"
#include "jelly/avclock.h"
#include "jelly/subtitle.h"
#include "jelly/segments.h"
#include "jelly/trickplay.h"
#include "base/ppm.h"
#include "base/netprofile.h"
#include "model/poster_cache.h"
#include "view/text.h"
#include "view/font.h"
#include "view/list.h"
#include "view/metrics.h"

/* Reference implementation: the pre-optimisation per-pixel scaling formula.
 * Used to prove the column-map fast path is bit-identical for odd sizes. */
static uint16_t ref_image_565(const uint8_t *p)
{
    return (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
}

static void ref_image_scale_565(const uint8_t *rgba, int sw, int sh,
                                uint16_t *dst, int dw, int dh, int crop,
                                uint16_t background)
{
    int x, y;
    int64_t sx_num, sy_num;
    int64_t ox = 0, oy = 0;

    if (crop) {
        if ((int64_t)dw * sh >= (int64_t)dh * sw) {
            sx_num = ((int64_t)sw << 16) / dw;
            sy_num = sx_num;
            oy = (((int64_t)sh << 16) - (int64_t)dh * sy_num) / 2;
        } else {
            sy_num = ((int64_t)sh << 16) / dh;
            sx_num = sy_num;
            ox = (((int64_t)sw << 16) - (int64_t)dw * sx_num) / 2;
        }
    } else {
        int64_t scale_w = ((int64_t)dw << 16) / sw;
        int64_t scale_h = ((int64_t)dh << 16) / sh;
        int64_t scale = PF_MINV(scale_w, scale_h);
        int64_t out_w = (int64_t)sw * scale >> 16;
        int64_t out_h = (int64_t)sh * scale >> 16;
        int dx0, dy0;
        sx_num = ((int64_t)sw << 16) / PF_MAXV(1, (int)out_w);
        sy_num = ((int64_t)sh << 16) / PF_MAXV(1, (int)out_h);
        for (y = 0; y < dh; y++)
            for (x = 0; x < dw; x++) dst[y * dw + x] = background;
        dx0 = (int)((dw - out_w) / 2);
        dy0 = (int)((dh - out_h) / 2);
        for (y = 0; y < (int)out_h; y++) {
            int sy = (int)(((int64_t)y * sh) / out_h);
            if (sy < 0) sy = 0;
            if (sy >= sh) sy = sh - 1;
            for (x = 0; x < (int)out_w; x++) {
                int sx = (int)(((int64_t)x * sw) / out_w);
                if (sx < 0) sx = 0;
                if (sx >= sw) sx = sw - 1;
                dst[(y + dy0) * dw + (x + dx0)] =
                    ref_image_565(rgba + ((size_t)sy * (size_t)sw + (size_t)sx) * 4);
            }
        }
        return;
    }

    for (y = 0; y < dh; y++) {
        int sy = (int)((oy + (int64_t)y * sy_num) >> 16);
        if (sy < 0) sy = 0;
        if (sy >= sh) sy = sh - 1;
        for (x = 0; x < dw; x++) {
            int sx = (int)((ox + (int64_t)x * sx_num) >> 16);
            if (sx < 0) sx = 0;
            if (sx >= sw) sx = sw - 1;
            dst[y * dw + x] = ref_image_565(rgba + ((size_t)sy * (size_t)sw +
                                                     (size_t)sx) * 4);
        }
    }
}

static void test_image_scale(void)
{
    static const struct { int sw, sh, dw, dh, crop; } cases[] = {
        { 7, 5, 13, 9, 0 },       /* both axes up, odd */
        { 5, 11, 8, 6, 0 },       /* mixed up/down */
        { 17, 3, 4, 19, 0 },      /* extreme aspect */
        { 3, 3, 1, 1, 0 },
        { 128, 192, 128, 192, 0 },/* poster size, 1:1 */
        { 479, 257, 480, 256, 0 },/* backdrop, odd source */
        { 700, 3, 700, 5, 0 },    /* out_w > map bound: fallback path */
        { 13, 9, 7, 5, 1 },       /* crop path unchanged */
        { 480, 256, 128, 192, 1 },
    };
    size_t i;
    for (i = 0; i < PF_ARRAY_LEN(cases); i++) {
        int sw = cases[i].sw, sh = cases[i].sh;
        int dw = cases[i].dw, dh = cases[i].dh, crop = cases[i].crop;
        size_t sn = (size_t)sw * (size_t)sh * 4;
        size_t dn = (size_t)dw * (size_t)dh;
        uint8_t *src = (uint8_t *)malloc(sn);
        uint16_t *got = (uint16_t *)malloc(dn * sizeof(*got));
        uint16_t *want = (uint16_t *)malloc(dn * sizeof(*want));
        if (!src || !got || !want) {
            CHECK(0);
        } else {
            size_t k;
            for (k = 0; k < sn; k++) src[k] = (uint8_t)(k * 37u + 11u);
            pf_image_scale_565(src, sw, sh, got, dw, dh, crop, 0xBEEF);
            ref_image_scale_565(src, sw, sh, want, dw, dh, crop, 0xBEEF);
            CHECK(memcmp(got, want, dn * sizeof(*got)) == 0);
        }
        free(src);
        free(got);
        free(want);
    }
}

static void test_util(void)
{
    char buf[64];
    char enc[128];
    char t[32];
    char p[64];
    char u[16];

    pf_strlcpy(buf, "hello", sizeof(buf));
    CHECK_STR(buf, "hello");
    pf_strlcpy(u, "abcdef", sizeof(u));
    CHECK_INT((long long)strlen(u), 6);
    {
        int wide = text_width("Small text", 1);
        int lh = text_line_height(1);
        CHECK(text_line_height(1) - text_wrap_line_height(1) >= 2);
        text_set_scale(2, 3);
        CHECK(text_width("Small text", 1) < wide);
        CHECK(text_line_height(1) < lh);
        CHECK(text_line_height(1) > text_wrap_line_height(1));
        text_set_scale(1, 1);
    }
    pf_strlcat(buf, " world", sizeof(buf));
    CHECK_STR(buf, "hello world");

    pf_url_encode(enc, sizeof(enc), "a b/c?d&e");
    CHECK_STR(enc, "a%20b%2Fc%3Fd%26e");

    pf_format_ticks(t, sizeof(t), 67450000000LL);
    CHECK_STR(t, "1h 52m");
    pf_format_ticks(t, sizeof(t), 300000000LL);
    CHECK_STR(t, "30s");

    pf_format_size(p, sizeof(p), 5 * 1024 * 1024);
    CHECK_STR(p, "5.0 MB");

    CHECK_INT(pf_elapsed_us(0xFFFFFF00u, 0x00000100u), 512u);
    CHECK_INT(pf_elapsed_ms_at_least(0xFFFFF000u, 0x00001000u, 8), 1);
    CHECK_INT(pf_streq_ci("JellyFin", "jellyfin"), 1);
    CHECK_INT(pf_parse_int("8096", 0), 8096);
    CHECK_INT(pf_parse_int("8096x", 42), 42);

    /* Digital pre-amp: unity is a no-op, +6 dB doubles, rails clamp. */
    {
        int16_t pcm[4] = { 1000, -1000, 30000, -30000 };
        CHECK_INT(pf_pcm_gain(pcm, 4, 256), 0);
        CHECK_INT(pcm[0], 1000);
        CHECK_INT(pcm[2], 30000);
        CHECK_INT(pf_pcm_gain(NULL, 0, 512), 0);
        CHECK_INT(pf_pcm_gain(pcm, 2, 512), 0);
        CHECK_INT(pcm[0], 2000);
        CHECK_INT(pcm[1], -2000);
        CHECK_INT(pf_pcm_gain(pcm + 2, 2, 512), 2);
        CHECK_INT(pcm[2], 32767);
        CHECK_INT(pcm[3], -32768);
    }

    /* Arena alignment follows the absolute address, not the offset inside the
     * caller's buffer: PfJson stores doubles, so 8-byte alignment is required
     * even when the backing array starts at an odd address. */
    {
        static uint8_t raw[256];
        PfArena ar;
        int i, aligned = 1;
        pf_arena_init(&ar, raw + 1, sizeof(raw) - 1);
        for (i = 0; i < 12; i++) {
            void *p = pf_arena_alloc(&ar, (size_t)(i + 1));
            if (!p || ((uintptr_t)p % 8u) != 0) aligned = 0;
        }
        CHECK_INT(aligned, 1);
        CHECK(pf_arena_alloc(&ar, (size_t)-1) == NULL);
    }

    /* URL parameters are read at query boundaries with the key's full name. */
    {
        const char *u =
            "http://h:8096/Videos/x/stream?AudioStreamIndex=3"
            "&SubtitleStreamIndex=-1&X=9";
        CHECK_INT(pf_url_get_int(u, "AudioStreamIndex", 0), 3);
        CHECK_INT(pf_url_get_int(u, "SubtitleStreamIndex", 0), -1);
        CHECK_INT(pf_url_get_int(u, "Missing", 7), 7);
        CHECK_INT(pf_url_get_int("http://h/?XSubtitleStreamIndex=5",
                                 "SubtitleStreamIndex", 7), 7);
        CHECK_INT(pf_url_get_int("http://h/?A=", "A", 7), 7);
        CHECK_INT(pf_url_get_int("http://h/?A=abc", "A", 7), 7);
        CHECK_INT(pf_url_get_int("http://h/?A=999999999999", "A", 7), 7);
        CHECK_INT(pf_url_get_int("http://h/?A=12x", "A", 7), 7);
    }

    /* Wrapped text: the same count as drawn, and a scroll offset that skips
     * the first lines without changing the line breaks. */
    {
        const char *long_text =
            "A lighthouse keeper finds a message in a bottle that changes the "
            "course of one long winter on the coast, and every ship that "
            "passes the point hears about it before the spring.";
        int total = text_wrap_count(160, 1, long_text);
        CHECK(total >= 4);
        CHECK_INT(text_wrap_count(120, 1, long_text) > total, 1);
        CHECK_INT(text_wrap_count(160, 1, ""), 0);
        CHECK_INT(text_draw_wrapped_from(0, 0, 160, 1, 0, long_text, 1, 2),
                 2 * text_wrap_line_height(1));
        CHECK_INT(text_draw_wrapped_from(0, 0, 160, 1, 0, long_text, 0, 2),
                  2 * text_wrap_line_height(1));
        CHECK_INT(text_wrap_count_notes(400, 1, "A\n\nB"), 3);
        CHECK_INT(text_wrap_count_notes(400, 1, "A\nB"), 2);
        CHECK_INT(text_wrap_count(400, 1, "A\n\nB"), 2);
    }

    test_image_scale();
}

static void test_log(void)
{
    const char *path = test_path("log-test.log");
    char ring[2048];
    char body[4096];
    size_t len = 0;
    int i;
    port_fs_remove(path);
    pf_log_init(path, 0);
    pf_logf("disabled line password=not-the-real-password token=abc");
    pf_log_close();
    CHECK_INT(port_fs_exists(path), 0);

    pf_log_init(path, 1);
    pf_logf("enabled line user=admin");
    pf_log_close();
    CHECK_INT(port_fs_exists(path), 1);
    CHECK_INT(port_fs_read_file(path, body, sizeof(body) - 1, &len), PF_OK);
    body[len] = 0;
    CHECK(strstr(body, "enabled line") != NULL);
    CHECK(strstr(body, "not-the-real-password") == NULL);
    CHECK(strstr(body, "token=abc") == NULL);
    CHECK(pf_log_enabled() == 1);
    pf_log_init(path, 0);
    pf_logf("ring only");
    pf_log_ring(ring, sizeof(ring));
    CHECK(strstr(ring, "ring only") != NULL);
    /* `cap` is the buffer size: with exactly as much ring data as the buffer
     * holds, the terminator must stay inside it. */
    {
        struct { char buf[8]; char guard; } g;
        memset(g.buf, 0x11, sizeof(g.buf));
        g.guard = 0x5A;
        pf_log_ring(g.buf, sizeof(g.buf));
        CHECK_INT(g.guard, 0x5A);
        CHECK_INT(g.buf[sizeof(g.buf) - 1], 0);
    }
    /* The report reads the newest lines from the file; Clear logs wipes the
     * file and the ring. */
    pf_log_close();
    port_fs_remove(path);
    pf_log_init(path, 1);
    pf_logf("tail-one");
    pf_logf("tail-two");
    memset(body, 0, sizeof(body));
    CHECK(pf_log_tail(body, sizeof(body)) > 0);
    CHECK(strstr(body, "tail-one") != NULL);
    CHECK(strstr(body, "tail-two") != NULL);
    pf_log_clear();
    CHECK_INT(port_fs_exists(path), 0);
    CHECK_INT((long long)pf_log_tail(body, sizeof(body)), 0);
    pf_logf("after-clear");
    memset(body, 0, sizeof(body));
    CHECK(pf_log_tail(body, sizeof(body)) > 0);
    CHECK(strstr(body, "after-clear") != NULL);
    CHECK(strstr(body, "tail-one") == NULL);

    /* A tail that starts mid-line drops the partial first line. */
    pf_log_close();
    port_fs_remove(path);
    CHECK_INT(port_fs_write_file_atomic(path, "0123456789\nabcdefghij\n"
                                             "klmnop\n",
                                        strlen("0123456789\nabcdefghij\n"
                                               "klmnop\n")), 0);
    pf_log_tail(body, 12);
    CHECK_STR(body, "klmnop\n");

    /* The file is capped so logging cannot fill the card over months. */
    pf_log_close();
    port_fs_remove(path);
    pf_log_init(path, 1);
    for (i = 0; i < 200; i++) pf_logf("%0400d", i);
    pf_log_close();
    {
        uint32_t size = 0;
        CHECK_INT(port_fs_stat(path, &size, NULL), PF_OK);
        CHECK(size <= 72 * 1024);
    }
    port_fs_remove(path);
    pf_log_set_enabled(0);
}

static void test_hls(void)
{
    char uri[128];
    char out[256];
    int ms = 0;
    PfHlsMedia m;
    const char *master =
        "#EXTM3U\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=480x204\n"
        "video/index.m3u8\n";
    const char *media =
        "#EXTM3U\n"
        "#EXT-X-MAP:URI=\"init.mp4\"\n"
        "#EXTINF:4.000,\n"
        "seg0.m4s\n"
        "#EXTINF:4,\n"
        "seg1.m4s\n";

    CHECK_INT(pf_hls_variant(master, uri, sizeof(uri)), 1);
    CHECK_STR(uri, "video/index.m3u8");
    pf_hls_resolve("http://host:8096/videos/x/master.m3u8", uri, out, sizeof(out));
    CHECK_STR(out, "http://host:8096/videos/x/video/index.m3u8");
    pf_hls_resolve("http://host:8096/videos/x/master.m3u8", "/videos/x/init.mp4",
                   out, sizeof(out));
    CHECK_STR(out, "http://host:8096/videos/x/init.mp4");

    CHECK_INT(pf_hls_media(media, &m), 1);
    CHECK_STR(m.init_uri, "init.mp4");
    CHECK_STR(m.segment_uri, "seg0.m4s");
    CHECK_INT(m.segment_ms, 4000);
    CHECK_INT(m.count, 2);

    CHECK_INT(pf_hls_segment_at(media, 0, uri, sizeof(uri), &ms), 1);
    CHECK_STR(uri, "seg0.m4s");
    CHECK_INT(ms, 4000);
    CHECK_INT(pf_hls_segment_at(media, 1, uri, sizeof(uri), &ms), 1);
    CHECK_STR(uri, "seg1.m4s");
    CHECK_INT(ms, 4000);
    CHECK_INT(pf_hls_segment_at(media, 2, uri, sizeof(uri), &ms), 0);

    pf_hls_resolve("/videos/x/master.m3u8", "main.m3u8?a=1", out, sizeof(out));
    CHECK_STR(out, "/videos/x/main.m3u8?a=1");
    pf_hls_resolve("/videos/x/main.m3u8", "hls1/main/0.mp4?b=2", out, sizeof(out));
    CHECK_STR(out, "/videos/x/hls1/main/0.mp4?b=2");

    {
        char arena[4096];
        PfHlsWindow w;
        const char *lines[] = {
            "#EXTM3U",
            "#EXT-X-MAP:URI=\"init.mp4\"",
            "#EXTINF:3.000,", "seg0.m4s",
            "#EXTINF:3.000,", "seg1.m4s",
            "#EXTINF:3.000,", "seg2.m4s",
            "#EXT-X-ENDLIST"
        };
        size_t i;

        /* Resume at 3.1s: skip seg0, keep seg1/seg2 and the end marker. */
        pf_hls_window_init(&w, arena, sizeof(arena), -1, 3100);
        for (i = 0; i < PF_ARRAY_LEN(lines); i++)
            if (!pf_hls_window_line(&w, lines[i])) break;
        CHECK_INT(w.count, 2);
        CHECK_INT(w.first_index, 1);
        CHECK_INT(w.start_ms, 3000);
        CHECK_INT(w.next_index, 3);
        CHECK_INT(w.end, 1);
        CHECK_STR(w.init_uri, "init.mp4");
        CHECK_STR(pf_hls_window_uri(&w, 0), "seg1.m4s");
        CHECK_STR(pf_hls_window_uri(&w, 1), "seg2.m4s");
        CHECK_INT(w.ms[0], 3000);

        /* Index mode: skip the first two segments. */
        pf_hls_window_init(&w, arena, sizeof(arena), 2, -1);
        for (i = 0; i < PF_ARRAY_LEN(lines); i++)
            if (!pf_hls_window_line(&w, lines[i])) break;
        CHECK_INT(w.count, 1);
        CHECK_INT(w.first_index, 2);
        CHECK_STR(pf_hls_window_uri(&w, 0), "seg2.m4s");
        CHECK_INT(w.end, 1);

        CHECK_INT(pf_hls_has_endlist("#EXT-X-ENDLIST\n"), 1);
        CHECK_INT(pf_hls_has_endlist("#EXTINF:3.000,\n"), 0);
    }
}

static void test_psmf(void)
{
    static uint8_t out[64 * 1024];
    static uint8_t es[1024];
    PfPsmf m;
    PfMp4Track t;
    PfMp4Fragment f;
    size_t len, n = 0, off = 0;
    static const uint8_t nal0[] = { 0x65, 0x11, 0x22, 0x33 };
    static const uint8_t nal1[] = { 0x41, 0x44, 0x55 };
    static const uint8_t nl0[] = { 0, 0, 0, 4, 0x65, 0x11, 0x22, 0x33 };
    static const uint8_t nl1[] = { 0, 0, 0, 3, 0x41, 0x44, 0x55 };
    static const uint8_t sps[] = { 0x67, 0x64, 0x0c, 0x14 };
    static const uint8_t pps[] = { 0x68, 0xee, 0x3c, 0x80 };
    int sectors = 0;

    memset(&t, 0, sizeof(t));
    memset(&f, 0, sizeof(f));
    t.track_id = 1;
    t.timescale = 24000;
    t.width = 64;
    t.height = 32;
    memcpy(t.sps, sps, sizeof(sps));
    t.sps_len = sizeof(sps);
    memcpy(t.pps, pps, sizeof(pps));
    t.pps_len = sizeof(pps);
    f.track_id = 1;
    f.sample_count = 2;
    f.samples[0].data = nl0;
    f.samples[0].size = sizeof(nl0);
    f.samples[0].duration = 1001;
    f.samples[0].keyframe = 1;
    f.samples[1].data = nl1;
    f.samples[1].size = sizeof(nl1);
    f.samples[1].duration = 1001;
    f.samples[1].keyframe = 0;

    CHECK_INT(pf_psmf_begin(&m, out, sizeof(out), 64, 32, 24000), PF_OK);
    CHECK_INT(pf_psmf_fragment(&m, &t, &f), PF_OK);
    CHECK_INT(pf_psmf_frames(&m), 2);
    len = pf_psmf_finish(&m);
    CHECK_INT(len > 0, 1);
    CHECK_STR((const char *)out, "PSMF0014");
    CHECK_INT(out[0x800] << 8 | out[0x801], 0);          /* pack start code */
    CHECK_INT(out[0x802], 1);
    CHECK_INT(out[0x803], 0xba);
    CHECK_INT(out[0x8e], 4);                              /* 64 / 16 */
    CHECK_INT(out[0x8f], 2);                              /* 32 / 16 */
    {
        const uint8_t *ep = out + PF_PSMF_HEADER_SIZE + 14 + 18;
        CHECK_INT(ep[0], 0); CHECK_INT(ep[1], 0);
        CHECK_INT(ep[2], 1); CHECK_INT(ep[3], 0xbf);
        CHECK_INT((ep[22] << 8) | ep[23], 2);             /* GOP entries */
        CHECK_INT(ep[24 + 1], 0x80);                      /* not last */
        CHECK_INT(ep[28 + 1], 0x00);                      /* last entry */
    }
    CHECK_INT((int)(out[12] << 24 | out[13] << 16 | out[14] << 8 | out[15]),
              (int)(len - PF_PSMF_HEADER_SIZE));
    CHECK_INT((len - PF_PSMF_HEADER_SIZE) % PF_PSMF_PACK_SIZE, 0);

    /* Walk the program stream and rebuild the Annex B elementary stream. */
    off = PF_PSMF_HEADER_SIZE;
    while (off + 4 <= len) {
        uint32_t body;
        if (out[off] != 0 || out[off + 1] != 0 || out[off + 2] != 1) break;
        if (out[off + 3] == 0xba) { off += 14; sectors++; continue; }
        body = (uint32_t)(out[off + 4] << 8 | out[off + 5]);
        if (out[off + 3] == 0xe0) {
            size_t hdr = 3;
            if (body >= 3) {
                if (out[off + 7] & 0x80) hdr += 5;
                if (out[off + 7] & 0x40) hdr += 5;
                if (out[off + 7] & 0x01) hdr += 3;    /* PES extension */
                memcpy(es + n, out + off + 6 + hdr, body - hdr);
                n += body - hdr;
            }
        }
        off += 6 + body;
    }
    CHECK_INT(sectors > 0, 1);
    CHECK_INT((int)off, (int)len);
    /* AUD, then the avcC SPS/PPS, then the IDR NAL; next AU = AUD + NAL. */
    CHECK_INT((int)n, 6 + 8 + 8 + 8 + 6 + 7);
    CHECK_INT(memcmp(es, "\0\0\0\1\x09\x10", 6), 0);
    CHECK_INT(es[5], 0x10);                              /* I picture AUD */
    CHECK_INT(memcmp(es + 6, "\0\0\0\1", 4), 0);
    CHECK_INT(es[10], sps[0]);
    CHECK_INT(memcmp(es + 14, "\0\0\0\1", 4), 0);
    CHECK_INT(es[18], pps[0]);
    CHECK_INT(memcmp(es + 22, "\0\0\0\1", 4), 0);
    CHECK_INT(memcmp(es + 26, nal0, sizeof(nal0)), 0);
    CHECK_INT(memcmp(es + 30, "\0\0\0\1\x09\x30", 6), 0);
    CHECK_INT(memcmp(es + 36, "\0\0\0\1", 4), 0);
    CHECK_INT(memcmp(es + 40, nal1, sizeof(nal1)), 0);
}

static void be32_at(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* moof{traf{tfhd,trun}} + mdat with one 16-byte sample.  The trun carries a
 * signed data offset and an explicit sample size, which is exactly the pair
 * that used to wrap in pf_mp4_parse_fragment(). */
static size_t mp4_frag_fixture(uint8_t *b, int32_t data_offset,
                               uint32_t sample_size)
{
    memset(b, 0, 80);
    be32_at(b + 0, 56);  memcpy(b + 4, "moof", 4);
    be32_at(b + 8, 48);  memcpy(b + 12, "traf", 4);
    be32_at(b + 16, 16); memcpy(b + 20, "tfhd", 4);
    be32_at(b + 24, 0);                    /* version/flags */
    be32_at(b + 28, 1);                    /* track id */
    be32_at(b + 32, 24); memcpy(b + 36, "trun", 4);
    be32_at(b + 40, 0x000201);             /* data-offset + sample-size */
    be32_at(b + 44, 1);                    /* sample count */
    be32_at(b + 48, (uint32_t)data_offset);
    be32_at(b + 52, sample_size);
    be32_at(b + 56, 24); memcpy(b + 60, "mdat", 4);
    return 80;
}

static void test_mp4_fragment(void)
{
    uint8_t b[80];
    PfMp4Fragment frag;
    size_t adv = 0, len;

    memset(&frag, 0, sizeof(frag));
    len = mp4_frag_fixture(b, 64, 16);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_OK);
    CHECK_INT(frag.sample_count, 1);
    CHECK_INT(frag.samples[0].size, 16);
    CHECK(frag.samples[0].data == b + 64);
    CHECK_INT((long long)adv, 80);

    /* -1 becomes SIZE_MAX; `data_pos + size` used to wrap back into bounds. */
    len = mp4_frag_fixture(b, -1, 16);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_E_PARSE);
    /* Offset before the start of the buffer. */
    len = mp4_frag_fixture(b, -8, 16);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_E_PARSE);
    /* Offset past the end of the buffer. */
    len = mp4_frag_fixture(b, 4000, 16);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_E_PARSE);
    /* Size that does not fit in the sample's int field. */
    len = mp4_frag_fixture(b, 64, 0xffffffffu);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_E_PARSE);
    len = mp4_frag_fixture(b, 64, 0x7fffffffu);
    CHECK_INT(pf_mp4_parse_fragment(b, len, 1, &frag, &adv), PF_E_PARSE);
}


static void test_streams(void)
{
    static uint8_t buf[64 * 1024];
    static uint8_t sample[1000];
    static uint8_t scratch[2048];
    PfMp4Track t;
    PfMp4Sample s;
    PfVideoStream *v;
    PfVideoStreamSample vm;
    PfAudioStream *a;
    PfAudioStreamSample am;
    const uint8_t *out;
    size_t len;
    int i, busy = 0;

    memset(&t, 0, sizeof(t));
    t.width = 64; t.height = 32; t.timescale = 24000; t.nal_len = 4;
    t.sps_len = 4; memcpy(t.sps, "\x67\x42\x00\x1e", 4);
    t.pps_len = 2; memcpy(t.pps, "\x68\xce", 2);
    v = pf_vstream_init(buf, sizeof(buf), &t);
    CHECK(v != NULL);
    CHECK_INT(v->magic, PF_VSTREAM_MAGIC);
    CHECK_INT(v->width, 64);
    CHECK_INT(v->nal_len, 4);
    memset(sample, 0xAB, sizeof(sample));
    memset(&s, 0, sizeof(s));
    s.data = sample; s.size = sizeof(sample); s.duration = 1001; s.keyframe = 1;
    CHECK_INT(pf_vstream_add(v, &s), PF_OK);
    CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), 1);
    CHECK_INT(len, sizeof(sample));
    CHECK_INT(out[0], 0xAB);
    CHECK_INT(vm.keyframe, 1);
    CHECK_INT(vm.pts_ms, 0);
    /* Presentation time is exact media time.  A 1001-tick frame at 24000 Hz
     * is 41.7 ms; rounding it to 41 ms per frame used to drift the picture
     * away from the audio. */
    v = pf_vstream_init(buf, sizeof(buf), &t);
    CHECK(v != NULL);
    s.keyframe = 0;
    for (i = 0; i < 600; i++) {
        CHECK_INT(pf_vstream_add(v, &s), PF_OK);
        CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), 1);
    }
    CHECK_INT(vm.pts_ms, 599 * 1001 * 1000 / 24000);
    CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), 0);
    pf_vstream_end(v);
    CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), -1);

    /* A network failure must be distinguishable from the end of the film. */
    v = pf_vstream_init(buf, sizeof(buf), &t);
    CHECK(v != NULL);
    pf_vstream_fail(v);
    CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), -3);

    /* Fill the byte ring, prove the producer is refused, then reclaim it. */
    v = pf_vstream_init(buf, sizeof(buf), &t);
    CHECK(v != NULL);
    for (i = 0; i < 100; i++) {
        if (pf_vstream_add(v, &s) != PF_OK) { busy = 1; break; }
    }
    CHECK_INT(busy, 1);
    CHECK_INT(pf_vstream_take(v, scratch, sizeof(scratch), &out, &len, &vm), 1);
    CHECK_INT(pf_vstream_add(v, &s), PF_OK);

    memset(&t, 0, sizeof(t));
    t.sample_rate = 44100; t.channels = 2; t.timescale = 44100;
    t.asc_len = 2; t.asc[0] = 0x12; t.asc[1] = 0x10;
    a = pf_astream_init(buf, sizeof(buf), &t);
    CHECK(a != NULL);
    CHECK_INT(a->magic, PF_ASTREAM_MAGIC);
    memset(&s, 0, sizeof(s));
    s.data = sample; s.size = 100; s.duration = 1024;
    CHECK_INT(pf_astream_add(a, &s), PF_OK);
    CHECK_INT(pf_astream_take(a, scratch, sizeof(scratch), &out, &len, &am), 1);
    CHECK_INT(len, 100);
    pf_astream_end(a);
    CHECK_INT(pf_astream_take(a, scratch, sizeof(scratch), &out, &len, &am), -1);

    /* An interrupted audio stream must not look like a normal end. */
    a = pf_astream_init(buf, sizeof(buf), &t);
    CHECK(a != NULL);
    s.data = sample; s.size = 100; s.duration = 1024;
    CHECK_INT(pf_astream_add(a, &s), PF_OK);
    pf_astream_fail(a);
    CHECK_INT(pf_astream_take(a, scratch, sizeof(scratch), &out, &len, &am), -3);
    CHECK_INT(pf_astream_take(a, scratch, sizeof(scratch), &out, &len, &am), -3);
}

static void test_playback_cache(void)
{
    PfPlaybackCache c;
    char path[300];
    char out[64];
    size_t len = 0;
    const char a[] = "AAAA";
    const char b[] = "BBBBBB";
    pf_strlcpy(path, test_path("playback-cache-test.pak"), sizeof(path));
    port_fs_remove(path);
    CHECK_INT(pf_cache_open(&c, path, 1024 * 1024, "init", 4), 1);
    CHECK_INT(c.fd, -1);
    CHECK_INT(pf_cache_add(&c, a, sizeof(a) - 1, 0, 3000, 0), 1);
    CHECK_INT(c.fd, -1);
    CHECK_INT(pf_cache_add(&c, b, sizeof(b) - 1, 3000, 3000, 1), 1);
    CHECK_INT(c.fd, -1);
    CHECK_INT(c.count, 2);
    CHECK_INT(pf_cache_find(&c, 0), 0);
    CHECK_INT(pf_cache_find(&c, 2999), 0);
    CHECK_INT(pf_cache_find(&c, 3000), 1);
    CHECK_INT(pf_cache_find(&c, 5999), 1);
    CHECK_INT(pf_cache_end_ms(&c), 6000);
    port_fs_close(c.fd);
    c.fd = -1;
    CHECK_INT(pf_cache_reopen(&c), 1);
    memset(out, 0, sizeof(out));
    CHECK_INT(pf_cache_read(&c, 1, out, sizeof(out), &len), 1);
    CHECK_INT(len, sizeof(b) - 1);
    CHECK(memcmp(out, b, sizeof(b) - 1) == 0);
    CHECK_INT(c.fd, -1);
    pf_cache_close(&c, 1);
    CHECK_INT(port_fs_exists(path), 0);

    /* The card file is a rolling window: once full it refuses new segments
     * until the oldest ones are dropped, then wraps around the data area. */
    {
        char s1[10], s2[8], s3[4];
        int read_idx;
        memset(s1, '1', sizeof(s1));
        memset(s2, '2', sizeof(s2));
        memset(s3, '3', sizeof(s3));
        CHECK_INT(pf_cache_open(&c, path, 20, "init", 4), 1);
        CHECK_INT(pf_cache_add(&c, s1, sizeof(s1), 0, 3000, 0), 1);
        CHECK_INT(pf_cache_add(&c, s2, sizeof(s2), 3000, 3000, 1), 1);
        CHECK_INT(pf_cache_room(&c), 2);
        CHECK_INT(pf_cache_add(&c, s3, sizeof(s3), 6000, 3000, 2), 0);
        /* A network fetch can block while playback consumes the cache.
         * Evict consumed segments after the fetch before appending. */
        read_idx = c.count;
        while (read_idx > 0 && pf_cache_room(&c) < sizeof(s3)) {
            pf_cache_drop(&c, 1);
            read_idx--;
        }
        CHECK_INT(pf_cache_room(&c), 12);
        CHECK_INT(pf_cache_add(&c, s3, sizeof(s3), 6000, 3000, 2), 1);
        CHECK_INT(read_idx, 1);
        CHECK_INT(c.count, 2);
        CHECK_INT(pf_cache_start_ms(&c), 3000);
        CHECK_INT(pf_cache_end_ms(&c), 9000);
        CHECK_INT(pf_cache_find(&c, 0), -1);
        CHECK_INT(pf_cache_find(&c, 3000), 0);
        CHECK_INT(pf_cache_find(&c, 6000), 1);
        memset(out, 0, sizeof(out));
        CHECK_INT(pf_cache_read(&c, 1, out, sizeof(out), &len), 1);
        CHECK_INT(len, sizeof(s3));
        CHECK(memcmp(out, s3, sizeof(s3)) == 0);
        pf_cache_close(&c, 1);
    }

    /* A segment bigger than the bounded SD read chunk, wrapped around the end
     * of the data area, still reads back intact. */
    {
        static uint8_t big[300 * 1024];
        static uint8_t mid[200 * 1024];
        static uint8_t back[300 * 1024];
        size_t i;
        for (i = 0; i < sizeof(big); i++) big[i] = (uint8_t)(i * 7u);
        for (i = 0; i < sizeof(mid); i++) mid[i] = (uint8_t)(i + 3u);
        CHECK_INT(pf_cache_open(&c, path, 512 * 1024, "init", 4), 1);
        CHECK_INT(pf_cache_add(&c, big, sizeof(big), 0, 3000, 0), 1);
        CHECK_INT(pf_cache_add(&c, mid, sizeof(mid), 3000, 3000, 1), 1);
        pf_cache_drop(&c, 1);
        CHECK_INT(pf_cache_add(&c, big, sizeof(big), 6000, 3000, 2), 1);
        memset(back, 0, sizeof(back));
        CHECK_INT(pf_cache_read(&c, 1, back, sizeof(back), &len), 1);
        CHECK_INT((int)len, (int)sizeof(big));
        CHECK(memcmp(back, big, sizeof(big)) == 0);
        pf_cache_close(&c, 1);
    }

    CHECK_STR(settings_buffer_name(PF_BUFFER_RAM), "RAM");
    CHECK_STR(settings_buffer_name(PF_BUFFER_SD), "SD card");
}

static void test_settings(void)
{
    Settings s, t;
    const char *path = test_path("settings-test.txt");
    settings_defaults(&s);
    settings_ensure_device_id(&s);
    CHECK(strlen(s.device_id) > 0);
    pf_strlcpy(s.conn.host, "10.0.0.5", sizeof(s.conn.host));
    s.conn.port = 8097;
    pf_strlcpy(s.token, "secret-token", sizeof(s.token));
    s.remember_password = 0;
    pf_strlcpy(s.conn.password, "hunter2", sizeof(s.conn.password));
    s.theme = PF_THEME_CONTRAST;
    s.ui_size = 1;
    s.library_titles = 0;
    s.library_view = 1;
    s.logging = 1;
    s.debug_overlay = 1;
    s.home_nextup = 0;
    s.bitrate_kbps = 1500;
    s.cache_mb = 512;
    s.video_buffer = PF_BUFFER_SD;
    s.video_cache_mb = 1024;
    s.button_repeat_ms = 150;
    s.sub_render = PF_SUB_RENDER_LOCAL;
    s.sub_size = PF_SUB_SIZE_HUGE;
    s.sub_position = PF_SUB_POS_TOP;
    s.sub_outline = 0;
    s.sub_background = 1;
    s.sub_delay_ms = -500;
    s.audio_boost_db = 18;
    s.network_profile = 3;
    CHECK_INT(settings_save(&s, path), PF_OK);
    settings_defaults(&t);
    CHECK_INT(settings_load(&t, path), PF_OK);
    CHECK_STR(t.conn.host, "10.0.0.5");
    CHECK_INT(t.conn.port, 8097);
    CHECK_STR(t.token, "secret-token");
    CHECK_STR(t.conn.password, "");
    CHECK_INT(t.remember_password, 0);
    CHECK_INT(t.theme, PF_THEME_CONTRAST);
    CHECK_INT(t.ui_size, 1);
    CHECK_INT(t.library_titles, 0);
    CHECK_INT(t.library_view, 1);
    CHECK_INT(t.logging, 1);
    CHECK_INT(t.debug_overlay, 1);
    CHECK_INT(t.home_nextup, 0);
    CHECK_INT(t.bitrate_kbps, 1500);
    CHECK_INT(t.cache_mb, 512);
    CHECK(settings_find_index(&settings_poster_caches, 512) >= 0);
    CHECK_INT(t.video_buffer, PF_BUFFER_SD);
    CHECK_INT(t.video_cache_mb, 1024);
    CHECK_INT(t.button_repeat_ms, 150);
    CHECK_INT(t.sub_render, PF_SUB_RENDER_LOCAL);
    CHECK_INT(t.sub_size, PF_SUB_SIZE_HUGE);
    CHECK_INT(t.sub_position, PF_SUB_POS_TOP);
    CHECK_INT(t.sub_outline, 0);
    CHECK_INT(t.sub_background, 1);
    CHECK_INT(t.sub_delay_ms, -500);
    CHECK_INT(t.audio_boost_db, 18);
    CHECK_INT(t.network_profile, 3);
    CHECK_STR(t.device_id, s.device_id);

    s.remember_password = 1;
    pf_strlcpy(s.conn.password, "hunter2", sizeof(s.conn.password));
    CHECK_INT(settings_save(&s, path), PF_OK);
    CHECK_INT(settings_load(&t, path), PF_OK);
    CHECK_STR(t.conn.password, "hunter2");
    CHECK_STR(settings_theme_name(PF_THEME_MIDNIGHT), "Midnight");
    CHECK_STR(settings_sort_name(PF_SORT_DATE), "Date added");
    CHECK_STR(settings_filter_name(PF_FILTER_FAVORITES), "Favourites");
    CHECK_STR(settings_sub_render_name(PF_SUB_RENDER_LOCAL), "Local render");
    CHECK_STR(settings_sub_size_name(PF_SUB_SIZE_HUGE), "Huge");
    CHECK_STR(settings_sub_pos_name(PF_SUB_POS_TOP), "Top");
    CHECK_STR(settings_boost_name(0), "Off");
    CHECK_STR(settings_boost_name(6), "+6 dB");
    CHECK_STR(settings_boost_name(18), "+18 dB");

    /* The local style follows the render mode. */
    t.sub_render = PF_SUB_RENDER_LOCAL;
    CHECK_INT(settings_sub_style_shown(&t), 1);
    t.sub_render = PF_SUB_RENDER_SERVER;
    CHECK_INT(settings_sub_style_shown(&t), 0);

    /* Recent searches: trimmed, de-duplicated case-insensitively, newest
     * first, and saved with the rest of the preferences. */
    settings_defaults(&t);
    CHECK_INT(settings_recent_search_add(&t, "  night  "), 1);
    CHECK_STR(t.recent_searches[0], "night");
    CHECK_INT(settings_recent_search_add(&t, "light"), 1);
    CHECK_STR(t.recent_searches[0], "light");
    CHECK_STR(t.recent_searches[1], "night");
    CHECK_INT(settings_recent_search_add(&t, "NIGHT"), 1);
    CHECK_STR(t.recent_searches[0], "NIGHT");
    CHECK_STR(t.recent_searches[1], "light");
    CHECK_INT(settings_recent_search_add(&t, "   "), 0);
    CHECK_INT(settings_recent_search_add(&t, "NIGHT"), 0);
    CHECK_INT(settings_recent_search_add(&t, "one"), 1);
    CHECK_INT(settings_recent_search_add(&t, "two"), 1);
    CHECK_INT(settings_recent_search_add(&t, "three"), 1);
    CHECK_INT(settings_recent_search_add(&t, "four"), 1);
    CHECK_STR(t.recent_searches[0], "four");
    CHECK_STR(t.recent_searches[PF_RECENT_SEARCHES - 1], "NIGHT");
    CHECK_INT(settings_save(&t, path), PF_OK);
    settings_defaults(&s);
    CHECK_INT(settings_load(&s, path), PF_OK);
    CHECK_STR(s.recent_searches[0], "four");
    CHECK_STR(s.recent_searches[PF_RECENT_SEARCHES - 1], "NIGHT");
    settings_recent_search_clear(&s);
    CHECK_STR(s.recent_searches[0], "");
    /* Autoplay and per-language subtitle styles (PLY-11). */
    s.autoplay_next = 1;
    {
        char key[16];
        settings_sub_profile_key("EN", key, sizeof(key));
        CHECK_STR(key, "en");
        settings_sub_profile_store(&s, key, 300, PF_SUB_SIZE_LARGE);
        settings_sub_profile_key("", key, sizeof(key));
        CHECK_STR(key, "und");
        settings_sub_profile_store(&s, key, 0, PF_SUB_SIZE_SMALL);
    }
    CHECK_INT(settings_save(&s, path), PF_OK);
    CHECK_INT(settings_load(&t, path), PF_OK);
    CHECK_INT(t.autoplay_next, 1);
    {
        int delay = 0, size = 0;
        CHECK_INT(settings_sub_profile_lookup(&t, "en", &delay, &size), 1);
        CHECK_INT(delay, 300);
        CHECK_INT(size, PF_SUB_SIZE_LARGE);
        CHECK_INT(settings_sub_profile_lookup(&t, "und", &delay, &size), 1);
        CHECK_INT(size, PF_SUB_SIZE_SMALL);
        CHECK_INT(settings_sub_profile_lookup(&t, "jpn", &delay, &size), 0);
    }

    /* Per-library Home visibility lists: defaults, independent recent
     * toggles, re-showing and persistence. */
    settings_defaults(&s);
    settings_defaults(&t);
    CHECK_INT(settings_library_visible(&s, "lib-movies"), 1);
    CHECK_INT(settings_library_recent_shown(&s, "lib-movies"), 1);
    settings_library_set_visible(&s, "lib-shows", 0);
    CHECK_INT(settings_library_visible(&s, "lib-shows"), 0);
    CHECK_INT(settings_library_recent_shown(&s, "lib-shows"), 0);
    CHECK_INT(settings_library_visible(&s, "lib-movies"), 1);
    settings_library_set_recent(&s, "lib-movies", 0);
    CHECK_INT(settings_library_visible(&s, "lib-movies"), 1);
    CHECK_INT(settings_library_recent_shown(&s, "lib-movies"), 0);
    settings_library_set_visible(&s, "lib-shows", 1);
    CHECK_INT(settings_library_visible(&s, "lib-shows"), 1);
    CHECK_INT(settings_library_recent_shown(&s, "lib-shows"), 1);
    settings_library_set_visible(&s, "lib-shows", 0);
    CHECK_INT(settings_save(&s, path), PF_OK);
    CHECK_INT(settings_load(&t, path), PF_OK);
    CHECK_INT(settings_library_visible(&t, "lib-shows"), 0);
    CHECK_INT(settings_library_recent_shown(&t, "lib-shows"), 0);
    CHECK_INT(settings_library_recent_shown(&t, "lib-movies"), 0);
    CHECK_INT(settings_library_visible(&t, "lib-movies"), 1);
    settings_library_set_recent(&t, "lib-movies", 1);
    CHECK_INT(settings_library_recent_shown(&t, "lib-movies"), 1);
    settings_library_set_visible(&t, "lib-shows", 1);
    CHECK_INT(settings_library_visible(&t, "lib-shows"), 1);
    CHECK_INT(settings_library_recent_shown(&t, "lib-shows"), 1);

    /* A changed server library list prunes stale ids and frees slots. */
    settings_defaults(&s);
    settings_library_set_visible(&s, "old-library", 0);
    settings_library_set_visible(&s, "lib-shows", 0);
    settings_library_set_recent(&s, "old-recent", 0);
    settings_library_set_recent(&s, "lib-movies", 0);
    {
        const char *ids[] = { "lib-movies", "lib-shows" };
        settings_library_prune(&s, ids, 2);
    }
    CHECK_INT(settings_library_visible(&s, "old-library"), 1);
    CHECK_INT(settings_library_recent_shown(&s, "old-recent"), 1);
    CHECK_INT(settings_library_visible(&s, "lib-shows"), 0);
    CHECK_INT(settings_library_recent_shown(&s, "lib-movies"), 0);
    CHECK_INT(s.hidden_libraries[1][0], 0);
    CHECK_INT(s.hidden_recent_libraries[1][0], 0);
    settings_library_set_visible(&s, "new-library", 0);
    CHECK_INT(settings_library_visible(&s, "new-library"), 0);
}

static void test_subtitles(void)
{    PfSubtitle st;
    const char *srt =
        "1\r\n"
        "00:00:01,000 --> 00:00:03,500\r\n"
        "Hello <i>world</i>\r\n"
        "\r\n"
        "2\r\n"
        "00:00:04,000 --> 00:00:06,000\r\n"
        "Second \\Nline\r\n"
        " with {\\an8}style\r\n"
        "\r\n";
    const char *vtt =
        "WEBVTT\n\n"
        "intro\n"
        "00:01.000 --> 00:02.500\n"
        "Hi &amp; bye\n\n";
    ItemDetail d;
    int text = 0;

    pf_subtitle_init(&st);
    CHECK_INT(pf_subtitle_parse(&st, srt, strlen(srt)), PF_OK);
    CHECK_INT(st.count, 2);
    CHECK_STR(pf_subtitle_active(&st, 2000, 0), "Hello world");
    CHECK(pf_subtitle_active(&st, 500, 0) == NULL);
    CHECK(pf_subtitle_active(&st, 3500, 0) == NULL);
    CHECK_STR(pf_subtitle_active(&st, 4500, 0), "Second \nline\nwith style");
    /* Positive delay shows the cue later, negative earlier. */
    CHECK(pf_subtitle_active(&st, 1000, 500) == NULL);
    CHECK_STR(pf_subtitle_active(&st, 1500, 500), "Hello world");
    CHECK_STR(pf_subtitle_active(&st, 900, -200), "Hello world");
    pf_subtitle_free(&st);
    CHECK_INT(st.count, 0);

    CHECK_INT(pf_subtitle_parse(&st, vtt, strlen(vtt)), PF_OK);
    CHECK_INT(st.count, 1);
    CHECK_STR(pf_subtitle_active(&st, 1500, 0), "Hi & bye");
    pf_subtitle_free(&st);

    {
        const char *colored =
            "1\n"
            "00:00:01,000 --> 00:00:03,000\n"
            "{\\c&H0000FF&}red{\\c} white\n"
            "<font color=\"#00ff00\">green</font>\n\n";
        CHECK_INT(pf_subtitle_parse(&st, colored, strlen(colored)), PF_OK);
        CHECK_STR(pf_subtitle_active(&st, 2000, 0), "red white\ngreen");
        CHECK(st.style != NULL);
        CHECK_INT(st.palette_count, 3);
        CHECK_INT(st.palette[1], 0xF800);     /* red */
        CHECK_INT(st.palette[2], 0x07E0);     /* green */
        CHECK_INT(st.style[0], 1);            /* "red" */
        CHECK_INT(st.style[3], 0);            /* default after {\c} */
        CHECK_INT(st.style[10], 2);           /* "green" */
        pf_subtitle_free(&st);
    }
    {
        /* Rich ASS styling: bold/italic/underline bits and \anN placement. */
        const char *rich =
            "1\n"
            "00:00:01,000 --> 00:00:03,000\n"
            "{\\b1\\i1\\u1}styled{\\r} plain\n"
            "\n"
            "2\n"
            "00:00:04,000 --> 00:00:06,000\n"
            "{\\an8}top text\n\n";
        int i, bold = 0, italic = 0, underline = 0;
        CHECK_INT(pf_subtitle_parse(&st, rich, strlen(rich)), PF_OK);
        CHECK_STR(pf_subtitle_active(&st, 2000, 0), "styled plain");
        CHECK_STR(pf_subtitle_active(&st, 5000, 0), "top text");
        CHECK_INT(pf_subtitle_active_align(&st, 2000, 0), PF_SUB_ALIGN_DEFAULT);
        CHECK_INT(pf_subtitle_active_align(&st, 5000, 0), PF_SUB_ALIGN_TOP);
        CHECK(st.style != NULL);
        if (st.style) {
            for (i = 0; i < 6; i++) {
                if (st.style[i] & PF_STYLE_BOLD) bold = 1;
                if (st.style[i] & PF_STYLE_ITALIC) italic = 1;
                if (st.style[i] & PF_STYLE_UNDERLINE) underline = 1;
            }
            CHECK_INT(bold, 1);
            CHECK_INT(italic, 1);
            CHECK_INT(underline, 1);
            CHECK_INT(st.style[7], 0);        /* after {\r} */
        }
        pf_subtitle_free(&st);
    }
    {
        /* Windows-1251 SRT, as older Jellyfin versions could return it. */
        const char cp1251[] =
            "1\n00:00:01,000 --> 00:00:03,000\n"
            "\xCF\xF0\xE8\xE2\xE5\xF2\n\n";
        CHECK_INT(pf_subtitle_parse(&st, cp1251, sizeof(cp1251) - 1), PF_OK);
        CHECK_STR(pf_subtitle_active(&st, 2000, 0), "Привет");
        pf_subtitle_free(&st);
    }
    {
        /* Worst case for the CP1251 -> UTF-8 conversion: 0x82 maps to U+201A
         * (three bytes), so the output is three times the input.  The old
         * `len * 2 + 1` allocation overflowed here. */
        char body[1600];
        int n = snprintf(body, sizeof(body),
                         "1\n00:00:01,000 --> 00:00:03,000\n");
        const char *active;
        memset(body + n, 0x82, 1000);
        n += 1000;
        body[n++] = '\n';
        body[n++] = '\n';
        CHECK_INT(pf_subtitle_parse(&st, body, (size_t)n), PF_OK);
        active = pf_subtitle_active(&st, 2000, 0);
        CHECK(active != NULL);
        if (active) CHECK_INT((long long)strlen(active), 3000);
        pf_subtitle_free(&st);
    }
    {
        const char *notes =
            "1\n00:00:01,000 --> 00:00:03,000\n"
            "\xE2\x99\xAA \xE2\x99\xAB \xE2\x98\xBA\n\n";
        CHECK_INT(pf_subtitle_parse(&st, notes, strlen(notes)), PF_OK);
        CHECK_STR(pf_subtitle_active(&st, 2000, 0), "♪ ♫ ☺");
        pf_subtitle_free(&st);
    }

    CHECK_INT(pf_subtitle_parse(&st, "no cues here", 12), PF_E_PARSE);
    CHECK_INT(st.count, 0);
    pf_subtitle_free(&st);

    memset(&d, 0, sizeof(d));
    d.track_count = 2;
    d.tracks[0].type = 1;
    d.tracks[0].index = 2;
    pf_strlcpy(d.tracks[0].codec, "pgssub", sizeof(d.tracks[0].codec));
    d.tracks[1].type = 1;
    d.tracks[1].index = 3;
    d.tracks[1].language[0] = 'e';
    d.tracks[1].language[1] = 'n';
    d.tracks[1].language[2] = 'g';
    pf_strlcpy(d.tracks[1].codec, "subrip", sizeof(d.tracks[1].codec));
    CHECK_INT(detail_sub_stream_index(&d, "", &text), 3);
    CHECK_INT(text, 1);
    text = 0;
    CHECK_INT(detail_sub_stream_index(&d, "eng", &text), 3);
    CHECK_INT(text, 1);
    CHECK_INT(detail_sub_stream_index(&d, "off", &text), -1);
    CHECK_INT(track_is_text_subtitle(&d.tracks[0]), 0);
    CHECK_INT(track_is_text_subtitle(&d.tracks[1]), 1);
}

static void test_cyrillic(void)
{
    /* "Привет" in UTF-8. */
    const char *privet = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
    CHECK(text_width(privet, 1) > 0);
    CHECK(text_width(privet, 2) > text_width(privet, 1));
    CHECK(font_has_glyph(0x0410));               /* А */
    CHECK(font_has_glyph(0x0440));               /* р */
    CHECK(font_has_glyph(0x266A));               /* musical note */
    CHECK(font_has_glyph(0x263A));               /* white smiling face */
    CHECK(font_has_glyph(0x2605));               /* black star */
}

static void test_json(void)
{
    static uint8_t mem[8192];
    PfArena a;
    PfJson *root = NULL;
    const char *src =
        "{\"Items\":[{\"Name\":\"Caf\\u00e9 \\\"One\\\"\",\"N\":3,\"F\":true,"
        "\"U\":null}],\"Total\":2}";
    pf_arena_init(&a, mem, sizeof(mem));
    CHECK_INT(pf_json_parse(src, strlen(src), &a, &root), 0);
    CHECK(root != NULL);
    CHECK_STR(pf_json_str(pf_json_get(pf_json_at(pf_json_get(root, "Items"), 0), "Name"), ""),
              "Café \"One\"");
    CHECK_INT(pf_json_int(pf_json_get(pf_json_at(pf_json_get(root, "Items"), 0), "N"), 0), 3);
    CHECK_INT(pf_json_bool(pf_json_get(pf_json_at(pf_json_get(root, "Items"), 0), "F"), 0), 1);
    CHECK_INT(pf_json_count(pf_json_get(root, "Items")), 1);
    CHECK_INT(pf_json_int(pf_json_get(root, "Total"), 0), 2);

    {
        const char *bad = "{\"a\":1} extra";
        CHECK(pf_json_parse(bad, strlen(bad), &a, &root) == PF_E_PARSE);
        bad = "{\"a\":[1,2}";
        CHECK(pf_json_parse(bad, strlen(bad), &a, &root) == PF_E_PARSE);
        bad = "\"unterminated";
        CHECK(pf_json_parse(bad, strlen(bad), &a, &root) == PF_E_PARSE);
    }
    {
        static uint8_t tiny[64];
        PfArena ta;
        const char *big = "\"0123456789012345678901234567890123456789\"";
        pf_arena_init(&ta, tiny, sizeof(tiny));
        CHECK(pf_json_parse(big, strlen(big), &ta, &root) == PF_E_MEM);
        CHECK(ta.failed);
    }
    {
        const char *uni = "\"\\ud83d\\ude00\"";
        PfArena ua;
        static uint8_t umem[128];
        pf_arena_init(&ua, umem, sizeof(umem));
        CHECK(pf_json_parse(uni, strlen(uni), &ua, &root) == PF_OK);
        CHECK_INT((long long)strlen(pf_json_str(root, "")), 4);
    }

    /* Integer fast path: around 2^31 and 2^53, plus negatives.  2^53+1 rounds
     * to the nearest even double, exactly as strtod did before. */
    {
        static const struct { const char *text; long long want; } ints[] = {
            { "0", 0 },
            { "-0", 0 },
            { "2147483647", 2147483647LL },
            { "2147483648", 2147483648LL },
            { "-2147483648", -2147483648LL },
            { "-2147483649", -2147483649LL },
            { "9007199254740992", 9007199254740992LL },
            { "-9007199254740992", -9007199254740992LL },
            { "9007199254740993", 9007199254740992LL },
        };
        size_t i;
        for (i = 0; i < PF_ARRAY_LEN(ints); i++) {
            CHECK_INT(pf_json_parse(ints[i].text, strlen(ints[i].text), &a, &root),
                      PF_OK);
            CHECK_INT(pf_json_int(root, -1), ints[i].want);
            CHECK_INT(pf_json_ll(root, -1), ints[i].want);
        }
    }

    /* Fractions and exponents take the strtod fallback. */
    {
        static const struct { const char *text; double want; } dbl[] = {
            { "1.5", 1.5 },
            { "-1.5", -1.5 },
            { "1e3", 1000.0 },
            { "1E+3", 1000.0 },
            { "2.5e-2", 0.025 },
            { "-0.0", 0.0 },
        };
        size_t i;
        for (i = 0; i < PF_ARRAY_LEN(dbl); i++) {
            CHECK_INT(pf_json_parse(dbl[i].text, strlen(dbl[i].text), &a, &root),
                      PF_OK);
            CHECK(pf_json_double(root, 0.0) == dbl[i].want);
        }
    }

    /* Out-of-range doubles clamp instead of hitting undefined integer casts. */
    {
        CHECK_INT(pf_json_parse("1e999", 5, &a, &root), PF_OK);
        CHECK(pf_json_double(root, 0.0) > 1.0e308);
        CHECK_INT(pf_json_int(root, 0), LLONG_MAX);
        CHECK_INT(pf_json_ll(root, 0), LLONG_MAX);
        CHECK_INT(pf_json_parse("-1e999", 6, &a, &root), PF_OK);
        CHECK(pf_json_double(root, 0.0) < -1.0e308);
        CHECK_INT(pf_json_int(root, 0), LLONG_MIN);
    }

    /* A 100-digit integer is far past the fast path but must still parse. */
    {
        char digits[101];
        double v;
        int i;
        for (i = 0; i < 100; i++) digits[i] = (i == 0) ? '1' : '0';
        digits[100] = 0;
        CHECK_INT(pf_json_parse(digits, 100, &a, &root), PF_OK);
        v = pf_json_double(root, 0.0);
        CHECK(v >= 1.0e99 && v <= 1.01e99);
        CHECK_INT(pf_json_int(root, 0), LLONG_MAX);
    }

    /* Grammar is strict JSON: no leading '+', no leading zeros, no bare '-',
     * no inf/nan, no dangling decimal point or exponent. */
    {
        static const char *bad[] = {
            "+1", "01", "-", "1.", ".5", "1e", "1e+", "-inf", "inf", "nan",
            "--1", "1+2"
        };
        size_t i;
        for (i = 0; i < PF_ARRAY_LEN(bad); i++)
            CHECK_INT(pf_json_parse(bad[i], strlen(bad[i]), &a, &root),
                      PF_E_PARSE);
    }
}

static void test_prefs(void)
{
    PfPrefs p, q;
    const char *path = test_path("prefs-test.txt");
    pf_prefs_clear(&p);
    pf_prefs_set(&p, "alpha", "one");
    pf_prefs_set(&p, "beta", "two = with equals");
    pf_prefs_set_int(&p, "gamma", 42);
    CHECK_INT(pf_prefs_save(&p, path), PF_OK);
    pf_prefs_clear(&q);
    CHECK_INT(pf_prefs_load(&q, path), PF_OK);
    CHECK_STR(pf_prefs_get(&q, "alpha", ""), "one");
    CHECK_STR(pf_prefs_get(&q, "beta", ""), "two = with equals");
    CHECK_INT(pf_prefs_get_int(&q, "gamma", 0), 42);
    CHECK_STR(pf_prefs_get(&q, "missing", "default"), "default");
    CHECK_INT(pf_prefs_save(&q, test_path("no/such/dir/x.txt")), PF_E_IO);

    {
        PfPrefs z;
        const char *text = "# comment\n  key = \"quoted\"  \nother=1\nnoequals\n";
        pf_prefs_clear(&z);
        pf_prefs_parse(&z, text, strlen(text));
        CHECK_STR(pf_prefs_get(&z, "key", ""), "quoted");
        CHECK_STR(pf_prefs_get(&z, "other", ""), "1");
        CHECK_INT(pf_prefs_get_int(&z, "other", 0), 1);
    }
}

static void test_config(void)
{
    PfConnConfig c;
    pf_conn_defaults(&c);
    CHECK_INT(pf_conn_set_url(&c, "http://192.168.1.5:8096/jelly/"), PF_OK);
    CHECK_STR(c.host, "192.168.1.5");
    CHECK_INT(c.port, 8096);
    CHECK_STR(c.base_path, "/jelly");
    CHECK_INT(c.tls, 0);

    pf_conn_defaults(&c);
    CHECK_INT(pf_conn_set_url(&c, "192.168.0.9"), PF_OK);
    CHECK_INT(c.port, 8096);
    CHECK_STR(c.base_path, "");

    CHECK_INT(pf_conn_set_url(&c, "host.local:9000"), PF_OK);
    CHECK_INT(c.port, 9000);
    CHECK_STR(c.host, "host.local");

    pf_conn_defaults(&c);
    CHECK_INT(pf_conn_set_url(&c, "https://secure.example"), PF_OK);
    CHECK_INT(c.tls, 1);
    CHECK_INT(c.port, 443);
    {
        char base[128];
        pf_conn_base_url(&c, base, sizeof(base));
        CHECK_STR(base, "https://secure.example:443");
    }

    pf_conn_defaults(&c);
    CHECK_INT(pf_conn_set_url(&c, "https://secure.example:8443/api"), PF_OK);
    CHECK_INT(c.tls, 1);
    CHECK_INT(c.port, 8443);
    CHECK_STR(c.base_path, "/api");

    {
        PfPrefs p;
        PfConnConfig back;
        pf_prefs_clear(&p);
        pf_conn_to_prefs(&c, &p, 1);
        pf_conn_from_prefs(&back, &p);
        CHECK_INT(back.tls, 1);
        CHECK_INT(back.port, 8443);
        CHECK_STR(back.host, "secure.example");
        CHECK_STR(back.base_path, "/api");
    }

    pf_conn_defaults(&c);
    CHECK_INT(pf_conn_set_url(&c, "http://[::1]:9001"), PF_OK);
    CHECK_STR(c.host, "::1");
    CHECK_INT(c.port, 9001);

    CHECK(pf_conn_set_url(&c, "http://host:99999") == PF_E_PARSE);
    CHECK(pf_conn_set_url(&c, "") == PF_E_ARG);

    {
        char base[128], path[128];
        pf_conn_defaults(&c);
        pf_conn_set_url(&c, "http://media:8096/jf");
        pf_conn_base_url(&c, base, sizeof(base));
        CHECK_STR(base, "http://media:8096/jf");
        pf_conn_path(&c, "/Users/x/Views", path, sizeof(path));
        CHECK_STR(path, "/jf/Users/x/Views");
    }
}

static void test_connfile(void)
{
    PfConnConfig c;
    const char *path = test_path("jellyfin-test.txt");
    const char *text =
        "# test\n"
        "host=192.168.7.7\n"
        "port=8097\n"
        "user=alice\n"
        "password=s3cret\n"
        "device_name=Test PSP\n";
    int found = 0;
    CHECK_INT(port_fs_write_file_atomic(path, text, strlen(text)), 0);
    CHECK_INT(pf_conn_load_file(&c, path, &found), PF_OK);
    CHECK_INT(found, 1);
    CHECK_STR(c.host, "192.168.7.7");
    CHECK_INT(c.port, 8097);
    CHECK_STR(c.user, "alice");
    CHECK_STR(c.password, "s3cret");
    CHECK_STR(c.device_name, "Test PSP");
    CHECK_INT(pf_conn_load_file(&c, test_path("missing.txt"), &found), PF_E_NOTFOUND);
    CHECK_INT(found, 0);

    {
        PfPrefs p;
        pf_prefs_clear(&p);
        pf_conn_defaults(&c);
        pf_strlcpy(c.host, "h", sizeof(c.host));
        pf_strlcpy(c.password, "pw", sizeof(c.password));
        c.port = 9000;
        pf_conn_to_prefs(&c, &p, 0);
        CHECK_STR(pf_prefs_get(&p, "password", "x"), "");
        pf_conn_to_prefs(&c, &p, 1);
        CHECK_STR(pf_prefs_get(&p, "password", ""), "pw");
    }
}

static void test_profile(void)
{
    Settings s;
    PfDeviceProfile p;
    char json[4096];
    PfArena a;
    static uint8_t mem[8192];
    PfJson *root = NULL;
    PfJson *tp, *cp, *cond;
    settings_defaults(&s);
    s.bitrate_kbps = 2000;
    pf_device_profile_default(&p, &s);
    CHECK_INT(p.max_width, 480);
    CHECK_INT(p.max_height, 272);
    CHECK_INT(p.max_bitrate, 2000000);
    CHECK_INT(p.audio_rate, 44100);
    CHECK_INT(p.audio_channels, 2);
    CHECK_INT(pf_device_profile_json(&p, json, sizeof(json)) > 100, 1);
    pf_arena_init(&a, mem, sizeof(mem));
    CHECK_INT(pf_json_parse(json, strlen(json), &a, &root), PF_OK);
    CHECK_INT(pf_json_int(pf_json_get(root, "MaxStreamingBitrate"), 0), 2000000);
    tp = pf_json_at(pf_json_get(root, "TranscodingProfiles"), 0);
    CHECK_STR(pf_json_str(pf_json_get(tp, "Protocol"), ""), "hls");
    CHECK_STR(pf_json_str(pf_json_get(tp, "Container"), ""), "mp4");
    CHECK_STR(pf_json_str(pf_json_get(tp, "VideoCodec"), ""), "h264");
    CHECK_STR(pf_json_str(pf_json_get(tp, "AudioCodec"), ""), "aac");
    cp = pf_json_at(pf_json_get(root, "CodecProfiles"), 0);
    cond = pf_json_at(pf_json_get(cp, "Conditions"), 0);
    CHECK(strstr(pf_json_str(pf_json_get(cond, "Value"), ""), "baseline") != NULL);
    /* The PSP decoder cannot play HE-AAC; keep Jellyfin from stream-copying it. */
    cp = pf_json_at(pf_json_get(root, "CodecProfiles"), 1);
    CHECK_STR(pf_json_str(pf_json_get(cp, "Type"), ""), "VideoAudio");
    cond = pf_json_at(pf_json_get(cp, "Conditions"), 0);
    CHECK_STR(pf_json_str(pf_json_get(cond, "Property"), ""), "AudioProfile");
    CHECK_STR(pf_json_str(pf_json_get(cond, "Condition"), ""), "NotEquals");
    CHECK_STR(pf_json_str(pf_json_get(cond, "Value"), ""), "HE-AAC");
    CHECK_INT(pf_json_count(pf_json_get(root, "SubtitleProfiles")), 4);
    CHECK(strstr(json, "pgssub") == NULL);
    CHECK(strstr(json, "44100") != NULL);
    CHECK_INT(PF_PLAYBACK_AVAILABLE, 1);

    {
        ApiCtx ctx;
        Item it;
        PfPlaybackReport rep;
        char path[300], body[5000];
        memset(&ctx, 0, sizeof(ctx));
        pf_conn_defaults(&ctx.conn);
        pf_conn_set_url(&ctx.conn, "http://h:8096");
        pf_strlcpy(ctx.session.user_id, "u1", sizeof(ctx.session.user_id));
        memset(&it, 0, sizeof(it));
        pf_strlcpy(it.id, "abc", sizeof(it.id));
        pf_playback_info_path(&ctx, "abc", path, sizeof(path));
        CHECK_STR(path, "/Items/abc/PlaybackInfo");
        pf_playback_report_path(&ctx, 0, path, sizeof(path));
        CHECK_STR(path, "/Sessions/Playing");
        pf_playback_report_path(&ctx, 2, path, sizeof(path));
        CHECK_STR(path, "/Sessions/Playing/Stopped");
        pf_active_encoding_path(&ctx, "ps1", path, sizeof(path));
        CHECK(strstr(path, "/Videos/ActiveEncodings") != NULL);
        CHECK(strstr(path, "playSessionId=ps1") != NULL);
        CHECK(pf_playback_info_body(&p, &ctx, &it, "src", "ps1", 123, -2, -2, body, sizeof(body)) > 0);
        CHECK(strstr(body, "\"DeviceProfile\"") != NULL);
        CHECK(strstr(body, "\"StartTimeTicks\":123") != NULL);
        CHECK(strstr(body, "\"AllowAudioStreamCopy\":false") != NULL);

        memset(&rep, 0, sizeof(rep));
        rep.kind = 1;
        pf_strlcpy(rep.item_id, "abc", sizeof(rep.item_id));
        pf_strlcpy(rep.media_source_id, "src", sizeof(rep.media_source_id));
        pf_strlcpy(rep.play_session_id, "ps1", sizeof(rep.play_session_id));
        rep.position_ticks = 456;
        rep.start_time_ticks = 1230000000;
        rep.audio_stream = 1;
        rep.sub_stream = -1;
        CHECK(pf_playback_report_body(&rep, body, sizeof(body)) > 0);
        CHECK(strstr(body, "\"ItemId\":\"abc\"") != NULL);
        CHECK(strstr(body, "\"MediaSourceId\":\"src\"") != NULL);
        CHECK(strstr(body, "\"PlaySessionId\":\"ps1\"") != NULL);
        CHECK(strstr(body, "\"PositionTicks\":456") != NULL);
        CHECK(strstr(body, "\"PlaybackStartTimeTicks\":1230000000") != NULL);
        CHECK(strstr(body, "\"PlayMethod\":\"Transcode\"") != NULL);
        CHECK(strstr(body, "\"AudioStreamIndex\":1") != NULL);
        CHECK(strstr(body, "\"SubtitleStreamIndex\":-1") != NULL);
        CHECK(strstr(body, "\"Failed\"") == NULL);

        rep.kind = 2;
        rep.failed = 1;
        rep.direct = 1;
        CHECK(pf_playback_report_body(&rep, body, sizeof(body)) > 0);
        CHECK(strstr(body, "\"PlayMethod\":\"DirectPlay\"") != NULL);
        CHECK(strstr(body, "\"Failed\":true") != NULL);
    }
}

void nw_preload_cursor_save(int next, int total);
int  nw_preload_cursor_load(int *next, int *total);
void nw_preload_cursor_clear(void);

static void test_preload_cursor(void)
{
    int next = -1, total = -1;
    nw_preload_cursor_clear();
    CHECK_INT(nw_preload_cursor_load(&next, &total), 0);
    nw_preload_cursor_save(384, 4410);
    CHECK_INT(nw_preload_cursor_load(&next, &total), 1);
    CHECK_INT(next, 384);
    CHECK_INT(total, 4410);
    /* A completed run has no resume point. */
    nw_preload_cursor_save(4410, 4410);
    CHECK_INT(nw_preload_cursor_load(&next, &total), 0);
    nw_preload_cursor_save(0, 4410);
    CHECK_INT(nw_preload_cursor_load(&next, &total), 0);
    nw_preload_cursor_clear();
    CHECK_INT(nw_preload_cursor_load(&next, &total), 0);
}

static void test_cache(void)
{
    const char *path = test_path("cache-test.pak");
    PosterCache *c;
    static uint16_t pix[128 * 192];
    static uint16_t out[128 * 192];
    int i;
    char key[PF_CACHE_KEY_MAX];
    port_fs_remove(path);
    c = poster_cache_open(path, 4 * 1024 * 1024);
    CHECK(c != NULL);
    for (i = 0; i < 128 * 192; i++) pix[i] = (uint16_t)(i * 7);
    poster_cache_key(key, sizeof(key), "item-1", "tag-a", 0);
    CHECK_INT(poster_cache_put(c, key, pix, 128, 192), 1);
    memset(out, 0, sizeof(out));
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 1);
    CHECK_INT(memcmp(pix, out, sizeof(pix)), 0);
    CHECK_INT(poster_cache_get(c, key, out, 128, 256), 0);
    poster_cache_flush(c);
    /* Reading or re-putting identical pixels must not dirty the pack: an
     * otherwise idle app should not rewrite the index on the Memory Stick. */
    CHECK_INT(c->dirty, 0);
    memset(out, 0, sizeof(out));
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 1);
    CHECK_INT(c->dirty, 0);
    CHECK_INT(poster_cache_put(c, key, pix, 128, 192), 1);
    CHECK_INT(c->dirty, 0);
    poster_cache_close(c);

    c = poster_cache_open(path, 4 * 1024 * 1024);
    CHECK(c != NULL);
    memset(out, 0, sizeof(out));
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 1);
    CHECK_INT(memcmp(pix, out, sizeof(pix)), 0);
    poster_cache_close(c);
    c = poster_cache_open(path, 2 * 1024 * 1024);
    CHECK(c != NULL);
    memset(out, 0, sizeof(out));
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 1);
    CHECK_INT(memcmp(pix, out, sizeof(pix)), 0);
    {
        int fd = port_fs_open(path, PORT_OPEN_WRITE, 0644);
        uint8_t junk = 0xAA;
        CHECK(fd >= 0);
        if (fd >= 0) {
            port_fs_seek(fd, PF_CACHE_DATA_START + 100, 0);
            port_fs_write(fd, &junk, 1);
            port_fs_close(fd);
        }
    }
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 0);
    poster_cache_clear(c);
    CHECK_INT(poster_cache_get(c, key, out, 128, 192), 0);
    {
        int entries = 0, hits = 0, misses = 0;
        unsigned bytes = 0, maxb = 0;
        poster_cache_stats(c, &entries, &bytes, &maxb, &hits, &misses);
        CHECK_INT(entries, 0);
        CHECK_INT(maxb, 2u * 1024u * 1024u);
    }
    /* A smaller configured cap must not erase the existing cache. */
    CHECK_INT(c->max_bytes, 2u * 1024u * 1024u);
    /* Compaction reclaims replaced payloads, keeping every live key. */
    {
        int n;
        int entries = 0;
        char k[PF_CACHE_KEY_MAX];
        poster_cache_close(c);
        port_fs_remove(path);
        c = poster_cache_open(path, 2 * 1024 * 1024);
        CHECK(c != NULL);
        for (n = 0; n < 34; n++) {
            int x;
            for (x = 0; x < 128 * 192; x++) pix[x] = (uint16_t)(x + n * 13);
            poster_cache_key(k, sizeof(k), "cmp", NULL, 0);
            snprintf(k + strlen(k), sizeof(k) - strlen(k), "%d", n);
            CHECK_INT(poster_cache_put(c, k, pix, 128, 192), 1);
            if (n == 10) {
                for (x = 0; x < 128 * 192; x++) pix[x] ^= 0x1234;
                CHECK_INT(poster_cache_put(c, k, pix, 128, 192), 1);
            }
        }
        poster_cache_key(k, sizeof(k), "cmp", NULL, 0);
        pf_strlcpy(k + strlen(k), "last", sizeof(k) - strlen(k));
        CHECK_INT(poster_cache_put(c, k, pix, 128, 192), 1);
        poster_cache_stats(c, &entries, NULL, NULL, NULL, NULL);
        CHECK_INT(entries, 35);
        poster_cache_key(k, sizeof(k), "cmp", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "10");
        CHECK_INT(poster_cache_get(c, k, out, 128, 192), 1);
        CHECK_INT(out[0], (uint16_t)(0x1234 ^ 10 * 13));
        poster_cache_key(k, sizeof(k), "cmp", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "30");
        CHECK_INT(poster_cache_get(c, k, out, 128, 192), 1);
        CHECK_INT(out[0], (uint16_t)(30 * 13));
        poster_cache_key(k, sizeof(k), "cmp", NULL, 0);
        pf_strlcpy(k + strlen(k), "last", sizeof(k) - strlen(k));
        CHECK_INT(poster_cache_get(c, k, out, 128, 192), 1);
    }
    /* A compaction setup failure must leave the original offsets usable. */
    {
        const char *fail_path = test_path("cache-compact-fail.pak");
        char backup[96];
        char k[PF_CACHE_KEY_MAX];
        int n;
        PosterCache *fc;
        snprintf(backup, sizeof(backup), "%s.bak", fail_path);
        port_fs_remove(fail_path);
        port_fs_remove(backup);
        fc = poster_cache_open(fail_path, 2 * 1024 * 1024);
        CHECK(fc != NULL);
        for (n = 0; n < 34; n++) {
            int x;
            for (x = 0; x < 128 * 192; x++) pix[x] = (uint16_t)(x + n * 13);
            poster_cache_key(k, sizeof(k), "fail", NULL, 0);
            snprintf(k + strlen(k), sizeof(k) - strlen(k), "%d", n);
            CHECK_INT(poster_cache_put(fc, k, pix, 128, 192), 1);
            if (n == 10) {
                for (x = 0; x < 128 * 192; x++) pix[x] ^= 0x4321;
                CHECK_INT(poster_cache_put(fc, k, pix, 128, 192), 1);
            }
        }
        CHECK_INT(port_fs_mkdir(backup), 0);
        poster_cache_key(k, sizeof(k), "fail", NULL, 0);
        pf_strlcpy(k + strlen(k), "last", sizeof(k) - strlen(k));
        CHECK_INT(poster_cache_put(fc, k, pix, 128, 192), 0);
        poster_cache_key(k, sizeof(k), "fail", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "30");
        CHECK_INT(poster_cache_get(fc, k, out, 128, 192), 1);
        CHECK_INT(out[0], (uint16_t)(30 * 13));
        CHECK_INT(port_fs_remove(backup), 0);
        poster_cache_key(k, sizeof(k), "fail", NULL, 0);
        pf_strlcpy(k + strlen(k), "last", sizeof(k) - strlen(k));
        CHECK_INT(poster_cache_put(fc, k, pix, 128, 192), 1);
        poster_cache_close(fc);
        CHECK_INT(port_fs_rename(fail_path, backup), 0);
        fc = poster_cache_open(fail_path, 2 * 1024 * 1024);
        CHECK(fc != NULL);
        poster_cache_key(k, sizeof(k), "fail", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "30");
        CHECK_INT(poster_cache_get(fc, k, out, 128, 192), 1);
        CHECK_INT(out[0], (uint16_t)(30 * 13));
        poster_cache_close(fc);
        port_fs_remove(fail_path);
    }
    /* A full cache stops accepting new entries rather than evicting old ones. */
    {
        const char *cap_path = test_path("cache-cap-test.pak");
        char k[PF_CACHE_KEY_MAX];
        int n;
        int inserted = 0;
        int entries = 0;
        poster_cache_close(c);
        port_fs_remove(cap_path);
        c = poster_cache_open(cap_path, 2 * 1024 * 1024);
        CHECK(c != NULL);
        for (n = 0; n < 50; n++) {
            int x;
            int put;
            for (x = 0; x < 128 * 192; x++) pix[x] = (uint16_t)(x + n * 13);
            poster_cache_key(k, sizeof(k), "bulk", NULL, 0);
            snprintf(k + strlen(k), sizeof(k) - strlen(k), "%d", n);
            put = poster_cache_put(c, k, pix, 128, 192);
            if (put) inserted++;
            else break;
        }
        CHECK(n < 50);
        poster_cache_key(k, sizeof(k), "bulk", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "0");
        CHECK_INT(poster_cache_get(c, k, out, 128, 192), 1);
        poster_cache_stats(c, &entries, NULL, NULL, NULL, NULL);
        CHECK_INT(entries, inserted);
        CHECK(entries < 50);
        poster_cache_flush(c);
        poster_cache_close(c);
        c = poster_cache_open(cap_path, 2 * 1024 * 1024);
        CHECK(c != NULL);
        CHECK_INT(poster_cache_get(c, k, out, 128, 192), 1);
    }
    /* More index entries than the old 384-entry limit. */
    {
        int n;
        int entries = 0;
        uint16_t one = 0x1234;
        char k[PF_CACHE_KEY_MAX];
        poster_cache_clear(c);
        for (n = 0; n < 400; n++) {
            poster_cache_key(k, sizeof(k), "idx", NULL, 0);
            snprintf(k + strlen(k), sizeof(k) - strlen(k), "%d", n);
            CHECK_INT(poster_cache_put(c, k, &one, 1, 1), 1);
        }
        poster_cache_stats(c, &entries, NULL, NULL, NULL, NULL);
        CHECK_INT(entries, 400);
        poster_cache_key(k, sizeof(k), "idx", NULL, 0);
        snprintf(k + strlen(k), sizeof(k) - strlen(k), "399");
        CHECK_INT(poster_cache_get(c, k, &one, 1, 1), 1);
    }
    poster_cache_close(c);
    /* A malformed pack is preserved for diagnosis until the user clears it. */
    {
        const char *bad_path = test_path("cache-corrupt-header.pak");
        uint32_t before = 0, after = 0;
        int fd;
        port_fs_remove(bad_path);
        c = poster_cache_open(bad_path, 2 * 1024 * 1024);
        CHECK(c != NULL);
        poster_cache_close(c);
        fd = port_fs_open(bad_path, PORT_OPEN_WRITE, 0644);
        CHECK(fd >= 0);
        if (fd >= 0) {
            uint8_t junk = 0;
            port_fs_seek(fd, 0, 0);
            port_fs_write(fd, &junk, 1);
            port_fs_close(fd);
        }
        CHECK_INT(port_fs_stat(bad_path, &before, NULL), PF_OK);
        c = poster_cache_open(bad_path, 2 * 1024 * 1024);
        CHECK(c != NULL);
        CHECK_INT(c->fd, -1);
        CHECK_INT(port_fs_stat(bad_path, &after, NULL), PF_OK);
        CHECK_INT(after, before);
        poster_cache_clear(c);
        CHECK(c->fd >= 0);
        poster_cache_close(c);
    }
}

/* Shared Phase 2a primitives: bytes, str, url, time, utf8, b64, kv, jsonw,
 * atomics.  These live in base/ and are meant to replace per-module copies. */
static void test_shared(void)
{
    /* --- byte order ----------------------------------------------------- */
    {
        uint8_t b[8];
        pf_wr_be16(b, 0x1234);
        CHECK_INT(b[0], 0x12);
        CHECK_INT(b[1], 0x34);
        CHECK_INT(pf_rd_be16(b), 0x1234);

        pf_wr_be24(b, 0x123456);
        CHECK_INT(b[0], 0x12);
        CHECK_INT(b[2], 0x56);

        pf_wr_be32(b, 0x89ABCDEFu);
        CHECK_INT(pf_rd_be32(b), 0x89ABCDEFu);

        pf_wr_be48(b, 0x0123456789ABULL);
        CHECK_INT(b[0], 0x01);
        CHECK_INT(b[5], 0xAB);

        pf_wr_be64(b, 0x0102030405060708ULL);
        CHECK(pf_rd_be64(b) == 0x0102030405060708ULL);

        pf_wr_le16(b, 0x1234);
        CHECK_INT(b[0], 0x34);
        CHECK_INT(pf_rd_le16(b), 0x1234);

        pf_wr_le24(b, 0x123456);
        CHECK_INT(b[0], 0x56);
        CHECK_INT(b[2], 0x12);

        pf_wr_le32(b, 0x89ABCDEFu);
        CHECK_INT(pf_rd_le32(b), 0x89ABCDEFu);

        pf_wr_le64(b, 0x0102030405060708ULL);
        CHECK(pf_rd_le64(b) == 0x0102030405060708ULL);

        /* Compatibility wrappers used by poster_cache. */
        pf_put_le32(b, 0x11223344u);
        CHECK_INT(pf_get_le32(b), 0x11223344u);
        pf_put_le16(b, 0x5566);
        CHECK_INT(pf_get_le16(b), 0x5566);

        CHECK_INT(pf_buf_eq("abc", "abc", 3), 1);
        CHECK_INT(pf_buf_eq("abc", "abd", 3), 0);
        CHECK_INT(pf_buf_eq_ct("abc", "abc", 3), 1);
        CHECK_INT(pf_buf_eq_ct("abc", "abd", 3), 0);
    }

    /* CRC-32 known vector. */
    CHECK_INT(pf_crc32(0, "123456789", 9), 0xCBF43926u);

    /* --- hex ------------------------------------------------------------ */
    CHECK_INT(pf_hex_nibble('0'), 0);
    CHECK_INT(pf_hex_nibble('a'), 10);
    CHECK_INT(pf_hex_nibble('F'), 15);
    CHECK_INT(pf_hex_nibble('g'), -1);
    CHECK_INT(pf_hex_u32("0xDEADBEEF", 10), 0xDEADBEEFu);
    CHECK_INT(pf_hex_u32("ff", 2), 0xFFu);
    CHECK_INT(pf_hex_u32("12zz", 4), 0x12u);

    /* --- PfStr ---------------------------------------------------------- */
    {
        char sb[8];
        PfStr s;
        pf_str_init(&s, sb, sizeof(sb));
        CHECK_INT(pf_str_put(&s, "abc"), PF_OK);
        CHECK_INT(pf_str_putc(&s, 'd'), PF_OK);
        CHECK_STR(sb, "abcd");
        CHECK_INT(pf_str_printf(&s, "%d", 12), PF_OK);
        CHECK_STR(sb, "abcd12");
        CHECK_INT((long long)s.len, 6);
        /* Only one byte of room left (including the NUL). */
        CHECK_INT(pf_str_put(&s, "xy"), PF_E_MEM);
        CHECK_STR(sb, "abcd12x");
        CHECK_INT(s.overflow, 1);
        /* Sticky overflow: no further writes, still NUL-terminated. */
        CHECK_INT(pf_str_put(&s, "z"), PF_E_MEM);
        CHECK_STR(sb, "abcd12x");
        CHECK_INT((long long)strlen(sb), 7);
    }
    {
        char eb[16];
        PfStr s;
        pf_str_init(&s, eb, sizeof(eb));
        pf_str_put(&s, "{\"k\":\"v\"}");
        CHECK_STR(eb, "{\"k\":\"v\"}");
    }

    /* --- paths ---------------------------------------------------------- */
    {
        char pb[64];
        CHECK_INT((long long)pf_path_join(pb, sizeof(pb), "/data", "file"), 10);
        CHECK_STR(pb, "/data/file");
        CHECK_INT((long long)pf_path_join(pb, sizeof(pb), "/data/", "file"), 10);
        CHECK_STR(pb, "/data/file");
        CHECK_INT((long long)pf_path_join(pb, sizeof(pb), "/data", "/file"), 10);
        CHECK_STR(pb, "/data/file");
        pf_path_join3(pb, sizeof(pb), "http://host", "videos", "x.m3u8");
        CHECK_STR(pb, "http://host/videos/x.m3u8");
        CHECK_STR(pf_path_basename("/a/b/c.txt"), "c.txt");
        CHECK_STR(pf_path_basename("plain"), "plain");
        CHECK_STR(pf_path_basename("/a/b/"), "");
    }

    /* --- line splitting ------------------------------------------------- */
    {
        const char *cur = "a\r\nb\n\nc";
        char line[8];
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 1);
        CHECK_STR(line, "a");
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 1);
        CHECK_STR(line, "b");
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 1);
        CHECK_STR(line, "c");
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 0);
        CHECK_STR(line, "");
        cur = "last";
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 1);
        CHECK_STR(line, "last");
        CHECK_INT(pf_line_next(&cur, line, sizeof(line)), 0);
    }

    /* --- URL ------------------------------------------------------------ */
    {
        char ub[256];
        char ob[256];
        PfStr us;
        pf_url_encode(ub, sizeof(ub), "a b/c?d&e");
        CHECK_STR(ub, "a%20b%2Fc%3Fd%26e");
        CHECK_INT(pf_url_decode(ob, sizeof(ob), "a%20b%2Fc"), 5);
        CHECK_STR(ob, "a b/c");
        CHECK_INT(pf_url_decode(ob, sizeof(ob), "%2"), PF_E_PARSE);
        CHECK_INT(pf_url_decode(ob, 4, "abcde"), PF_E_MEM);

        pf_str_init(&us, ub, sizeof(ub));
        ub[0] = 0;
        CHECK_INT(pf_url_path_segment(&us, "a b/c"), PF_OK);
        CHECK_STR(ub, "a%20b%2Fc");

        pf_strlcpy(ub, "/Path", sizeof(ub));
        CHECK_INT(pf_url_add(ub, sizeof(ub), "api_key", "a b"), PF_OK);
        CHECK_STR(ub, "/Path?api_key=a%20b");
        CHECK_INT(pf_url_add_int(ub, sizeof(ub), "start", 5), PF_OK);
        CHECK_STR(ub, "/Path?api_key=a%20b&start=5");
        CHECK_INT(pf_url_get_int(ub, "start", -1), 5);
        CHECK_INT(pf_url_get_int(ub, "api_key", -1), -1);
        CHECK_INT(pf_url_get_int("?Xstart=9", "start", -1), -1);
        {
            /* A query value that cannot fit must fail, not truncate. */
            char big[600];
            memset(big, 'a', sizeof(big) - 1);
            big[sizeof(big) - 1] = 0;
            pf_strlcpy(ub, "/P", sizeof(ub));
            CHECK_INT(pf_url_add(ub, sizeof(ub), "k", big), PF_E_MEM);
            CHECK_STR(ub, "/P");
            CHECK_INT(pf_url_add(ub, 6, "k", "v"), PF_E_MEM);
        }

        pf_url_resolve("http://host:8096/videos/x/master.m3u8?api=1",
                       "http://other/s.m4s", ob, sizeof(ob));
        CHECK_STR(ob, "http://other/s.m4s");
        pf_url_resolve("http://host:8096/videos/x/master.m3u8?api=1",
                       "/videos/x/init.mp4", ob, sizeof(ob));
        CHECK_STR(ob, "http://host:8096/videos/x/init.mp4");
        pf_url_resolve("http://host:8096/videos/x/master.m3u8?api=1",
                       "seg.m4s?a=1", ob, sizeof(ob));
        CHECK_STR(ob, "http://host:8096/videos/x/seg.m4s?a=1");
        pf_url_resolve("/videos/x/master.m3u8", "main.m3u8?a=1", ob, sizeof(ob));
        CHECK_STR(ob, "/videos/x/main.m3u8?a=1");
        pf_url_resolve("http://host:8096", "seg.m4s", ob, sizeof(ob));
        CHECK_STR(ob, "http://host:8096/seg.m4s");
    }

    /* --- time ----------------------------------------------------------- */
    {
        long long ms = 0;
        CHECK_INT(pf_extinf_ms("#EXTINF:1.234,", &ms), 1);
        CHECK_INT(ms, 1234);
        CHECK_INT(pf_extinf_ms("#EXTINF:12,", &ms), 1);
        CHECK_INT(ms, 12000);
        CHECK_INT(pf_extinf_ms("4.000", &ms), 1);
        CHECK_INT(ms, 4000);
        CHECK_INT(pf_extinf_ms("#EXT-X-ENDLIST", &ms), 0);

        CHECK_INT(pf_iso8601_to_unix("2020-01-02T03:04:05"), 1577934245);
        CHECK_INT(pf_iso8601_to_unix("not a date"), 0);

        CHECK_INT(pf_parse_hms_ms("00:00:01,000", &ms), 1);
        CHECK_INT(ms, 1000);
        CHECK_INT(pf_parse_hms_ms("00:00:01.500", &ms), 1);
        CHECK_INT(ms, 1500);
        CHECK_INT(pf_parse_hms_ms("01:02:03,004", &ms), 1);
        CHECK_INT(ms, 3723004);
        CHECK_INT(pf_parse_hms_ms("", &ms), 0);

        CHECK_INT(pf_elapsed_us(0xFFFFFF00u, 0x00000100u), 512u);
        CHECK_INT(pf_elapsed_ms(0xFFFFFF00u, 0x00000100u), 512u);
        CHECK_INT(pf_elapsed_ms_at_least(0xFFFFF000u, 0x00001000u, 8), 1);
        CHECK_INT(pf_deadline_reached(0xFFFFF000u, 0x00001000u, 8), 1);
        CHECK_INT(pf_deadline_reached(100, 200, 1), 1);
        CHECK_INT(pf_deadline_reached(100, 200, 101), 0);
    }

    /* --- UTF-8 / CP1251 ------------------------------------------------- */
    {
        const char *privet = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
        uint32_t cp = 0;
        char u8[4];
        uint8_t cp1251[2];
        char conv[16];
        size_t n = 0;

        CHECK_INT(pf_utf8_valid(privet, strlen(privet)), 1);
        CHECK_INT(pf_utf8_valid("\xC0\xAF", 2), 0);      /* overlong */
        CHECK_INT(pf_utf8_valid("\xE2\x82", 2), 0);      /* truncated */

        CHECK_INT(pf_utf8_next(privet, strlen(privet), &cp), 2);
        CHECK_INT(cp, 0x041F);
        CHECK_INT(pf_utf8_next("\xC0\xAF", 2, &cp), 0);

        CHECK_INT(pf_utf8_encode(u8, 0x20AC), 3);
        CHECK_INT((int)(unsigned char)u8[0], 0xE2);
        CHECK_INT((int)(unsigned char)u8[1], 0x82);
        CHECK_INT((int)(unsigned char)u8[2], 0xAC);
        CHECK_INT(pf_utf8_encode(u8, 0x1F600), 4);
        CHECK_INT((int)(unsigned char)u8[0], 0xF0);
        CHECK_INT((int)(unsigned char)u8[3], 0x80);

        cp1251[0] = 0x82;                                /* -> U+201A */
        cp1251[1] = 'A';
        CHECK_INT(pf_cp1251_to_utf8(cp1251, 2, conv, sizeof(conv), &n), PF_OK);
        CHECK_INT((long long)n, 4);
        CHECK_INT((int)(unsigned char)conv[0], 0xE2);
        CHECK_INT((int)(unsigned char)conv[1], 0x80);
        CHECK_INT((int)(unsigned char)conv[2], 0x9A);
        CHECK_INT(conv[3], 'A');
        CHECK_INT(conv[4], 0);
    }

    /* --- UTF-8 <-> UTF-16 (PSP OSK) ------------------------------------- */
    {
        uint16_t wide[16];
        char narrow[32];
        size_t n;
        /* ASCII and a 2-byte BMP code point (U+00E9), then U+041F. */
        const char *mixed = "A\xC3\xA9\xD0\x9F";
        n = pf_utf8_to_utf16(mixed, wide, PF_ARRAY_LEN(wide));
        CHECK_INT((long long)n, 3);
        CHECK_INT(wide[0], 'A');
        CHECK_INT(wide[1], 0x00E9);
        CHECK_INT(wide[2], 0x041F);
        CHECK_INT(wide[3], 0);

        /* The original PSP converter does not decode 3/4-byte sequences:
         * each byte becomes '?'.  Emoji therefore need four fallbacks. */
        n = pf_utf8_to_utf16("\xE2\x82\xAC", wide, PF_ARRAY_LEN(wide));
        CHECK_INT((long long)n, 3);
        CHECK_INT(wide[0], '?');
        CHECK_INT(wide[1], '?');
        CHECK_INT(wide[2], '?');
        n = pf_utf8_to_utf16("\xF0\x9F\x98\x80", wide, PF_ARRAY_LEN(wide));
        CHECK_INT((long long)n, 4);
        CHECK_INT(wide[0], '?');
        CHECK_INT(wide[3], '?');

        /* Invalid, stray continuation and truncated sequences. */
        n = pf_utf8_to_utf16("\xFF\x80\xC3", wide, PF_ARRAY_LEN(wide));
        CHECK_INT((long long)n, 3);
        CHECK_INT(wide[0], '?');
        CHECK_INT(wide[1], '?');
        CHECK_INT(wide[2], '?');

        /* Capacity keeps one unit for the terminator. */
        n = pf_utf8_to_utf16("abcd", wide, 3);
        CHECK_INT((long long)n, 2);
        CHECK_INT(wide[0], 'a');
        CHECK_INT(wide[1], 'b');
        CHECK_INT(wide[2], 0);
        n = pf_utf8_to_utf16("abc", wide, 1);
        CHECK_INT((long long)n, 0);
        CHECK_INT(wide[0], 0);

        /* UTF-16 -> UTF-8: ASCII, 2-byte and 3-byte BMP code points. */
        {
            const uint16_t src[] = { 'A', 0x00E9, 0x041F, 0 };
            n = pf_utf16_to_utf8(src, PF_ARRAY_LEN(src), narrow,
                                 sizeof(narrow));
            CHECK_INT((long long)n, (long long)strlen(mixed));
            CHECK_STR(narrow, mixed);
        }
        /* Surrogate code units are encoded as three bytes each (CESU-8),
         * matching the PSP dialog path rather than pairing them. */
        {
            const uint16_t pair[] = { 0xD83D, 0xDE00, 0 };
            n = pf_utf16_to_utf8(pair, PF_ARRAY_LEN(pair), narrow,
                                 sizeof(narrow));
            CHECK_INT((long long)n, 6);
            CHECK_INT((int)(unsigned char)narrow[0], 0xED);
            CHECK_INT((int)(unsigned char)narrow[2], 0xBD);
            CHECK_INT((int)(unsigned char)narrow[3], 0xED);
            CHECK_INT((int)(unsigned char)narrow[5], 0x80);
        }
        /* The length argument bounds the source even without a NUL. */
        {
            const uint16_t src[] = { 'A', 'B', 'C' };
            n = pf_utf16_to_utf8(src, 2, narrow, sizeof(narrow));
            CHECK_INT((long long)n, 2);
            CHECK_STR(narrow, "AB");
        }
        /* Capacity truncation leaves room for the terminator. */
        n = pf_utf16_to_utf8((const uint16_t[]){ 'A', 'B', 0 }, 3, narrow, 5);
        CHECK_INT((long long)n, 1);
        CHECK_STR(narrow, "A");
    }

    /* --- base64 --------------------------------------------------------- */
    {
        uint8_t raw[32];
        uint8_t back[48];
        char enc[64];
        char one[8];
        int i;

        for (i = 0; i < 32; i++) raw[i] = (uint8_t)i;
        CHECK_INT(pf_b64_encode(raw, 32, enc, sizeof(enc)), 44);
        CHECK_STR(enc, "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=");
        CHECK_INT(pf_b64_decode(enc, back, sizeof(back)), 32);
        CHECK(pf_buf_eq(raw, back, 32));

        CHECK_INT(pf_b64_encode((const uint8_t *)"f", 1, one, sizeof(one)), 4);
        CHECK_STR(one, "Zg==");
        CHECK_INT(pf_b64_encode((const uint8_t *)"foo", 3, one, sizeof(one)), 4);
        CHECK_STR(one, "Zm9v");

        CHECK_INT(pf_b64_decode("Zg==", back, sizeof(back)), 1);
        CHECK_INT(back[0], 'f');
        CHECK_INT(pf_b64_decode(" Zm9v \r\n", back, sizeof(back)), 3);
        CHECK(pf_buf_eq(back, "foo", 3));
        CHECK_INT(pf_b64_decode("Zm9v!", back, sizeof(back)), PF_E_PARSE);
        CHECK_INT(pf_b64_decode("Zm9v", back, 2), PF_E_MEM);
    }

    /* --- key/value cursor ----------------------------------------------- */
    {
        const char *cfg =
            "# comment\n"
            "; other comment\n"
            "\n"
            "Name = \"Alice\"\n"
            "Key=  spaced value  \r\n"
            "Single = 'x y'\n"
            "[Interface]\n"
            "Empty=\n";
        PfKvCursor c;
        char k[32], v[32];
        c.p = cfg;
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 1);
        CHECK_STR(k, "Name");
        CHECK_STR(v, "Alice");
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 1);
        CHECK_STR(k, "Key");
        CHECK_STR(v, "spaced value");
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 1);
        CHECK_STR(k, "Single");
        CHECK_STR(v, "x y");
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 1);
        CHECK_STR(k, "[Interface]");
        CHECK_STR(v, "");
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 1);
        CHECK_STR(k, "Empty");
        CHECK_STR(v, "");
        CHECK_INT(pf_kv_next(&c, k, sizeof(k), v, sizeof(v)), 0);
    }

    /* --- JSON writer ---------------------------------------------------- */
    {
        char eb[32];
        PfStr es;
        pf_str_init(&es, eb, sizeof(eb));
        CHECK_INT(pf_json_escape(&es, "a\"b\\c\nd"), PF_OK);
        CHECK_STR(eb, "a\\\"b\\\\c\\nd");
    }
    {
        char jb[128];
        PfStr js;
        PfJsonW jw;
        pf_str_init(&js, jb, sizeof(jb));
        pf_jsonw_init(&jw, &js);
        CHECK_INT(pf_jsonw_begin_object(&jw), PF_OK);
        CHECK_INT(pf_jsonw_key(&jw, "a"), PF_OK);
        CHECK_INT(pf_jsonw_begin_array(&jw), PF_OK);
        CHECK_INT(pf_jsonw_int(&jw, 1), PF_OK);
        CHECK_INT(pf_jsonw_int(&jw, 2), PF_OK);
        CHECK_INT(pf_jsonw_end_array(&jw), PF_OK);
        CHECK_INT(pf_jsonw_key(&jw, "b"), PF_OK);
        CHECK_INT(pf_jsonw_begin_object(&jw), PF_OK);
        CHECK_INT(pf_jsonw_key(&jw, "c"), PF_OK);
        CHECK_INT(pf_jsonw_bool(&jw, 1), PF_OK);
        CHECK_INT(pf_jsonw_end_object(&jw), PF_OK);
        CHECK_INT(pf_jsonw_end_object(&jw), PF_OK);
        CHECK_STR(jb, "{\"a\":[1,2],\"b\":{\"c\":true}}");
        CHECK_INT(jw.depth, 0);
        CHECK_INT(jw.failed, 0);

        /* String escaping inside the writer. */
        pf_str_init(&js, jb, sizeof(jb));
        pf_jsonw_init(&jw, &js);
        pf_jsonw_begin_object(&jw);
        pf_jsonw_key(&jw, "k");
        pf_jsonw_string(&jw, "v\"x");
        pf_jsonw_raw(&jw, "\"raw\"");
        pf_jsonw_end_object(&jw);
        CHECK_STR(jb, "{\"k\":\"v\\\"x\",\"raw\"}");
    }
    {
        char tb[8];
        PfStr ts;
        PfJsonW tw;
        pf_str_init(&ts, tb, sizeof(tb));
        pf_jsonw_init(&tw, &ts);
        CHECK_INT(pf_jsonw_begin_object(&tw), PF_OK);
        CHECK_INT(pf_jsonw_key(&tw, "longkey"), PF_E_MEM);
        CHECK_INT(tw.failed, 1);
        CHECK_INT((long long)strlen(tb) < (long long)sizeof(tb), 1);
    }

    /* --- atomics -------------------------------------------------------- */
    {
        volatile int ai = 1;
        volatile uint32_t au = 1;
        CHECK_INT(pf_atomic_load(&ai), 1);
        pf_atomic_store(&ai, 5);
        CHECK_INT(pf_atomic_load(&ai), 5);
        CHECK_INT(pf_atomic_xchg(&ai, 7), 5);
        CHECK_INT(pf_atomic_load(&ai), 7);
        CHECK_INT(pf_atomic_add(&ai, 3), 10);
        CHECK_INT(pf_atomic_load(&ai), 10);
        CHECK_INT(pf_atomic_xchg_u32(&au, 9), 1);
        CHECK_INT(pf_atomic_add_u32(&au, 2), 11);
    }
}

static void port_test_sleeper(void *arg)
{
    (void)arg;
    port_sleep_ms(100);
}

static void test_port(void)
{
    /* --- large blocks are owner-tagged, bounded and reported ------------ */
    {
        PortMemUse uses[PORT_MEM_KIND_COUNT];
        char sum[160];
        uint8_t *a = (uint8_t *)port_mem_alloc_large(PORT_MEM_SUBTITLE, 1024);
        uint8_t *b = (uint8_t *)port_mem_alloc_large(PORT_MEM_SD_FEED, 2048);
        CHECK(a != NULL);
        CHECK(b != NULL);
        CHECK(a != b);
        if (a && b) {
            memset(a, 0x11, 1024);
            memset(b, 0x22, 2048);
            CHECK_INT(a[0], 0x11);
            CHECK_INT(b[2047], 0x22);
        }
        CHECK(port_mem_alloc_large(PORT_MEM_SUBTITLE, 256u * 1024u) == NULL);
        CHECK(port_mem_alloc_large(PORT_MEM_VIDEO_WINDOW,
                                   4u * 1024u * 1024u + 1u) == NULL);
        CHECK_INT(port_mem_blocks(uses, PORT_MEM_KIND_COUNT), 2);
        CHECK_INT(uses[0].kind, PORT_MEM_SUBTITLE);
        CHECK_INT(uses[0].bytes, 1024);
        CHECK_INT(port_mem_summary(sum, sizeof(sum)) > 0, 1);
        CHECK(strstr(sum, "large") != NULL);
        CHECK(strstr(sum, "subtitle") != NULL);
        CHECK(strstr(sum, "feed") != NULL);
        port_mem_free_large(a);
        port_mem_free_large(b);
        CHECK_INT(port_mem_blocks(uses, PORT_MEM_KIND_COUNT), 0);
    }

    /* --- mkdir is idempotent ------------------------------------------- */
    {
        const char *dir = test_path("port-mkdir");
        port_fs_remove(dir);
        CHECK_INT(port_fs_mkdir(dir), PF_OK);
        CHECK_INT(port_fs_mkdir(dir), PF_OK);
        CHECK_INT(port_fs_exists(dir), 1);
        port_fs_remove(dir);
    }

    /* --- read_file fills the buffer and respects cap -------------------- */
    {
        const char *path = test_path("port-big.bin");
        static uint8_t big[8192];
        static uint8_t back[8192];
        size_t len = 0;
        int i;
        for (i = 0; i < (int)sizeof(big); i++) big[i] = (uint8_t)(i * 7 + 3);
        CHECK_INT(port_fs_write_file_atomic(path, big, sizeof(big)), PF_OK);
        CHECK_INT(port_fs_read_file(path, back, sizeof(back), &len), PF_OK);
        CHECK_INT((long long)len, (long long)sizeof(big));
        CHECK(pf_buf_eq(big, back, sizeof(big)));
        memset(back, 0, sizeof(back));
        CHECK_INT(port_fs_read_file(path, back, 100, &len), PF_OK);
        CHECK_INT((long long)len, 100);
        CHECK(pf_buf_eq(big, back, 100));
        port_fs_remove(path);
    }

    /* --- write_file_atomic replaces the old contents ------------------- */
    {
        const char *path = test_path("port-atomic.txt");
        char back[64];
        size_t len = 0;
        CHECK_INT(port_fs_write_file_atomic(path, "old", 3), PF_OK);
        CHECK_INT(port_fs_write_file_atomic(path, "replacement", 11), PF_OK);
        CHECK_INT(port_fs_read_file(path, back, sizeof(back) - 1, &len), PF_OK);
        back[len] = 0;
        CHECK_INT((long long)len, 11);
        CHECK_STR(back, "replacement");
        port_fs_remove(path);
    }

    /* --- stat does not truncate a >4 GiB size -------------------------- */
    {
        const char *path = test_path("port-sparse.bin");
        uint8_t byte = 0x5A;
        uint32_t size = 0;
        int fd;
        int made = 0;
        port_fs_remove(path);
        fd = port_fs_open(path, PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                                PORT_OPEN_TRUNC, 0644);
        if (fd >= 0) {
            if (port_fs_seek(fd, (int64_t)0x100000000LL, 0) ==
                    (int64_t)0x100000000LL &&
                port_fs_write(fd, &byte, 1) == 1)
                made = 1;
            port_fs_close(fd);
        }
        if (made) {
            CHECK_INT(port_fs_stat(path, &size, NULL), PF_E_UNSUPPORTED);
        } else {
            /* File systems without sparse files cannot exercise this. */
            printf("skip: sparse >4 GiB file not supported here\n");
        }
        port_fs_remove(path);
    }

    /* --- semaphore and thread join timeouts ---------------------------- */
    {
        PortSema *s = NULL;
        PortThread *t = NULL;
        if (port_sema_init(&s, 0) == PF_OK) {
            CHECK_INT(port_sema_wait(s, 1), PF_E_TIMEOUT);
            port_sema_post(s);
            CHECK_INT(port_sema_wait(s, 1000), PF_OK);
            port_sema_destroy(s);
        }
        if (port_thread_start(&t, "port-test", port_test_sleeper, NULL, 64) ==
            PF_OK) {
            CHECK_INT(port_thread_join(t, 1), PF_E_TIMEOUT);
            CHECK_INT(port_thread_join(t, 2000), PF_OK);
            port_thread_destroy(t);
        }
    }

    /* --- JPEG marker scan ---------------------------------------------- */
    {
        /* SOI, SOF0 (payload length 17), 8-bit, 240x320, 3 components. */
        static const uint8_t jpg[] = {
            0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x11, 0x08,
            0x00, 0xF0, 0x01, 0x40, 0x03,
            0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01
        };
        uint8_t prog[sizeof(jpg)];
        uint8_t zero[sizeof(jpg)];
        int w = 0, h = 0;
        CHECK_INT(pf_jpeg_dimensions(jpg, sizeof(jpg), &w, &h), 1);
        CHECK_INT(w, 320);
        CHECK_INT(h, 240);
        CHECK_INT(pf_jpeg_progressive(jpg, sizeof(jpg)), 0);
        memcpy(prog, jpg, sizeof(jpg));
        prog[3] = 0xC2;                         /* progressive SOF2 */
        CHECK_INT(pf_jpeg_dimensions(prog, sizeof(prog), &w, &h), 1);
        CHECK_INT(pf_jpeg_progressive(prog, sizeof(prog)), 1);
        CHECK_INT(pf_jpeg_dimensions(jpg, 10, &w, &h), 0);
        CHECK_INT(pf_jpeg_dimensions(jpg, 0, &w, &h), 0);
        CHECK_INT(pf_jpeg_dimensions((const uint8_t *)"not a jpeg", 10,
                                     &w, &h), 0);
        memcpy(zero, jpg, sizeof(jpg));
        zero[9] = zero[10] = 0;                 /* zero width */
        CHECK_INT(pf_jpeg_dimensions(zero, sizeof(zero), &w, &h), 0);
    }

    /* --- PPM writer output --------------------------------------------- */
    {
        const char *path = test_path("ppm-test.ppm");
        uint16_t fb[4];
        char back[64];
        size_t len = 0;
        fb[0] = 0xF800;                         /* red */
        fb[1] = 0x07E0;                         /* green */
        fb[2] = 0x001F;                         /* blue */
        fb[3] = 0xFFFF;                         /* white */
        CHECK_INT(pf_ppm_write((const uint8_t *)fb, 2, 2, 2, path), PF_OK);
        CHECK_INT(port_fs_read_file(path, back, sizeof(back), &len), PF_OK);
        CHECK_INT((long long)len, 11 + 2 * 2 * 3);
        CHECK_INT(memcmp(back, "P6\n2 2\n255\n", 11), 0);
        CHECK_INT((int)(unsigned char)back[11], 0xFF);
        CHECK_INT((int)(unsigned char)back[12], 0x00);
        CHECK_INT((int)(unsigned char)back[13], 0x00);
        CHECK_INT((int)(unsigned char)back[17], 0x00);
        CHECK_INT((int)(unsigned char)back[18], 0x00);
        CHECK_INT((int)(unsigned char)back[19], 0xFF);
        port_fs_remove(path);
    }

    /* --- ribbon alpha joins adjacent column samples -------------------- */
    {
        static const int16_t top[4] = { 2, 4, 6, 8 };
        static const int16_t bottom[4] = { 6, 8, 10, 12 };
        const char *path = test_path("ribbon.ppm");
        static uint8_t raw[401000];
        size_t len = 0;
        int hdr = 15;                    /* P6\n480 272\n255\n */
        int stride = 480 * 3;
        CHECK_INT(port_gfx_init(), PF_OK);
        port_clear(0x0000);
        port_ribbon_alpha(0, 3, top, bottom, 0xF800, 255);
        CHECK_INT(port_debug_capture(path), PF_OK);
        CHECK_INT(port_fs_read_file(path, raw, sizeof(raw), &len), PF_OK);
        CHECK_INT((long long)len, hdr + stride * 272);
        CHECK_INT(memcmp(raw, "P6\n480 272\n255\n", (size_t)hdr), 0);
        /* Column 0 covers rows 3-6, column 1 5-8, column 2 7-10. */
        CHECK_INT(memcmp(raw + hdr + 2 * stride, "\0\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 3 * stride, "\xFF\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 6 * stride, "\xFF\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 7 * stride, "\0\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 5 * stride + 3, "\xFF\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 7 * stride + 6, "\xFF\0\0", 3), 0);
        CHECK_INT(memcmp(raw + hdr + 11 * stride + 6, "\0\0\0", 3), 0);
        port_fs_remove(path);
    }
}

/* Playback clock and pacing policy that used to be inside psp_port.c. */
static void test_avclock(void)
{
    PfAvClock c;
    PfAvPace p;

    /* Without audio the fallback clock only advances while playing. */
    pf_avclock_init(&c, 1024, 1024);
    pf_avclock_anchor(&c, 1000);
    CHECK_INT(pf_avclock_position_ms(&c), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1000), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1100), 100);
    CHECK_INT(pf_avclock_master_ms(&c, 1, 1200), 100);   /* pause: no drift */
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1300), 200);

    /* Audio frames anchor the heard position; between them the clock is
     * interpolated with wall time and clamped to the audio still queued. */
    pf_avclock_audio_frame(&c, 1000, 1024);
    CHECK_INT(pf_avclock_position_ms(&c), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1000), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1500), 500);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 9000), 1000);  /* queued block only */
    pf_avclock_audio_frame(&c, 2000, 1024);
    CHECK_INT(pf_avclock_position_ms(&c), 1000);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 2500), 1500);
    pf_avclock_audio_end(&c, 2500);
    CHECK_INT(pf_avclock_position_ms(&c), 1500);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 2500), 1500);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 3000), 2000);

    /* A queued tail moves the heard anchor back instead of running it
     * forwards past the block. */
    pf_avclock_init(&c, 1024, 1024);
    pf_avclock_audio_frame(&c, 1000, 1024);
    pf_avclock_audio_frame(&c, 2000, 2048);
    CHECK_INT(pf_avclock_position_ms(&c), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 3000), 1000);

    /* A failed rest-length query assumes the block just started; a skipped or
     * undecodable frame reports the end of the block. */
    pf_avclock_init(&c, 1000, 1000);
    pf_avclock_audio_frame(&c, 500, -1);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 500), 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1500), 1000);
    pf_avclock_audio_frame(&c, 1500, 0);
    CHECK_INT(pf_avclock_master_ms(&c, 0, 1500), 2000);

    /* Seek target comparisons are signed, as the old inline checks were. */
    CHECK_INT(pf_avclock_seek_pending(0, 0), 0);
    CHECK_INT(pf_avclock_seek_pending(1000, 999), 1);
    CHECK_INT(pf_avclock_seek_pending(1000, 1000), 0);
    CHECK_INT(pf_avclock_seek_reached(0, 999), 0);
    CHECK_INT(pf_avclock_seek_reached(1000, 999), 0);
    CHECK_INT(pf_avclock_seek_reached(1000, 1000), 1);

    /* Pacing: wait for PTS minus the decode lead, at most 20 ms per call. */
    pf_avclock_init(&c, 44100, 1024);
    pf_avclock_seek_done(&c, 1000, 1000);
    pf_avclock_plan(&c, 0, 0, 0, 1030, 1000, &p);
    CHECK_INT(p.paced, 1);
    CHECK_INT(p.seeking, 0);
    CHECK_INT(p.master_ms, 1000);
    CHECK_INT(p.delta_ms, 30);
    CHECK_INT(p.wait_ms, 20);
    pf_avclock_plan(&c, 0, 0, 0, 1005, 1000, &p);
    CHECK_INT(p.delta_ms, 5);
    CHECK_INT(p.wait_ms, 0);                     /* decode now */

    /* An in-ring seek is not paced until the cursor reaches the target. */
    pf_avclock_plan(&c, 0, 500, 100, 0, 1000, &p);
    CHECK_INT(p.seeking, 1);
    CHECK_INT(p.paced, 0);
    CHECK_INT(p.wait_ms, 0);
    pf_avclock_plan(&c, 0, 500, 600, 0, 1000, &p);
    CHECK_INT(p.seeking, 0);
    CHECK_INT(p.paced, 0);                       /* target frame still waiting */

    pf_avclock_seek_done(&c, 4000, 9000);
    CHECK_INT(pf_avclock_position_ms(&c), 4000);
}

/* APCTL slot matching and candidate order, without any PSP calls. */
static void test_netprofile(void)
{
    PfNetProfile profiles[PF_NETPROFILE_SLOTS];
    static const uint8_t ssid[3] = { 0x01, 0x02, 0x03 };
    int ids[PF_NETPROFILE_SLOTS];
    int n;

    memset(profiles, 0, sizeof(profiles));
    profiles[0].valid = 1;
    pf_strlcpy(profiles[0].name, "Home", sizeof(profiles[0].name));
    profiles[1].valid = 1;
    pf_strlcpy(profiles[1].name, "Work", sizeof(profiles[1].name));
    memcpy(profiles[1].ssid, ssid, sizeof(ssid));
    profiles[1].ssid_len = (int)sizeof(ssid);
    profiles[2].valid = 0;

    CHECK_INT(pf_netprofile_match(profiles, PF_NETPROFILE_SLOTS,
                                  "Home", NULL, 0), 1);
    CHECK_INT(pf_netprofile_match(profiles, PF_NETPROFILE_SLOTS,
                                  "Renamed", ssid, sizeof(ssid)), 2);
    CHECK_INT(pf_netprofile_match(profiles, PF_NETPROFILE_SLOTS,
                                  "Renamed", (const uint8_t *)"x", 1), 0);

    n = pf_netprofile_candidates(3, ids, PF_NETPROFILE_SLOTS);
    CHECK_INT(n, 1);
    CHECK_INT(ids[0], 3);
    n = pf_netprofile_candidates(0, ids, PF_NETPROFILE_SLOTS);
    CHECK_INT(n, PF_NETPROFILE_SLOTS);
    CHECK_INT(ids[0], 1);
    CHECK_INT(ids[PF_NETPROFILE_SLOTS - 1], PF_NETPROFILE_SLOTS);
    n = pf_netprofile_candidates(99, ids, 3);
    CHECK_INT(n, 3);
    CHECK_INT(ids[2], 3);
}

static void test_uilist(void)
{
    UiList l;

    /* Empty list: everything collapses to the origin. */
    l.focus = 5;
    l.scroll = 3;
    l.total = 0;
    l.visible = 6;
    l.cols = 3;
    CHECK_INT(ui_list_clamp(&l), 1);
    CHECK_INT(l.focus, 0);
    CHECK_INT(l.scroll, 0);
    CHECK_INT(ui_list_clamp(&l), 0);
    CHECK_INT(ui_list_ensure(&l), 0);
    CHECK_INT(ui_list_first(&l), 0);
    CHECK_INT(ui_list_move(&l, 1), 0);

    /* One page fits completely: no scrolling, movement clamps at the ends. */
    l.focus = 4;
    l.scroll = 0;
    l.total = 5;
    l.visible = 12;
    l.cols = 6;
    CHECK_INT(ui_list_ensure(&l), 0);
    CHECK_INT(l.scroll, 0);
    CHECK_INT(ui_list_move(&l, 1), 0);
    CHECK_INT(l.focus, 4);
    CHECK_INT(ui_list_move(&l, -1), 1);
    CHECK_INT(l.focus, 0);

    /* Several pages: crossing the bottom row scrolls one whole row. */
    l.focus = 12;
    l.scroll = 0;
    l.total = 30;
    l.visible = 12;
    l.cols = 6;
    CHECK_INT(ui_list_ensure(&l), 1);
    CHECK_INT(l.scroll, 6);
    CHECK_INT(ui_list_ensure(&l), 0);
    CHECK_INT(ui_list_first(&l), 6);
    l.focus = 0;
    l.scroll = 6;
    CHECK_INT(ui_list_ensure(&l), 1);
    CHECK_INT(l.scroll, 0);

    /* Moving up a row keeps the viewport when the focus is already visible. */
    l.focus = 12;
    l.scroll = 6;
    CHECK_INT(ui_list_move(&l, -1), 1);
    CHECK_INT(l.focus, 6);
    CHECK_INT(l.scroll, 6);

    /* Clamp both ends, including a stale scroll past the end. */
    l.focus = 99;
    l.scroll = 99;
    l.total = 10;
    l.visible = 6;
    l.cols = 3;
    CHECK_INT(ui_list_clamp(&l), 1);
    CHECK_INT(l.focus, 9);
    CHECK_INT(l.scroll, 4);
    CHECK_INT(ui_list_clamp(&l), 0);
    CHECK_INT(ui_list_move(&l, 1), 0);
    l.focus = -5;
    l.scroll = -5;
    CHECK_INT(ui_list_clamp(&l), 1);
    CHECK_INT(l.focus, 0);
    CHECK_INT(l.scroll, 0);

    /* Three columns, two rows visible: the viewport moves in row units. */
    l.focus = 5;
    l.scroll = 0;
    l.total = 10;
    l.visible = 6;
    l.cols = 3;
    CHECK_INT(ui_list_ensure(&l), 0);
    l.focus = 6;
    CHECK_INT(ui_list_ensure(&l), 1);
    CHECK_INT(l.scroll, 3);
    l.focus = 9;
    CHECK_INT(ui_list_ensure(&l), 1);
    CHECK_INT(l.scroll, 4);          /* clamped to total - visible */
    CHECK(l.focus >= l.scroll && l.focus < l.scroll + l.visible);
}

static void test_uimetrics(void)
{
    const UiMetrics *m;

    text_set_scale(1, 1);
    CHECK_INT(ui_metrics_index(), 0);
    m = ui_metrics();
    CHECK_INT(m->header_h, 24);
    CHECK_INT(m->footer_h, 24);
    CHECK_INT(m->margin, 10);
    CHECK_INT(m->body_y, 26);
    CHECK_INT(m->body_h, 220);
    CHECK_INT(m->row_h, 24);
    CHECK_INT(m->tab_h, 24);
    CHECK_INT(m->toggle_h, 16);
    CHECK_INT(m->list_row_h, 24);
    CHECK_INT(m->card_w, 76);
    CHECK_INT(m->card_h, 104);
    CHECK_INT(m->card_gap_x, 8);
    CHECK_INT(m->poster_w, 68);
    CHECK_INT(m->poster_h, 102);
    CHECK_INT(m->title_h, 18);

    text_set_scale(4, 5);
    CHECK_INT(ui_metrics_index(), 1);
    m = ui_metrics();
    CHECK_INT(m->row_h, 19);
    CHECK_INT(m->tab_h, 20);
    CHECK_INT(m->list_row_h, 20);
    CHECK_INT(m->card_w, 64);
    CHECK_INT(m->card_h, 96);
    CHECK_INT(m->poster_w, 52);
    CHECK_INT(m->poster_h, 78);
    CHECK_INT(m->title_h, 14);

    text_set_scale(2, 3);
    CHECK_INT(ui_metrics_index(), 2);
    m = ui_metrics();
    CHECK_INT(m->row_h, 17);
    CHECK_INT(m->tab_h, 18);
    CHECK_INT(m->list_row_h, 18);
    CHECK_INT(m->card_w, 52);
    CHECK_INT(m->card_h, 78);
    CHECK_INT(m->poster_w, 46);
    CHECK_INT(m->poster_h, 68);
    CHECK_INT(m->title_h, 12);

    text_set_scale(1, 1);
    CHECK_INT(ui_metrics_index(), 0);
}

static void test_ellipsize(void)
{
    char out[128];
    const char *ascii = "The quick brown fox jumps over the lazy dog";
    const char *cyr = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "
                      "\xD0\xBC\xD0\xB8\xD1\x80, \xD1\x8D\xD1\x82\xD0\xBE "
                      "\xD1\x82\xD0\xB5\xD1\x81\xD1\x82";
    const char *exact = "Exact fit boundary";

    text_set_scale(1, 1);

    /* Fits: copied unchanged. */
    text_ellipsize(out, sizeof(out), ascii, text_width(ascii, 1), 1);
    CHECK_STR(out, ascii);

    /* Too wide: the tail is replaced with a single ellipsis. */
    text_ellipsize(out, sizeof(out), ascii, 120, 1);
    CHECK_STR(out, "The quick bro\xE2\x80\xA6");

    /* A byte cap still only cuts between codepoints. */
    text_ellipsize(out, 13, ascii, text_width(ascii, 1), 1);
    CHECK_STR(out, "The quick br");

    /* Cyrillic: a 12-byte cap holds five two-byte letters, not half of the
     * sixth.  The old strlcpy path left a dangling D1 byte here. */
    text_ellipsize(out, 12, cyr, text_width(cyr, 1), 1);
    CHECK_STR(out, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5");
    CHECK_INT((long long)strlen(out), 10);
    CHECK_INT((unsigned char)out[strlen(out) - 1] & 0xC0, 0x80);

    text_ellipsize(out, sizeof(out), cyr, 80, 1);
    CHECK_STR(out, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "
                   "\xE2\x80\xA6");
    text_ellipsize(out, sizeof(out), cyr, 40, 1);
    CHECK_STR(out, "\xD0\x9F\xD1\x80\xE2\x80\xA6");

    /* Exact-fit boundary: the full string survives; one pixel less does not. */
    text_ellipsize(out, sizeof(out), exact, text_width(exact, 1), 1);
    CHECK_STR(out, exact);
    text_ellipsize(out, sizeof(out), exact, text_width(exact, 1) - 1, 1);
    CHECK_STR(out, "Exact fit bound\xE2\x80\xA6");
}


/* Chapters, media segments and trickplay geometry (PLY-2/3/4/5). */
static void test_segments(void)
{
    static PfArena arena;
    static uint8_t mem[32768];
    PfJson *root = NULL;
    Chapter ch[PF_CHAPTER_MAX];
    PfSegment seg[PF_SEGMENT_MAX];
    long long target = 0;
    int n;
    const char *chapters =
        "{\"Chapters\":["
        "{\"StartPositionTicks\":0,\"Name\":\"Opening\"},"
        "{\"StartPositionTicks\":3000000000,\"Name\":\"The storm\"},"
        "{\"StartPositionTicks\":9000000000,\"Name\":\"Credits\"}]}";
    const char *segments =
        "{\"Items\":["
        "{\"Type\":\"Outro\",\"StartTicks\":9000000000,"
        "\"EndTicks\":9600000000},"
        "{\"Type\":\"Intro\",\"StartTicks\":600000000,"
        "\"EndTicks\":900000000}]}";
    const char *bare =
        "[{\"Type\":\"Recap\",\"StartTicks\":0,\"EndTicks\":600000000}]";
    int tile = -1, sx = -1, sy = -1;
    uint8_t rgba[4 * 4 * 4];
    uint16_t dst[4];
    int i;

    pf_arena_init(&arena, mem, sizeof(mem));
    CHECK_INT(pf_json_parse(chapters, strlen(chapters), &arena, &root), PF_OK);
    n = jelly_parse_chapters(root, ch, PF_CHAPTER_MAX);
    CHECK_INT(n, 3);
    CHECK_STR(ch[1].name, "The storm");
    CHECK_INT(pf_chapter_index_at(ch, n, 0), 0);
    CHECK_INT(pf_chapter_index_at(ch, n, 2999999999LL), 0);
    CHECK_INT(pf_chapter_index_at(ch, n, 3000000000LL), 1);
    CHECK_INT(pf_chapter_index_at(ch, n, 20000000000LL), 2);
    CHECK_INT(pf_chapter_step(ch, n, 3000000000LL, 1, 100000000LL, &target), 0);
    CHECK_INT(target, 9000000000LL);
    CHECK_INT(pf_chapter_step(ch, n, 9500000000LL, -1, 100000000LL, &target), 0);
    CHECK_INT(target, 9000000000LL);
    CHECK_INT(pf_chapter_step(ch, n, 9100000000LL, -1, 100000000LL, &target), 0);
    CHECK_INT(target, 3000000000LL);
    CHECK_INT(pf_chapter_step(ch, n, 100000000LL, -1, 100000000LL, &target), -1);
    CHECK_INT(pf_chapter_step(ch, n, 9000000000LL, 1, 100000000LL, &target), -1);

    pf_arena_init(&arena, mem, sizeof(mem));
    root = NULL;
    CHECK_INT(pf_json_parse(segments, strlen(segments), &arena, &root), PF_OK);
    n = jelly_parse_segments(root, seg, PF_SEGMENT_MAX);
    CHECK_INT(n, 2);
    CHECK_INT(seg[0].type, PF_SEG_INTRO);      /* sorted by start */
    CHECK_INT(seg[1].type, PF_SEG_OUTRO);
    CHECK_INT(pf_segment_at(seg, n, 700000000, 0), 0);
    CHECK_INT(pf_segment_at(seg, n, 700000000, PF_SEG_INTRO), 0);
    CHECK_INT(pf_segment_at(seg, n, 700000000, PF_SEG_OUTRO), -1);
    CHECK_INT(pf_segment_at(seg, n, 9100000000LL, 0), 1);
    CHECK_INT(pf_segment_at(seg, n, 100, PF_SEG_INTRO), -1);
    CHECK_STR(pf_segment_type_name(PF_SEG_OUTRO), "Credits");
    CHECK_INT(pf_segment_type_from_wire("intro"), PF_SEG_INTRO);
    CHECK_INT(pf_segment_type_from_wire("Credits"), PF_SEG_OUTRO);
    CHECK_INT(pf_segment_type_from_wire("nonsense"), PF_SEG_UNKNOWN);

    /* Older servers answered /MediaSegments with a bare array. */
    pf_arena_init(&arena, mem, sizeof(mem));
    root = NULL;
    CHECK_INT(pf_json_parse(bare, strlen(bare), &arena, &root), PF_OK);
    n = jelly_parse_segments(root, seg, PF_SEGMENT_MAX);
    CHECK_INT(n, 1);
    CHECK_INT(seg[0].type, PF_SEG_RECAP);

    CHECK_INT(pf_trick_thumb_index(0, 10000, 48), 0);
    CHECK_INT(pf_trick_thumb_index(100000000LL, 10000, 48), 1);
    CHECK_INT(pf_trick_thumb_index(9900000000LL, 10000, 48), 47);
    CHECK_INT(pf_trick_thumb_index(-5, 10000, 48), 0);
    CHECK_INT(pf_trick_locate(5, 2, 2, 240, 128, &tile, &sx, &sy), 1);
    CHECK_INT(tile, 1);
    CHECK_INT(sx, 240);
    CHECK_INT(sy, 0);
    CHECK_INT(pf_trick_locate(6, 2, 2, 240, 128, &tile, &sx, &sy), 1);
    CHECK_INT(tile, 1);
    CHECK_INT(sx, 0);
    CHECK_INT(sy, 128);
    CHECK_INT(pf_trick_locate(0, 0, 2, 240, 128, &tile, &sx, &sy), 0);

    /* A 4x4 RGBA image: a 2x2 crop scaled to 2x2 must pick the crop's
     * colours, not the image origin. */
    for (i = 0; i < 16; i++) {
        rgba[i * 4 + 0] = (uint8_t)(i * 16);
        rgba[i * 4 + 1] = (uint8_t)(255 - i * 16);
        rgba[i * 4 + 2] = 0;
        rgba[i * 4 + 3] = 255;
    }
    pf_image_scale_rect_565(rgba, 4, 4, 2, 2, 2, 2, dst, 2, 2, 0);
    CHECK_INT(dst[0], ref_image_565(rgba + (2 * 4 + 2) * 4));
    CHECK_INT(dst[3], ref_image_565(rgba + (3 * 4 + 3) * 4));
}
