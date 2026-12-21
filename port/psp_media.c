/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP playback hardware: sceMpeg AVC decode, sceAudiocodec AAC decode and
 * sceAudio output.  Clock, PTS, pacing and seek policy live in
 * jelly/avclock.c; this file only feeds it real timestamps and frames. */
#include "port/port.h"
#include "port/psp_internal.h"
#include "base/mem.h"
#include "base/log.h"
#include "jelly/avclock.h"
#include "jelly/videostream.h"
#include "jelly/audiostream.h"

#include <pspkernel.h>
#include <pspgu.h>
#include <pspmpeg.h>
#include <pspaudio.h>
#include <pspaudiocodec.h>
#include <pspmp3.h>
#include <psputils.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------- video */
#define VID_STRIDE      512
/* The engine writes whole macroblock rows and the NAL API needs headroom:
 * a 480x204 picture is fed to a 512x288 surface. */
#define VID_MAX_H       288
#define VID_SURF_BYTES  (VID_STRIDE * VID_MAX_H * 2)
#define VID_VRAM_OFF    (2 * PSP_FB_SIZE)
#define VID_VRAM_PTR(n) ((void *)(uintptr_t)(0x04000000u + VID_VRAM_OFF + \
                         (size_t)(n) * VID_SURF_BYTES))
#define VID_DEC_BYTES   (2u * 1024u * 1024u)
#define VID_AU_OFF      0x100000u

/* The access-unit description sceMpegGetAvcNalAu takes.  It is not in the
 * SDK headers; the layout is fixed by the firmware. */
typedef struct PfAvcNal {
    void   *sps;
    int32_t sps_len;
    void   *pps;
    int32_t pps_len;
    int32_t prefix_len;
    void   *data;
    int32_t data_len;
    int32_t mode;
} PfAvcNal;

SceInt32 sceMpegGetAvcNalAu(SceMpeg *mpeg, PfAvcNal *nal, SceMpegAu *au);

typedef struct VideoCtx {
    PfVideoStream *stream;
    int  src_w, src_h;
    int  got_frame;

    SceMpeg          mpeg;
    SceMpegRingbuffer ring;
    void            *work;
    void            *dec_block;
    uint8_t          au_raw[64] __attribute__((aligned(64)));
    uint8_t         *frame;

    volatile int frames;
    volatile int paused;
    volatile int video_seek_ms;
    volatile int audio_seek_ms;
    volatile int finished;
    volatile int failed;
    char         err[160];

    PfAudioStream *astream;
    int          audio_ch;
    int          audio_src;
    int          audio_edram;
    int          audio_pcm;
    volatile int audio_frames;

    /* Master media clock: the audio hardware is the reference, so picture
     * timing follows what is actually being heard.  The arithmetic lives in
     * jelly/avclock.c. */
    PfAvClock clock;

    volatile int stop;
    PortThread  *thread;
    PortThread  *athread;
} VideoCtx;

static VideoCtx *g_video;
static int g_video_wedged;
/* The last decoded VRAM surface, kept after close so a seek can leave the
 * picture on screen while the next stream is negotiated. */
static uint8_t *g_hold_frame;
static int g_hold_w, g_hold_h, g_hold_valid;
static SceUID g_dec_uid = -1;
static void *g_dec_base;
static int g_dec_reserved;
static volatile int g_dec_lock;

static void dec_lock(void)
{
    while (__sync_lock_test_and_set(&g_dec_lock, 1))
        port_sleep_ms(1);
}

static void dec_unlock(void) { __sync_lock_release(&g_dec_lock); }

/* A 4 MB block at a 4 MB boundary: sceMpegCreate takes it as the ME "ddrtop".
 * Try low memory first (usually aligned).  The old fallback reserved bytes +
 * 4 MB and aligned inside it, which wasted the whole 4 MB gap; once free
 * memory dropped below ~8.6 MB (TLS + self-update code) that stopped fitting
 * after the 2560 KB stream buffer.  Instead, let the allocator tell us the top
 * of free memory and ask for the boundary below it, so only the 2 MB block is
 * charged and the gap stays available. */
static void *video_block_try(int type, size_t bytes)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        type, (SceSize)bytes, NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (base && (((uintptr_t)base & (align - 1u)) == 0)) {
        g_dec_uid = uid;
        g_dec_base = base;
        return base;
    }
    sceKernelFreePartitionMemory(uid);
    return NULL;
}

/* Allocate only the aligned block near the top of free memory.  A plain
 * PSP_SMEM_High request of 2 MB heads at (top - 2 MB), which is 2 MB aligned
 * but not 4 MB aligned.  Free that probe and reallocate at the 4 MB boundary
 * below it, leaving the rest of the free tail usable.  In the observed layout
 * this lands at 0x09C00000, the same ddrtop the 1.3.0 build used. */
