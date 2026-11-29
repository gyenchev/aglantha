/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/playback.h"
#include "port/port.h"

void pf_device_profile_default(PfDeviceProfile *p, const Settings *s)
{
    memset(p, 0, sizeof(*p));
    p->max_bitrate = (s && s->bitrate_kbps > 0 ? s->bitrate_kbps : 2800) * 1000;
    p->max_width = 480;
    p->max_height = 272;
    p->audio_rate = 44100;
    p->audio_channels = 2;
}

int pf_device_profile_json(const PfDeviceProfile *p, char *buf, size_t cap)
{
    if (!p || !buf) return 0;
    return snprintf(buf, cap,
        "{"
        "\"Name\":\"PSP (Aglantha)\","
        "\"MaxStreamingBitrate\":%d,"
        "\"MaxStaticBitrate\":%d,"
        "\"DirectPlayProfiles\":[{"
            "\"Container\":\"mp4,m4v\",\"Type\":\"Video\","
            "\"VideoCodec\":\"h264\",\"AudioCodec\":\"aac\"}],"
        "\"TranscodingProfiles\":[{"
            "\"Container\":\"mp4\",\"Type\":\"Video\","
            "\"VideoCodec\":\"h264\",\"AudioCodec\":\"aac\","
            "\"Protocol\":\"hls\",\"Context\":\"Streaming\","
            "\"MaxAudioChannels\":\"%d\",\"MinSegments\":1,"
            "\"BreakOnNonKeyFrames\":true}],"
        "\"CodecProfiles\":["
            "{\"Type\":\"Video\",\"Codec\":\"h264\",\"Conditions\":["
                "{\"Condition\":\"EqualsAny\",\"Property\":\"VideoProfile\","
                 "\"Value\":\"baseline\",\"IsRequired\":true},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"Width\",\"Value\":\"%d\","
                 "\"IsRequired\":true},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"Height\",\"Value\":\"%d\","
                 "\"IsRequired\":true},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"VideoBitrate\",\"Value\":\"%d\"}]},"
            "{\"Type\":\"VideoAudio\",\"Codec\":\"aac\",\"Conditions\":["
                "{\"Condition\":\"NotEquals\",\"Property\":\"AudioProfile\","
                 "\"Value\":\"HE-AAC\",\"IsRequired\":true},"
                "{\"Condition\":\"NotEquals\",\"Property\":\"AudioProfile\","
                 "\"Value\":\"HE-AACv2\",\"IsRequired\":true},"
                "{\"Condition\":\"NotEquals\",\"Property\":\"AudioProfile\","
                 "\"Value\":\"ELD\",\"IsRequired\":true},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"AudioChannels\",\"Value\":\"%d\"},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"AudioSampleRate\",\"Value\":\"%d\"}]}],"
        "\"SubtitleProfiles\":["
            "{\"Format\":\"srt\",\"Method\":\"Encode\"},"
            "{\"Format\":\"ass\",\"Method\":\"Encode\"},"
            "{\"Format\":\"sub\",\"Method\":\"Encode\"},"
            "{\"Format\":\"vtt\",\"Method\":\"Encode\"}],"
        "\"ContainerProfiles\":[]"
        "}",
        p->max_bitrate, p->max_bitrate,
        p->audio_channels, p->max_width, p->max_height, p->max_bitrate,
        p->audio_channels, p->audio_rate);
}

void pf_playback_info_path(const ApiCtx *ctx, const char *item_id, char *buf, size_t cap)
{
    char api_path[400];
    snprintf(api_path, sizeof(api_path), "/Items/%s/PlaybackInfo", item_id);
    pf_conn_path(&ctx->conn, api_path, buf, cap);
}

void pf_playback_report_path(const ApiCtx *ctx, int kind, char *buf, size_t cap)
{
    const char *suffix = kind == 0 ? "Sessions/Playing"
                       : kind == 1 ? "Sessions/Playing/Progress"
                                   : "Sessions/Playing/Stopped";
    char api_path[200];
    snprintf(api_path, sizeof(api_path), "/%s", suffix);
    pf_conn_path(&ctx->conn, api_path, buf, cap);
}

void pf_active_encoding_path(const ApiCtx *ctx, const char *play_session_id,
                             char *buf, size_t cap)
{
    char api_path[300];
    snprintf(api_path, sizeof(api_path), "/Videos/ActiveEncodings");
    pf_conn_path(&ctx->conn, api_path, buf, cap);
    pf_url_add(buf, cap, "deviceId", ctx->device_id);
    pf_url_add(buf, cap, "playSessionId", play_session_id ? play_session_id : "");
}

int pf_playback_info_body(const PfDeviceProfile *p, const ApiCtx *ctx,
                          const Item *item, const char *media_source_id,
                          const char *play_session_id, long long position_ticks,
                          int audio_stream, int sub_stream,
                          char *buf, size_t cap)
{
    char profile[4096];
    if (!p || !ctx || !item || !buf) return 0;
    char idx[96];
    char *q = idx;
    size_t left = sizeof(idx);
    pf_device_profile_json(p, profile, sizeof(profile));
    idx[0] = 0;
    /* -2 means "let the server choose" (its per-user settings are synced);
     * -1 is an explicit subtitle Off / no audio override. */
    if (audio_stream != -2) {
        int n = snprintf(q, left, "\"AudioStreamIndex\":%d,", audio_stream);
        if (n > 0 && (size_t)n < left) { q += n; left -= (size_t)n; }
    }
    if (sub_stream != -2) {
        snprintf(q, left, "\"SubtitleStreamIndex\":%d,", sub_stream);
    }
    return snprintf(buf, cap,
        "{\"UserId\":\"%s\",\"StartTimeTicks\":%lld,\"IsPlayback\":true,"
        "\"AutoOpenLiveStream\":true,\"MaxStreamingBitrate\":%d,"
        "\"AllowAudioStreamCopy\":false,"
        "\"MediaSourceId\":\"%s\",\"PlaySessionId\":\"%s\","
        "%s"
        "\"DeviceProfile\":%s}",
        ctx->user_id, position_ticks, p->max_bitrate,
        media_source_id ? media_source_id : item->id,
        play_session_id ? play_session_id : "", idx, profile);
}

int pf_playback_report_body(const PfPlaybackReport *report, char *buf,
                            size_t cap)
{
    char audio[16], sub[16];
    if (!report || !buf) return 0;
    if (report->audio_stream >= 0)
        snprintf(audio, sizeof(audio), "%d", report->audio_stream);
    else
        pf_strlcpy(audio, "null", sizeof(audio));
    if (report->sub_stream >= -1)
        snprintf(sub, sizeof(sub), "%d", report->sub_stream);
    else
        pf_strlcpy(sub, "null", sizeof(sub));
    return snprintf(buf, cap,
        "{\"ItemId\":\"%s\",\"MediaSourceId\":\"%s\","
        "\"PlaySessionId\":\"%s\",\"PositionTicks\":%lld,"
        "\"PlaybackStartTimeTicks\":%lld,\"IsPaused\":%s,\"IsMuted\":false,"
        "\"VolumeLevel\":100,\"CanSeek\":true,\"PlayMethod\":\"%s\","
        "\"AudioStreamIndex\":%s,\"SubtitleStreamIndex\":%s%s}",
        report->item_id, report->media_source_id, report->play_session_id,
        report->position_ticks, report->start_time_ticks,
        report->paused ? "true" : "false",
        report->direct ? "DirectPlay" : "Transcode", audio, sub,
        report->kind == 2
            ? (report->failed ? ",\"Failed\":true" : ",\"Failed\":false") : "");
}
