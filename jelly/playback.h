/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP device profile and the playback seam.
 *
 * Playback is implemented: the worker resolves the stream, and the PSP port
 * decodes it on the video/audio threads. These functions build the profile and
 * the URLs that the player uses. */
#ifndef JELLY_PLAYBACK_H
#define JELLY_PLAYBACK_H

#include "jelly/api.h"

#define PF_PLAYBACK_AVAILABLE 1

typedef struct PfDeviceProfile {
    int max_bitrate;      /* bits per second */
    int max_width;
    int max_height;
    int audio_rate;
    int audio_channels;
} PfDeviceProfile;

void pf_device_profile_default(PfDeviceProfile *p, const Settings *s);
int  pf_device_profile_json(const PfDeviceProfile *p, char *buf, size_t cap);
/* MP3-only audio profile: the PSP's sceMp3 path needs no video stream. */
int  pf_audio_profile_json(const PfDeviceProfile *p, char *buf, size_t cap);

void pf_playback_info_path(const ApiCtx *ctx, const char *item_id, char *buf, size_t cap);
void pf_playback_report_path(const ApiCtx *ctx, int kind, char *buf, size_t cap);
void pf_active_encoding_path(const ApiCtx *ctx, const char *play_session_id,
                             char *buf, size_t cap);

int  pf_playback_info_body(const PfDeviceProfile *p, const ApiCtx *ctx,
                           const Item *item, const char *media_source_id,
                           const char *play_session_id, long long position_ticks,
                           int audio_stream, int sub_stream,
                           char *buf, size_t cap);
int  pf_audio_playback_info_body(const PfDeviceProfile *p, const ApiCtx *ctx,
                                 const Item *item, const char *play_session_id,
                                 long long position_ticks, char *buf, size_t cap);
int  pf_playback_report_body(const PfPlaybackReport *report,
                             char *buf, size_t cap);

#endif