static void *video_block_high_aligned(size_t bytes)
{
    const uintptr_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base, *p;
    uintptr_t cand;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        PSP_SMEM_High, (SceSize)bytes, NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (!base) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    if (((uintptr_t)base & (align - 1u)) == 0) {
        g_dec_uid = uid;
        g_dec_base = base;
        return base;
    }
    cand = (uintptr_t)base & ~(align - 1u);
    sceKernelFreePartitionMemory(uid);
    if (!cand || cand + bytes < cand) return NULL;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        PSP_SMEM_Addr, (SceSize)bytes,
                                        (void *)cand);
    if (uid < 0) return NULL;
    p = sceKernelGetBlockHeadAddr(uid);
    if (!p || (uintptr_t)p != cand || ((uintptr_t)p & (align - 1u))) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    g_dec_uid = uid;
    g_dec_base = p;
    return p;
}

static void *video_block_alloc(size_t bytes)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base, *p;

    p = video_block_try(PSP_SMEM_Low, bytes);
    if (p) return p;
    p = video_block_high_aligned(bytes);
    if (p) return p;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        PSP_SMEM_Low, (SceSize)(bytes + align),
                                        NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (!base) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    p = (void *)(((uintptr_t)base + align - 1u) & ~(align - 1u));
    if ((uint8_t *)p + bytes > (uint8_t *)base + bytes + align) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    g_dec_uid = uid;
    g_dec_base = p;
    return p;
}

static void video_block_free(void)
{
    if (g_dec_uid >= 0) {
        sceKernelFreePartitionMemory(g_dec_uid);
        g_dec_uid = -1;
        g_dec_base = NULL;
    }
    g_dec_reserved = 0;
}

PfResult port_video_reserve_decoder(void)
{
    uint32_t freemem = 0, maxblock = 0;
    void *base;
    dec_lock();
    if (g_dec_uid >= 0) {
        dec_unlock();
        return PF_OK;
    }
    if (!video_block_alloc(VID_DEC_BYTES)) {
        port_memory_info(&freemem, &maxblock);
        dec_unlock();
        pf_logf("video: no aligned decoder block, free %u KB, largest %u KB",
                (unsigned)(freemem / 1024u), (unsigned)(maxblock / 1024u));
        return PF_E_MEM;
    }
    g_dec_reserved = 1;
    base = g_dec_base;
    port_memory_info(&freemem, &maxblock);
    dec_unlock();
    pf_logf("video: decoder block %u KB reserved at %p, free %u KB, "
            "largest %u KB", (unsigned)(VID_DEC_BYTES / 1024u), base,
            (unsigned)(freemem / 1024u), (unsigned)(maxblock / 1024u));
    return PF_OK;
}

void port_video_release_reserved(void)
{
    dec_lock();
    if (g_dec_reserved) video_block_free();
    dec_unlock();
}

#define VID_SAMPLE_CAP (256u * 1024u)
static uint8_t g_sample[VID_SAMPLE_CAP] __attribute__((aligned(64)));

/* ---------------------------------------------------------------- audio */
#define AUD_FRAME_CAP   (8u * 1024u)
#define AUD_IN_BYTES    0x609u
#define AUD_SAMPLES     1024
#define AUD_PCM_BYTES   (AUD_SAMPLES * 2u * 2u)

/* Offsets inside the sceAudiocodec context the firmware reads. */
#define ACTX_ERR        (0x08 / 4)
#define ACTX_IN_BUF     (0x18 / 4)
#define ACTX_IN_SIZE    (0x1C / 4)
#define ACTX_OUT_BUF    (0x20 / 4)
#define ACTX_OUT_BYTES  (0x24 / 4)
#define ACTX_RATE       (0x28 / 4)

static unsigned long g_aac_ctx[128] __attribute__((aligned(64)));
static uint8_t g_aac_in[AUD_IN_BYTES] __attribute__((aligned(64)));
static uint8_t g_aac_frame[AUD_FRAME_CAP] __attribute__((aligned(64)));
static int16_t g_pcm[2][AUD_SAMPLES * 2] __attribute__((aligned(64)));
static volatile int g_audio_gain_q8 = 256;
static int g_audio_clipped;

/* Off/+3/+6/+9/+12/+15/+18 dB as Q8 multipliers. */
static const int g_audio_boost_q8[7] = { 256, 362, 512, 724, 1024, 1448, 2048 };

void port_audio_set_boost_db(int db)
{
    int q8;
    if (db < 0) db = 0;
    if (db > 18) db = 18;
    db -= db % 3;
    q8 = g_audio_boost_q8[db / 3];
    if (q8 == g_audio_gain_q8) return;
    g_audio_gain_q8 = q8;
    pf_logf("audio: boost %+d dB", db);
}

