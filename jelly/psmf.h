/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSMF (PSP Movie Format) muxer.
 *
 * sceMpeg on real hardware only accepts Sony's PSMF container: a 0x800-byte
 * header followed by MPEG-2 program-stream packs.  This turns the AVC samples
 * of an fMP4 fragment into that container so the Media Engine can decode them.
 * Video only; audio is decoded separately from the AAC samples. */
#ifndef JELLY_PSMF_H
#define JELLY_PSMF_H

#include "base/base.h"
#include "jelly/mp4.h"

#define PF_PSMF_HEADER_SIZE 0x800
#define PF_PSMF_PACK_SIZE   0x800
#define PF_PSMF_MUX_RATE    25000
#define PF_PSMF_START_PTS   90000

typedef struct PfPsmf {
    uint8_t *buf;
    size_t   cap;
    size_t   len;
    int      width, height;
    int      timescale;
    uint32_t ticks;        /* presentation ticks accumulated */
    uint32_t last_pts;     /* last written PTS in 90 kHz */
    uint32_t frame_dur;    /* last frame duration in 90 kHz */
    int      scr;          /* pack SCR in 27 MHz ticks */
    uint8_t *scratch;      /* Annex-B conversion buffer */
    size_t   scratch_cap;
    int      au_count;
    int      failed;
} PfPsmf;

/* Resets the muxer over `buf` and writes the header.  The header declares a
 * large stream size so a decode window can be appended incrementally. */
PfResult pf_psmf_begin(PfPsmf *m, void *buf, size_t cap, int width, int height,
                       int timescale);

/* Appends one fragment of the video track.  SPS/PPS are inserted in front of
 * every keyframe.  Returns PF_OK or PF_E_MEM when the buffer is full. */
PfResult pf_psmf_fragment(PfPsmf *m, const PfMp4Track *track,
                          const PfMp4Fragment *frag);

/* Patches the header with the real stream size and end timestamp, frees the
 * muxer's scratch buffer and returns the number of bytes to hand to sceMpeg. */
size_t pf_psmf_finish(PfPsmf *m);

/* Number of AVC samples muxed so far (frame pacing / duration). */
int pf_psmf_frames(const PfPsmf *m);

#endif
