# SPDX-License-Identifier: GPL-3.0-or-later
# Single source list shared by the host and PSP builds.
#
# Paths are relative to the repository root.  The PSP Makefile prefixes them
# with ../ when compiling.

# Releases are tagged, not committed: the release workflow passes VERSION, and
# a dev build reports the newest tag instead of a stale checked-in number.
VERSION ?= $(shell git describe --tags --abbrev=0 --match 'v*' 2>/dev/null | sed 's/^v//')
ifneq ($(VERSION),)
CFLAGS += -DPF_VERSION=\"$(VERSION)\"
endif

# Portable first-party code used by both the host and the PSP.
PORTABLE_SRC := \
	base/util.c base/mem.c base/arena.c base/json.c base/log.c base/prefs.c \
	base/bytes.c base/str.c base/url.c base/time.c base/utf8.c base/b64.c \
	base/jsonw.c base/kv.c base/ppm.c base/netprofile.c \
	base/config.c base/secret.c base/report.c base/mem_report.c \
	io/http.c io/net.c io/tls.c \
	vpn/blake2s.c vpn/wg_crypto.c vpn/wg_config.c vpn/wg.c vpn/vpn_net.c \
	jelly/api.c jelly/parse.c jelly/image.c jelly/jpegdim.c \
	jelly/avclock.c jelly/playback.c \
	jelly/playback_cache.c jelly/mp4.c jelly/hls.c jelly/videostream.c \
	jelly/audiostream.c jelly/subtitle.c jelly/segments.c jelly/trickplay.c \
	model/item.c model/settings.c model/poster_cache.c model/bandwidth.c model/update.c model/zip.c model/worker.c \
	model/volume.c model/nw_queue.c model/nw_jobs.c model/nw_stream.c \
	model/nw_stream_fetch.c model/nw_image.c model/nw_report.c \
	model/nw_vpn.c model/nw_results.c model/nw_update.c model/nw_issue.c \
	view/theme.c view/text.c view/widget.c view/font.c view/icons.c \
	view/font_default.c view/icon_data.c view/metrics.c view/list.c \
	page/page_home.c page/page_library.c page/page_detail.c \
	page/page_now_playing.c \
	page/page_player.c page/page_settings.c page/page_connect.c \
	page/page_diag.c page/page_vpn.c page/page_search.c page/page_update.c \
	app/app.c app/app_nav.c app/app_requests.c app/app_music.c app/app_session.c \
	app/app_settings.c app/app_playback.c app/app_player.c \
	app/app_images.c app/app_dialogs.c app/app_input.c app/app_net.c \
	app/app_update.c app/app_issue.c app/app_volume.c

THIRD_PARTY_SRC := \
	third_party/lwip/src/core/init.c third_party/lwip/src/core/def.c \
	third_party/lwip/src/core/dns.c third_party/lwip/src/core/inet_chksum.c \
	third_party/lwip/src/core/ip.c third_party/lwip/src/core/mem.c \
	third_party/lwip/src/core/memp.c third_party/lwip/src/core/netif.c \
	third_party/lwip/src/core/pbuf.c third_party/lwip/src/core/stats.c \
	third_party/lwip/src/core/sys.c third_party/lwip/src/core/tcp.c \
	third_party/lwip/src/core/tcp_in.c third_party/lwip/src/core/tcp_out.c \
	third_party/lwip/src/core/timeouts.c third_party/lwip/src/core/udp.c \
	third_party/lwip/src/core/ipv4/ip4.c \
	third_party/lwip/src/core/ipv4/ip4_addr.c \
	third_party/lwip/src/core/ipv4/ip4_frag.c \
	third_party/lwip/src/core/ipv4/icmp.c \
	third_party/monocypher/monocypher.c

# The PSMF muxer is only exercised by the host tests; the PSP uses sceMpeg.
TEST_ONLY_SRC := jelly/psmf.c

PLATFORM_SRC_HOST := port/host_port.c
PLATFORM_SRC_PSP  := port/psp_port.c port/psp_media.c port/psp_mem.c port/psp_volume.c