static int audio_open(VideoCtx *v, PfAudioStream *s)
{
    int rc;
    if (!s || s->magic != PF_ASTREAM_MAGIC || s->asc_len < 2) return -1;
    v->astream = s;
    v->audio_ch = -1;
    memset(g_aac_ctx, 0, sizeof(g_aac_ctx));
    memset(g_pcm, 0, sizeof(g_pcm));
    g_audio_clipped = 0;
    g_aac_ctx[ACTX_RATE] = (unsigned long)(s->sample_rate > 0
                                            ? s->sample_rate : 44100);
    pf_logf("audio: codec check");
    pf_log_flush();
    if (sceAudiocodecCheckNeedMem(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecCheckNeedMem failed");
        return -1;
    }
    pf_logf("audio: codec edram");
    pf_log_flush();
    if (sceAudiocodecGetEDRAM(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecGetEDRAM failed");
        return -1;
    }
    v->audio_edram = 1;
    pf_logf("audio: codec init");
    pf_log_flush();
    if (sceAudiocodecInit(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecInit failed");
        return -1;
    }
    /* The rate-converting channel lets Jellyfin's 48 kHz AAC play without a
     * software resampler.  Fall back to the fixed 44.1 kHz channel if the
     * firmware refuses it. */
    pf_logf("audio: reserve %d Hz", s->sample_rate);
    pf_log_flush();
    rc = sceAudioSRCChReserve(AUD_SAMPLES,
                              s->sample_rate > 0 ? s->sample_rate : 44100, 2);
    pf_logf("audio: reserve rc %d", rc);
    pf_log_flush();
    if (rc >= 0) {
        v->audio_src = 1;
        v->audio_ch = rc;
    } else {
        rc = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, AUD_SAMPLES,
                               PSP_AUDIO_FORMAT_STEREO);
        if (rc < 0) {
            pf_logf("audio: no output channel 0x%08x", (unsigned)rc);
            return -1;
        }
        v->audio_ch = rc;
    }
    pf_logf("audio: open, %d Hz, %d ch, asc %d bytes", s->sample_rate,
            s->channels, s->asc_len);
    return 0;
}

static void audio_close(VideoCtx *v)
{
    if (v->audio_src) {
        sceAudioSRCChRelease();
        v->audio_src = 0;
        v->audio_ch = -1;
    } else if (v->audio_ch >= 0) {
        sceAudioChRelease(v->audio_ch);
        v->audio_ch = -1;
    }
    if (v->audio_edram) {
        sceAudiocodecReleaseEDRAM(g_aac_ctx);
        v->audio_edram = 0;
    }
    v->astream = NULL;
}

static void audio_thread(void *arg)
{
    VideoCtx *v = (VideoCtx *)arg;
    for (;;) {
        const uint8_t *data = NULL;
        size_t len = 0;
        PfAudioStreamSample s;
        int16_t *pcm;
        uint32_t in_size;
        int taken, rc, remaining;

        if (v->stop) break;
        while (v->paused && !v->stop) port_sleep_ms(20);
        if (v->stop) break;
        while (v->audio_seek_ms > 0 && !v->stop) {
            taken = pf_astream_take(v->astream, g_aac_frame,
                                    sizeof(g_aac_frame), &data, &len, &s);
            if (taken == 0) { port_sleep_ms(5); continue; }
            if (taken < 0) break;
            /* A skipped frame still advances media time, so the picture
             * catches the same position when the fast-forward ends. */
            pf_avclock_audio_frame(&v->clock, port_now_ms(), 0);
            if (pf_avclock_seek_reached((uint32_t)v->audio_seek_ms,
                                         v->astream->read_ms)) {
                v->audio_seek_ms = 0;
                break;
            }
        }
        if (v->stop) break;
        while (v->video_seek_ms > 0 && !v->stop) port_sleep_ms(5);
        if (v->stop) break;
        taken = pf_astream_take(v->astream, g_aac_frame, sizeof(g_aac_frame),
                                &data, &len, &s);
        if (taken == 0) {
            port_sleep_ms(5);
            continue;
        }
        if (taken == -3) {
            snprintf(v->err, sizeof(v->err), "playback interrupted");
            v->failed = 1;
            break;
        }
        if (taken == -1) break;
        if (taken < 0 || !data || len == 0) {
            pf_logf("audio: frame does not fit the decoder buffer");
            continue;
        }

        v->audio_pcm ^= 1;
        pcm = g_pcm[v->audio_pcm];
        in_size = len < AUD_IN_BYTES ? AUD_IN_BYTES : (uint32_t)len;
        if (in_size > sizeof(g_aac_in)) in_size = sizeof(g_aac_in);
        memset(g_aac_in, 0, sizeof(g_aac_in));
        memcpy(g_aac_in, data, len < sizeof(g_aac_in) ? len : sizeof(g_aac_in));
        sceKernelDcacheWritebackRange(g_aac_in, (unsigned)((in_size + 63u) & ~63u));

        g_aac_ctx[ACTX_IN_BUF] = (unsigned long)(uintptr_t)g_aac_in;
        g_aac_ctx[ACTX_IN_SIZE] = in_size;
        g_aac_ctx[ACTX_OUT_BUF] = (unsigned long)(uintptr_t)pcm;
        g_aac_ctx[ACTX_ERR] = 0;
        g_aac_ctx[ACTX_OUT_BYTES] = AUD_PCM_BYTES;
        memset(pcm, 0, AUD_PCM_BYTES);

        rc = sceAudiocodecDecode(g_aac_ctx, PSP_CODEC_AAC);
        if (rc < 0 || g_aac_ctx[ACTX_ERR] != 0) {
            if (v->audio_frames == 0) {
                pf_logf("audio: decode failed 0x%08x err %u", (unsigned)rc,
                        (unsigned)g_aac_ctx[ACTX_ERR]);
                pf_log_flush();
            }
            pf_avclock_audio_frame(&v->clock, port_now_ms(), 0);
            continue;
        }
        sceKernelDcacheInvalidateRange(pcm, AUD_PCM_BYTES);
        if (g_audio_gain_q8 > 256) {
            g_audio_clipped += pf_pcm_gain(pcm, AUD_SAMPLES * 2u,
                                           g_audio_gain_q8);
            sceKernelDcacheWritebackRange(pcm, AUD_PCM_BYTES);
        }
        if (v->audio_src)
            sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, pcm);
        else
            sceAudioOutputBlocking(v->audio_ch, PSP_AUDIO_VOLUME_MAX, pcm);
        /* OutputBlocking only queues the block; the unplayed sample count is
         * what has actually reached the speaker. */
        remaining = v->audio_ch >= 0 ? sceAudioGetChannelRestLength(v->audio_ch)
                                     : -1;
        if (remaining < 0 && v->audio_frames == 0) {
            pf_logf("audio: rest length unavailable; clock uses the block duration");
            pf_log_flush();
        }
        v->audio_frames++;
        pf_avclock_audio_frame(&v->clock, port_now_ms(), remaining);
    }
    /* The audio is done; let the picture tail continue from the last heard
     * position against wall time. */
    pf_avclock_audio_end(&v->clock, port_now_ms());
    if (g_audio_clipped)
        pf_logf("audio: boost clipped %d samples", g_audio_clipped);
    pf_logf("audio: end (%d frames)", v->audio_frames);
    pf_log_flush();
}

static void video_thread(void *arg)
{
    VideoCtx *v = (VideoCtx *)arg;
    SceMpegAu *au = (SceMpegAu *)(void *)v->au_raw;
    const uint8_t *data = NULL;
    size_t len = 0;
    PfVideoStreamSample s;
    int have = 0;
    int first = 1;

    pf_avclock_anchor(&v->clock, port_now_ms());

    for (;;) {
        PfAvcNal nal;
        void *dst[4];
        SceInt32 pics = 0;
        uint32_t master = 0;
        int32_t delta = 0;
        int rc, taken, seeking, paced = 0;

        if (v->stop) break;
        if (v->paused) {
            while (v->paused && !v->stop) port_sleep_ms(20);
            pf_avclock_anchor(&v->clock, port_now_ms()); /* skip the pause */
        }
        if (v->stop) break;

        if (!have) {
            taken = pf_vstream_take(v->stream, g_sample, sizeof(g_sample),
                                    &data, &len, &s);
            if (taken == 0) {
                port_sleep_ms(5);
                continue;
            }
            if (taken == -3) {
                snprintf(v->err, sizeof(v->err), "playback interrupted");
                v->failed = 1;
                break;
            }
            if (taken == -1) {
                v->finished = 1;
                break;
            }
            if (taken < 0 || !data || len == 0) {
                snprintf(v->err, sizeof(v->err),
                         "audio/video sample too large");
                v->failed = 1;
                break;
            }
            have = 1;
        }

        seeking = pf_avclock_seek_pending((uint32_t)v->video_seek_ms,
                                          v->stream->read_ms);
        if (v->video_seek_ms == 0) {
            PfAvPace pace;
            pf_avclock_plan(&v->clock, v->paused, 0, v->stream->read_ms,
                            s.pts_ms, port_now_ms(), &pace);
            paced = pace.paced;
            master = pace.master_ms;
            delta = pace.delta_ms;
            if (pace.wait_ms > 0) {
                port_sleep_ms(pace.wait_ms);
                continue;
            }
        }
        /* The engine reads the sample directly and does not snoop the CPU
         * cache. */
        sceKernelDcacheWritebackRange(g_sample, (unsigned)((len + 63u) & ~63u));

        memset(&nal, 0, sizeof(nal));
        nal.sps = (void *)v->stream->sps;
        nal.sps_len = v->stream->sps_len;
        nal.pps = (void *)v->stream->pps;
        nal.pps_len = v->stream->pps_len;
        nal.prefix_len = v->stream->nal_len;
        nal.data = (void *)(uintptr_t)data;
        nal.data_len = (int32_t)len;
        nal.mode = first ? 3 : 0;

        au->iPtsMSB = 0xFFFFFFFFu;
        au->iPts = 0xFFFFFFFFu;
        au->iDtsMSB = 0xFFFFFFFFu;
        au->iDts = 0xFFFFFFFFu;

        rc = sceMpegGetAvcNalAu(&v->mpeg, &nal, au);
        if (rc != 0) {
            snprintf(v->err, sizeof(v->err),
                     "sceMpegGetAvcNalAu failed 0x%08x", (unsigned)rc);
            v->failed = 1;
            break;
        }

        dst[0] = v->frame;
        dst[1] = v->frame;
        dst[2] = v->frame;
        dst[3] = v->frame;
        rc = sceMpegAvcDecode(&v->mpeg, au, VID_STRIDE, dst, &pics);
        if (rc != 0) {
            snprintf(v->err, sizeof(v->err),
                     "sceMpegAvcDecode failed 0x%08x", (unsigned)rc);
            v->failed = 1;
            break;
        }
        if (pics > 0) {
            first = 0;
            if (!seeking) {
                if (v->video_seek_ms > 0) {
                    /* The seek target is reached; the audio thread skipped
                     * the same span, so its clock is at the picture. */
                    v->video_seek_ms = 0;
                    pf_avclock_seek_done(&v->clock, s.pts_ms,
                                         port_now_ms());
                }
                v->got_frame = 1;
                v->frames++;
                if (v->frames == 1) {
                    pf_logf("video: first picture decoded");
                    pf_log_flush();
                } else if (paced && (v->frames % 120) == 0) {
                    pf_logf("av: clock %u, video %u, delta %d ms",
                            (unsigned)master, (unsigned)s.pts_ms, (int)delta);
                }
            }
        }
        have = 0;
    }

    if (!v->failed && !v->stop) {
        v->finished = 1;
        pf_logf("video: end of stream (%d pictures)", v->frames);
        pf_log_flush();
    } else if (v->failed) {
        pf_logf("video: %s", v->err);
        pf_log_flush();
    }
}

static void video_close_active(void);

PfResult port_video_open(const void *window, const void *audio, size_t len,
                         int seek_ms)
{
    PfVideoStream *stream = (PfVideoStream *)window;
    VideoCtx *v;
    SceMpegAvcMode mode;
    int mpeg_size;

    video_close_active();
    if (g_video_wedged) {
        port_video_release_reserved();
        pf_logf("video: previous decoder wedged the Media Engine; reboot the PSP");
        return PF_E_UNSUPPORTED;
    }
    if (!stream || len < sizeof(*stream) || stream->magic != PF_VSTREAM_MAGIC ||
        stream->sps_len <= 0 || stream->pps_len <= 0 ||
        stream->data_off > len) {
        port_video_release_reserved();
        return PF_E_ARG;
    }

    port_jpeg_shutdown();
    port_av_ensure();

    v = (VideoCtx *)pf_mem_calloc(1, sizeof(*v));
    if (!v) {
        port_video_release_reserved();
        return PF_E_MEM;
    }
    v->stream = stream;
    v->video_seek_ms = seek_ms > 0 ? seek_ms : 0;
    v->audio_seek_ms = seek_ms > 0 ? seek_ms : 0;
    v->audio_ch = -1;
    /* Sound must claim the codec hardware before the ME is created; the other
     * order leaves video without chroma on real hardware. */
    if (audio && audio_open(v, (PfAudioStream *)audio) != 0) {
        pf_logf("video: continuing without audio");
        audio_close(v);
    }
    pf_avclock_init(&v->clock,
                    v->astream && v->astream->sample_rate > 0
                        ? v->astream->sample_rate : 44100,
                    AUD_SAMPLES);
    v->src_w = stream->width > 0 ? stream->width : 480;
    v->src_h = stream->height > 0 ? stream->height : 272;

    /* sceMpegQueryMemSize needs sceMpegInit first. */
    dec_lock();
    if (g_dec_reserved && g_dec_uid >= 0) {
        v->dec_block = g_dec_base;
        g_dec_reserved = 0;
    } else {
        v->dec_block = video_block_alloc(VID_DEC_BYTES);
    }
    dec_unlock();
    if (!v->dec_block) {
        pf_logf("video: no aligned decoder block, free %u KB, largest %u KB",
                (unsigned)(sceKernelTotalFreeMemSize() / 1024),
                (unsigned)(sceKernelMaxFreeMemSize() / 1024));
        pf_strlcpy(v->err, "out of memory for the decoder block",
                   sizeof(v->err));
        goto fail;
    }
    pf_logf("video: decoder block %u KB at %p, free %u KB, largest %u KB",
            (unsigned)(VID_DEC_BYTES / 1024u), v->dec_block,
            (unsigned)(sceKernelTotalFreeMemSize() / 1024),
            (unsigned)(sceKernelMaxFreeMemSize() / 1024));
    if (sceMpegInit() < 0) {
        sceMpegFinish();
        if (sceMpegInit() < 0) {
            pf_strlcpy(v->err, "sceMpegInit failed", sizeof(v->err));
            goto fail;
        }
    }
    mpeg_size = sceMpegQueryMemSize(1);   /* the SD mode */
    if (mpeg_size <= 0) {
        pf_strlcpy(v->err, "sceMpegQueryMemSize failed", sizeof(v->err));
        goto fail;
    }
    v->work = memalign(64, (size_t)mpeg_size);
    if (!v->work) {
        pf_strlcpy(v->err, "out of memory for the decoder work area",
                   sizeof(v->err));
        goto fail;
    }
    pf_logf("video: ME work %d KB, free %u KB", mpeg_size / 1024,
            (unsigned)(sceKernelTotalFreeMemSize() / 1024));
    if (sceMpegCreate(&v->mpeg, v->work, mpeg_size, &v->ring, VID_STRIDE, 1,
                      (SceInt32)(uintptr_t)v->dec_block) < 0) {
        pf_strlcpy(v->err, "sceMpegCreate failed", sizeof(v->err));
        goto fail;
    }
    memset(v->au_raw, 0xFF, sizeof(v->au_raw));
    if (sceMpegInitAu(&v->mpeg, (uint8_t *)v->dec_block + VID_AU_OFF,
                      (SceMpegAu *)(void *)v->au_raw) < 0) {
        pf_strlcpy(v->err, "sceMpegInitAu failed", sizeof(v->err));
        goto fail;
    }
    mode.iUnk0 = -1;
    mode.iPixelFormat = 0;            /* SCE_MPEG_AVC_FORMAT_5650 */
    if (sceMpegAvcDecodeMode(&v->mpeg, &mode) < 0) {
        pf_strlcpy(v->err, "sceMpegAvcDecodeMode failed", sizeof(v->err));
        goto fail;
    }

    /* The parameter sets live in the window header; the engine reads them
     * directly. */
    sceKernelDcacheWritebackRange(stream, (unsigned)((sizeof(*stream) + 63u) & ~63u));

    v->frame = (uint8_t *)VID_VRAM_PTR(0);
    g_video = v;
    if (port_thread_start(&v->thread, "video", video_thread, v, 64) != PF_OK) {
        pf_strlcpy(v->err, "could not start the video thread", sizeof(v->err));
        goto fail;
    }
    if (v->astream &&
        port_thread_start(&v->athread, "audio", audio_thread, v, 32) != PF_OK) {
        pf_logf("video: could not start the audio thread");
        v->athread = NULL;
    }
    pf_logf("video: %dx%d stream, %u bytes window, seek %d ms, block %p",
            v->src_w, v->src_h, (unsigned)len, seek_ms, v->dec_block);
    return PF_OK;

fail:
    if (g_video == v) g_video = NULL;
    pf_logf("video: open failed: %s", v->err);
    audio_close(v);
    if (v->mpeg) sceMpegDelete(&v->mpeg);
    sceMpegFinish();
    free(v->work);
    dec_lock();
    video_block_free();
    dec_unlock();
    pf_mem_free(v);
    return PF_E_UNSUPPORTED;
}

static int video_source(const uint8_t **frame, int *src_w, int *src_h)
{
    if (g_video && g_video->got_frame) {
        *frame = g_video->frame;
        *src_w = g_video->src_w;
        *src_h = g_video->src_h;
        return 1;
    }
    if (g_hold_valid && g_hold_frame) {
        *frame = g_hold_frame;
        *src_w = g_hold_w;
        *src_h = g_hold_h;
        return 1;
    }
    return 0;
}

const void *port_video_frame(int *src_w, int *src_h)
{
    const uint8_t *frame;
    int w, h;
    if (!video_source(&frame, &w, &h)) return NULL;
    if (src_w) *src_w = w;
    if (src_h) *src_h = h;
    return frame;
}

void port_video_draw(int x, int y, int w, int h)
{
    const uint8_t *frame;
    int sw, sh;
    if (w <= 0 || h <= 0) return;
    if (!video_source(&frame, &sw, &sh)) return;
    if (sw > w || sh > h) return;
    sceGuCopyImage(GU_PSM_5650, 0, 0, sw, sh, VID_STRIDE,
                   (void *)(uintptr_t)frame, x, y, PSP_FB_STRIDE,
                   (void *)(uintptr_t)(0x04000000u + psp_gfx_draw_offset()));
}

void port_video_pause(int paused)
{
    if (g_video) g_video->paused = paused ? 1 : 0;
}

int port_video_position_ms(void)
{
    if (!g_video) return 0;
    /* The OSD and the seek target follow the master clock, not the ring
     * cursor: the clock is what the picture is scheduled against. */
    return (int)pf_avclock_position_ms(&g_video->clock);
}

int port_video_frames(void) { return g_video ? g_video->frames : 0; }
int port_video_finished(void) { return g_video ? g_video->finished : 0; }
int port_video_failed(void) { return g_video ? g_video->failed : 0; }
const char *port_video_error(void) { return g_video ? g_video->err : ""; }

static void video_close_active(void)
{
    VideoCtx *v = g_video;
    if (!v) return;
    if (v->got_frame) {
        g_hold_frame = v->frame;
        g_hold_w = v->src_w;
        g_hold_h = v->src_h;
        g_hold_valid = 1;
    }
    g_video = NULL;
    v->stop = 1;
    if (v->athread) {
        if (port_thread_join(v->athread, 1500) == PF_OK)
            port_thread_destroy(v->athread);
        v->athread = NULL;
    }
    if (v->thread) {
        if (port_thread_join(v->thread, 3000) == PF_OK)
            port_thread_destroy(v->thread);
        else {
            /* Never tear the ME down under a thread that is inside it. */
            audio_close(v);
            g_video_wedged = 1;
            pf_logf("video: decoder stuck in the Media Engine; not tearing down");
            return;
        }
    }
    if (v->mpeg) sceMpegDelete(&v->mpeg);
    sceMpegFinish();
    audio_close(v);
    free(v->work);
    dec_lock();
    video_block_free();
    dec_unlock();
    pf_mem_free(v);
}

void port_video_close(void)
{
    video_close_active();
    port_video_release_reserved();
}

/* ------------------------------------------------------- audio-only player */
#define AUDIO_MP3_BUF_BYTES 16384u
#define AUDIO_PCM_MAX_SAMPLES 1152

typedef struct AudioFileCtx {
    const uint8_t *data;
    size_t len;
    volatile int stop;
    volatile int paused;
    volatile int finished;
    volatile int failed;
    volatile int position_ms;
    volatile int seek_ms;
    volatile int seek_req;
    int handle;
    int channel;
    int src;
    int rate;
    int max_samples;
    int duration_ms;
    char err[96];
    PortThread *thread;
    uint8_t ring[AUDIO_MP3_BUF_BYTES] __attribute__((aligned(64)));
    int16_t pcm[AUDIO_PCM_MAX_SAMPLES * 2] __attribute__((aligned(64)));
} AudioFileCtx;

static AudioFileCtx *g_audio_file;
static int g_mp3_res;

static int audio_file_open(AudioFileCtx *c, int skip_ms)
{
    SceMp3InitArg init;
    c->handle = -1;
    c->channel = -1;
    c->src = 0;
    memset(&init, 0, sizeof(init));
    init.mp3StreamStart = 0;
    init.mp3StreamEnd = (SceOff)c->len;
    init.mp3Buf = c->ring;
    init.mp3BufSize = (SceInt32)sizeof(c->ring);
    init.pcmBuf = (SceUChar8 *)c->pcm;
    init.pcmBufSize = (SceInt32)sizeof(c->pcm);
    c->handle = sceMp3ReserveMp3Handle(&init);
    if (c->handle < 0) {
        snprintf(c->err, sizeof(c->err), "sceMp3ReserveMp3Handle failed");
        return -1;
    }
    if (sceMp3Init(c->handle) < 0) {
        snprintf(c->err, sizeof(c->err), "sceMp3Init failed");
        sceMp3ReleaseMp3Handle(c->handle);
        c->handle = -1;
        return -1;
    }
    c->rate = sceMp3GetSamplingRate(c->handle);
    if (c->rate <= 0) c->rate = 44100;
    c->max_samples = sceMp3GetMaxOutputSample(c->handle);
    if (c->max_samples <= 0) c->max_samples = AUDIO_PCM_MAX_SAMPLES;
    if (c->max_samples > AUDIO_PCM_MAX_SAMPLES)
        c->max_samples = AUDIO_PCM_MAX_SAMPLES;
    {
        int rc = sceAudioSRCChReserve(c->max_samples, c->rate, 2);
        if (rc >= 0) {
            c->src = 1;
            c->channel = rc;
        } else {
            rc = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, c->max_samples,
                                   PSP_AUDIO_FORMAT_STEREO);
            if (rc < 0) {
                snprintf(c->err, sizeof(c->err), "no audio output channel");
                sceMp3ReleaseMp3Handle(c->handle);
                c->handle = -1;
                return -1;
            }
            c->channel = rc;
        }
    }
    c->position_ms = skip_ms > 0 ? skip_ms : 0;
    pf_logf("audio: mp3 %d Hz, %d samples, %d kbps, start %d ms",
            c->rate, c->max_samples,
            (int)(sceMp3GetBitRate(c->handle) / 1000), c->position_ms);
    return 0;
}

