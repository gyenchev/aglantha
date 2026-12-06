/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/playback.h"
#include "port/port.h"

#include <strings.h>

void pf_device_profile_default(PfDeviceProfile *p, const Settings *s)
{
    memset(p, 0, sizeof(*p));
    p->max_bitrate = (s && s->bitrate_kbps > 0 ? s->bitrate_kbps : 1000) * 1000;
    p->max_width = 480;
    p->max_height = 272;
    p->audio_rate = 44100;
    p->audio_channels = 2;
}

/* Returns the built length, or -1 when the buffer was too small. */
static int body_length(PfStr *s)
{
    if (!s->buf || s->cap == 0 || s->overflow) return -1;
    return (int)s->len;
}

int pf_device_profile_json(const PfDeviceProfile *p, char *buf, size_t cap)
{
    PfStr s;
    if (!p || !buf) return 0;
    pf_str_init(&s, buf, cap);
    pf_str_printf(&s,
        "{"
        "\"Name\":\"PSP (Aglantha)\","
        "\"MaxStreamingBitrate\":%d,"
        "\"MaxStaticBitrate\":%d,"
        "\"DirectPlayProfiles\":[{"
            "\"Container\":\"mp4,m4v,mov\",\"Type\":\"Video\","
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
    return body_length(&s);
}

int pf_audio_profile_json(const PfDeviceProfile *p, char *buf, size_t cap)
{
    PfStr s;
    if (!p || !buf) return 0;
    pf_str_init(&s, buf, cap);
    pf_str_printf(&s,
        "{"
        "\"Name\":\"PSP (Aglantha audio)\","
        "\"MaxStreamingBitrate\":%d,"
        "\"MaxStaticBitrate\":%d,"
        "\"DirectPlayProfiles\":[{"
            "\"Container\":\"mp3\",\"Type\":\"Audio\","
            "\"AudioCodec\":\"mp3\"}],"
        "\"TranscodingProfiles\":[{"
            "\"Container\":\"mp3\",\"Type\":\"Audio\","
            "\"AudioCodec\":\"mp3\",\"Protocol\":\"http\","
            "\"Context\":\"Streaming\",\"MaxAudioChannels\":\"%d\"}],"
        "\"CodecProfiles\":[{"
            "\"Type\":\"Audio\",\"Codec\":\"mp3\",\"Conditions\":["
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"AudioChannels\","
                 "\"Value\":\"%d\"},"
                "{\"Condition\":\"LessThanEqual\",\"Property\":\"AudioBitrate\","
                 "\"Value\":\"%d\"}]}],"
        "\"SubtitleProfiles\":[],"
        "\"ContainerProfiles\":[]"
        "}",
        p->max_bitrate, p->max_bitrate, p->audio_channels, p->audio_channels,
        p->max_bitrate);
    return body_length(&s);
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
    pf_url_add(buf, cap, "deviceId", ctx->session.device_id);
    pf_url_add(buf, cap, "playSessionId", play_session_id ? play_session_id : "");
}

int pf_playback_info_body(const PfDeviceProfile *p, const ApiCtx *ctx,
                          const Item *item, const char *media_source_id,
                          const char *play_session_id, long long position_ticks,
                          int audio_stream, int sub_stream,
                          char *buf, size_t cap)
{
    char profile[4096];
    PfStr out;
    if (!p || !ctx || !item || !buf) return 0;
    if (pf_device_profile_json(p, profile, sizeof(profile)) < 0) return -1;
    pf_str_init(&out, buf, cap);
    pf_str_put(&out, "{\"UserId\":\"");
    pf_json_escape(&out, ctx->session.user_id);
    pf_str_printf(&out, "\",\"StartTimeTicks\":%lld,\"IsPlayback\":true,", position_ticks);
    pf_str_printf(&out, "\"AutoOpenLiveStream\":true,\"MaxStreamingBitrate\":%d,",
                  p->max_bitrate);
    pf_str_put(&out, "\"AllowAudioStreamCopy\":false,");
    pf_str_put(&out, "\"MediaSourceId\":\"");
    pf_json_escape(&out, media_source_id ? media_source_id : item->id);
    pf_str_put(&out, "\",\"PlaySessionId\":\"");
    pf_json_escape(&out, play_session_id ? play_session_id : "");
    pf_str_put(&out, "\",");
    /* -2 means "let the server choose" (its per-user settings are synced);
     * -1 is an explicit subtitle Off / no audio override. */
    if (audio_stream != -2)
        pf_str_printf(&out, "\"AudioStreamIndex\":%d,", audio_stream);
    if (sub_stream != -2)
        pf_str_printf(&out, "\"SubtitleStreamIndex\":%d,", sub_stream);
    pf_str_printf(&out, "\"DeviceProfile\":%s}", profile);
    return body_length(&out);
}

int pf_audio_playback_info_body(const PfDeviceProfile *p, const ApiCtx *ctx,
                                const Item *item, const char *play_session_id,
                                long long position_ticks, char *buf, size_t cap)
{
    char profile[4096];
    PfStr out;
    if (!p || !ctx || !item || !buf) return 0;
    if (pf_audio_profile_json(p, profile, sizeof(profile)) < 0) return -1;
    pf_str_init(&out, buf, cap);
    pf_str_put(&out, "{\"UserId\":\"");
    pf_json_escape(&out, ctx->session.user_id);
    pf_str_printf(&out, "\",\"StartTimeTicks\":%lld,\"IsPlayback\":true,",
                  position_ticks);
    pf_str_printf(&out, "\"MaxStreamingBitrate\":%d,", p->max_bitrate);
    pf_str_put(&out, "\"MediaSourceId\":\"");
    pf_json_escape(&out, item->id);
    pf_str_put(&out, "\",\"PlaySessionId\":\"");
    pf_json_escape(&out, play_session_id ? play_session_id : "");
    pf_str_put(&out, "\",\"DeviceProfile\":");
    pf_str_put(&out, profile);
    pf_str_put(&out, "}");
    return body_length(&out);
}

int pf_direct_play_supported(const char *container, const char *video_codec,
                              const char *audio_codec)
{
    if (!container || !video_codec) return 0;
    if (strcasecmp(container, "mp4") && strcasecmp(container, "m4v") &&
        strcasecmp(container, "mov"))
        return 0;
    if (strcasecmp(video_codec, "h264")) return 0;
    /* A video-only file is fine; any audio must be AAC (the Media Engine has
     * no AC-3/DTS/MP3 decoder in this build). */
    if (audio_codec && audio_codec[0] && strcasecmp(audio_codec, "aac"))
        return 0;
    return 1;
}

void pf_transcode_stream_url(const ApiCtx *ctx, const char *item_id,
                             const char *media_source_id,
                             long long start_ticks, int audio_stream,
                             int sub_stream, int bitrate_kbps,
                             char *buf, size_t cap)
{
    char source[PF_ID_MAX + 1];
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!ctx || !item_id) return;
    pf_strlcpy(source, media_source_id && media_source_id[0]
               ? media_source_id : item_id, sizeof(source));
    snprintf(buf, cap, "/Videos/%s/stream.mp4", item_id);
    pf_url_add(buf, cap, "DeviceId", ctx->session.device_id);
    pf_url_add(buf, cap, "MediaSourceId", source);
    pf_url_add(buf, cap, "VideoCodec", "h264");
    pf_url_add(buf, cap, "AudioCodec", "aac");
    pf_url_add(buf, cap, "VideoProfile", "baseline");
    pf_url_add_int(buf, cap, "MaxWidth", 480);
    pf_url_add_int(buf, cap, "MaxHeight", 272);
    pf_url_add_int(buf, cap, "AudioChannels", 2);
    pf_url_add_int(buf, cap, "VideoBitrate",
                   (long long)(bitrate_kbps > 0 ? bitrate_kbps : 1000) * 1000);
    pf_url_add_int(buf, cap, "StartTimeTicks", start_ticks);
    if (audio_stream != -2)
        pf_url_add_int(buf, cap, "AudioStreamIndex", audio_stream);
    if (sub_stream != -2)
        pf_url_add_int(buf, cap, "SubtitleStreamIndex", sub_stream);
    pf_url_add(buf, cap, "Static", "false");
}

