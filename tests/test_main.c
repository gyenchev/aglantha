/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test harness.  Tests are plain functions registered with TEST(). */
#include "base/base.h"
#include "base/arena.h"
#include "base/json.h"
#include "base/prefs.h"
#include "base/config.h"
#include "model/settings.h"
#include "base/mem.h"
#include "port/port.h"
#include "view/font.h"

#include <stdlib.h>
#include <unistd.h>

static char g_test_data_dir[128];

static int g_failures;
static int g_checks;
static const char *g_current;
static int g_filter;

/* Every run gets its own data directory so concurrent test binaries do not
 * share cache packs, settings or the fake server's logs. */
static const char *test_path(const char *name)
{
    static char paths[16][320];
    static unsigned next;
    char *out = paths[next++ % PF_ARRAY_LEN(paths)];
    snprintf(out, sizeof(paths[0]), "%s/%s", g_test_data_dir, name);
    return out;
}

#define TEST(name) static void name(void)
#define CHECK(cond) check_impl((cond), #cond, __FILE__, __LINE__)
#define CHECK_STR(a, b) check_str_impl((a), (b), __FILE__, __LINE__)
#define CHECK_INT(a, b) check_int_impl((a), (b), __FILE__, __LINE__)

static void check_impl(int cond, const char *expr, const char *file, int line)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s] %s\n", file, line, g_current, expr);
    }
}

static void check_str_impl(const char *a, const char *b, const char *file, int line)
{
    g_checks++;
    if (!a || !b || strcmp(a, b)) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s] \"%s\" != \"%s\"\n", file, line, g_current,
                a ? a : "(null)", b ? b : "(null)");
    }
}

static void check_int_impl(long long a, long long b, const char *file, int line)
{
    g_checks++;
    if (a != b) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s] %lld != %lld\n", file, line, g_current, a, b);
    }
}

#include "test_base.inc"
#include "test_secret.inc"
#include "test_api.inc"
#include "test_app.inc"
#include "test_bandwidth.inc"
#include "test_update.inc"
#include "test_report.inc"
#include "test_volume.inc"
#include "test_wg.inc"

typedef struct { const char *name; void (*fn)(void); } TestCase;

static TestCase g_tests[] = {
    { "util", test_util },
    { "shared", test_shared },
    { "port", test_port },
    { "avclock", test_avclock },
    { "netprofile", test_netprofile },
    { "uilist", test_uilist },
    { "uimetrics", test_uimetrics },
    { "ellipsize", test_ellipsize },
    { "json", test_json },
    { "prefs", test_prefs },
    { "config", test_config },
    { "connfile", test_connfile },
    { "log", test_log },
    { "settings", test_settings },
    { "segments", test_segments },
    { "subtitles", test_subtitles },
    { "cyrillic", test_cyrillic },
    { "hls", test_hls },
    { "psmf", test_psmf },
    { "mp4fragment", test_mp4_fragment },
    { "streams", test_streams },
    { "playbackcache", test_playback_cache },
    { "secret", test_secret },
    { "http", test_http },
    { "api", test_api },
    { "vpn-decouple", test_vpn_decouple },
    { "music", test_music_api },
    { "profile", test_profile },
    { "cache", test_cache },
    { "preloadcursor", test_preload_cursor },
    { "streamfeed", test_stream_feed_reservation },
    { "worker", test_worker },
    { "library", test_library_nav },
    { "detailnav", test_detail_nav },
    { "playerosd", test_player_osd },
    { "nettoast", test_network_toast },
    { "inputrepeat", test_input_repeat },
    { "refresh", test_refresh },
    { "bandwidth", test_bandwidth },
    { "bandwidthworker", test_bandwidth_worker },
    { "bandwidthui", test_bandwidth_ui },
    { "update", test_update },
    { "report", test_report },
    { "volume", test_volume_ratchet },
    { "fontbundle", test_font_bundle },
    { "app", test_app },
    { "musicplay", test_music_app },
    { "integration", test_integration },
    { "wg", test_wg },
};

int main(int argc, char **argv)
{
    size_t i;
    unsigned passed = 0;
    if (argc > 1) g_filter = 1;
    snprintf(g_test_data_dir, sizeof(g_test_data_dir), "build/test-data-%ld",
             (long)getpid());
    setenv("AGLANTHA_DATA", g_test_data_dir, 1);
    if (port_init() != PF_OK) {
        fprintf(stderr, "port_init failed\n");
        return 2;
    }
    font_init();
    for (i = 0; i < PF_ARRAY_LEN(g_tests); i++) {
        if (g_filter && !strstr(g_tests[i].name, argv[1])) continue;
        g_current = g_tests[i].name;
        g_tests[i].fn();
        passed++;
    }
    /* Tests that enter the UI allocate host textures through port_tex_upload;
     * release them once for the whole run so LeakSanitizer sees a clean exit. */
    port_gfx_shutdown();
    font_shutdown();
    port_shutdown();
    printf("\n%u test groups, %d checks, %d failure(s)\n", passed, g_checks, g_failures);
    return g_failures ? 1 : 0;
}