static void audio_file_close(AudioFileCtx *c)
{
    if (c->src) {
        sceAudioSRCChRelease();
        c->src = 0;
    } else if (c->channel >= 0) {
        sceAudioChRelease(c->channel);
    }
    c->channel = -1;
    if (c->handle >= 0) {
        sceMp3ReleaseMp3Handle(c->handle);
        c->handle = -1;
    }
}

static void audio_file_thread(void *arg)
{
    AudioFileCtx *c = (AudioFileCtx *)arg;
    int skip_ms = c->seek_ms;

    for (;;) {
        int skip_left = skip_ms;
        int idle = 0;
        if (c->stop) break;
        if (audio_file_open(c, skip_ms) != 0) {
            c->failed = 1;
            break;
        }
        while (!c->stop) {
            SceUChar8 *dst = NULL;
            SceInt32 to_add = 0, offset = 0;
            SceShort16 *pcm = NULL;
            int n, bytes;
            if (c->paused) {
                port_sleep_ms(20);
                continue;
            }
            if (c->seek_req) {
                c->seek_req = 0;
                skip_ms = c->seek_ms;
                break;
            }
            if (sceMp3GetInfoToAddStreamData(c->handle, &dst, &to_add,
                                             &offset) >= 0 && to_add > 0 &&
                offset < (int)c->len) {
                int avail = (int)c->len - offset;
                int take = to_add < avail ? to_add : avail;
                memcpy(dst, c->data + offset, (size_t)take);
                sceKernelDcacheWritebackRange(dst, (unsigned)((take + 63) & ~63));
                sceMp3NotifyAddStreamData(c->handle, take);
                idle = 0;
            }
            n = sceMp3Decode(c->handle, &pcm);
            bytes = n;
            if (bytes > 0) {
                int frames = bytes / 4;
                int ms;
                idle = 0;
                if (skip_left > 0) {
                    ms = (int)((long long)frames * 1000 / c->rate);
                    if (ms < 1) ms = 1;
                    skip_left -= ms;
                    continue;
                }
                if (frames < c->max_samples)
                    memset(pcm + frames * 2, 0,
                           (size_t)(c->max_samples - frames) * 2u *
                           sizeof(int16_t));
                if (g_audio_gain_q8 > 256) {
                    g_audio_clipped += pf_pcm_gain(pcm,
                        (size_t)c->max_samples * 2u, g_audio_gain_q8);
                    sceKernelDcacheWritebackRange(pcm,
                        (unsigned)(c->max_samples * 2 * (int)sizeof(int16_t)));
                }
                if (c->src)
                    sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, pcm);
                else
                    sceAudioOutputBlocking(c->channel, PSP_AUDIO_VOLUME_MAX, pcm);
                ms = (int)((long long)frames * 1000 / c->rate);
                if (ms < 1) ms = 1;
                c->position_ms += ms;
            } else if (bytes < 0) {
                break;  /* end of stream */
            } else {
                idle++;
                if (idle > 400 && offset >= (int)c->len) break;
                port_sleep_ms(5);
            }
        }
        audio_file_close(c);
        if (c->stop) break;
        if (!c->seek_req) {
            c->finished = 1;
            break;
        }
    }
    pf_logf("audio: end at %d ms%s", c->position_ms,
            c->failed ? " (failed)" : "");
    pf_log_flush();
}