int pf_playback_report_body(const PfPlaybackReport *report, char *buf,
                            size_t cap)
{    PfStr out;
    if (!report || !buf) return 0;
    pf_str_init(&out, buf, cap);
    pf_str_put(&out, "{\"ItemId\":\"");
    pf_json_escape(&out, report->item_id);
    pf_str_put(&out, "\",\"MediaSourceId\":\"");
    pf_json_escape(&out, report->media_source_id);
    pf_str_put(&out, "\",\"PlaySessionId\":\"");
    pf_json_escape(&out, report->play_session_id);
    pf_str_printf(&out,
        "\",\"PositionTicks\":%lld,\"PlaybackStartTimeTicks\":%lld,"
        "\"IsPaused\":%s,\"IsMuted\":false,\"VolumeLevel\":100,"
        "\"CanSeek\":true,\"PlayMethod\":\"%s\",",
        report->position_ticks, report->start_time_ticks,
        report->paused ? "true" : "false",
        report->direct ? "DirectPlay" : "Transcode");
    pf_str_put(&out, "\"AudioStreamIndex\":");
    if (report->audio_stream >= 0)
        pf_str_printf(&out, "%d", report->audio_stream);
    else
        pf_str_put(&out, "null");
    pf_str_put(&out, ",\"SubtitleStreamIndex\":");
    if (report->sub_stream >= -1)
        pf_str_printf(&out, "%d", report->sub_stream);
    else
        pf_str_put(&out, "null");
    if (report->kind == 2)
        pf_str_put(&out, report->failed ? ",\"Failed\":true" : ",\"Failed\":false");
    pf_str_put(&out, "}");
    return body_length(&out);
}