void port_audio_set_duration_hint(int ms)
{
    (void)ms;
}

PfResult port_audio_play_file(const void *data, size_t len, int start_ms)
{
    AudioFileCtx *c;
    if (!data || len == 0) return PF_E_ARG;
    port_audio_stop();
    c = (AudioFileCtx *)pf_mem_alloc(sizeof(*c));
    if (!c) return PF_E_MEM;
    memset(c, 0, sizeof(*c));
    c->data = (const uint8_t *)data;
    c->len = len;
    c->handle = -1;
    c->channel = -1;
    c->seek_ms = start_ms > 0 ? start_ms : 0;
    if (!g_mp3_res) {
        if (sceMp3InitResource() < 0) {
            pf_mem_free(c);
            return PF_E_UNSUPPORTED;
        }
        g_mp3_res = 1;
    }
    if (port_thread_start(&c->thread, "audio-file", audio_file_thread, c,
                          32) != PF_OK) {
        pf_mem_free(c);
        return PF_E_MEM;
    }
    g_audio_file = c;
    return PF_OK;
}

void port_audio_stop(void)
{
    AudioFileCtx *c = g_audio_file;
    if (!c) return;
    c->stop = 1;
    if (c->thread) {
        if (port_thread_join(c->thread, 3000) == PF_OK)
            port_thread_destroy(c->thread);
        c->thread = NULL;
    }
    pf_mem_free(c);
    g_audio_file = NULL;
}

void port_audio_pause(int paused)
{
    if (g_audio_file) g_audio_file->paused = paused ? 1 : 0;
}

void port_audio_seek(int ms)
{
    if (!g_audio_file) return;
    if (ms < 0) ms = 0;
    g_audio_file->seek_ms = ms;
    g_audio_file->finished = 0;
    g_audio_file->seek_req = 1;
}

int port_audio_position_ms(void)
{
    return g_audio_file ? g_audio_file->position_ms : 0;
}

int port_audio_finished(void)
{
    return g_audio_file ? g_audio_file->finished : 0;
}

int port_audio_failed(void)
{
    return g_audio_file ? g_audio_file->failed : 0;
}

int port_audio_playing(void)
{
    return g_audio_file && !g_audio_file->finished && !g_audio_file->paused;
}

const char *port_audio_error(void)
{
    return g_audio_file ? g_audio_file->err : "";
}
