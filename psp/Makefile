# SPDX-License-Identifier: GPL-3.0-or-later
# aglantha PSP build.  Requires pspdev in PATH (psp-config must work).
TARGET = aglantha
PSPSDK := $(shell psp-config --pspsdk-path)
PSPDEV ?= $(shell psp-config --pspdev-path)

BUILD_PRX = 0
PSP_FW_VERSION = 660
PSP_LARGE_MEMORY = 0
PSP_EBOOT_TITLE = Aglantha - a Jellyfin client
PSP_EBOOT_ICON = icon0.png
PSP_EBOOT_PIC1 = pic1.png
EXTRA_TARGETS = EBOOT.PBP

CFLAGS = -O2 -G0 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
         -std=c99 -Wno-format-truncation -I.. -I../vpn -I../third_party/lwip/src/include \
         -I$(PSPDEV)/psp/include/freetype2 -MMD -MP
LIBS = -lpspgu -lpsputility -lpspjpeg -lpsppower -lpspaudio -lpspaudiocodec -lpsprtc \
       -lpspnet_inet -lpspnet_resolver -lpspwlan -lfreetype -lpng16 -lz -lbz2 -lm

CORE = \
	../base/util.c ../base/mem.c ../base/arena.c ../base/json.c \
	../base/log.c ../base/prefs.c ../base/config.c ../base/secret.c \
	../io/http.c ../io/net.c \
	../vpn/blake2s.c ../vpn/wg_crypto.c ../vpn/wg_config.c ../vpn/wg.c \
	../vpn/vpn_net.c \
	../third_party/monocypher/monocypher.c \
	../jelly/api.c ../jelly/parse.c ../jelly/image.c ../jelly/playback.c ../jelly/playback_cache.c ../jelly/mp4.c ../jelly/hls.c ../jelly/videostream.c ../jelly/audiostream.c ../jelly/subtitle.c \
	../model/item.c ../model/settings.c ../model/poster_cache.c ../model/worker.c \
	../view/theme.c ../view/text.c ../view/widget.c ../view/font.c \
	../view/icons.c ../view/icon_data.c \
	../page/page_home.c ../page/page_library.c ../page/page_detail.c \
	../page/page_player.c ../page/page_settings.c ../page/page_connect.c \
	../page/page_diag.c ../page/page_vpn.c \
	../app/app.c \
	../third_party/lwip/src/core/init.c ../third_party/lwip/src/core/def.c \
	../third_party/lwip/src/core/dns.c ../third_party/lwip/src/core/inet_chksum.c \
	../third_party/lwip/src/core/ip.c ../third_party/lwip/src/core/mem.c \
	../third_party/lwip/src/core/memp.c ../third_party/lwip/src/core/netif.c \
	../third_party/lwip/src/core/pbuf.c ../third_party/lwip/src/core/stats.c \
	../third_party/lwip/src/core/sys.c ../third_party/lwip/src/core/tcp.c \
	../third_party/lwip/src/core/tcp_in.c ../third_party/lwip/src/core/tcp_out.c \
	../third_party/lwip/src/core/timeouts.c ../third_party/lwip/src/core/udp.c \
	../third_party/lwip/src/core/ipv4/ip4.c ../third_party/lwip/src/core/ipv4/ip4_addr.c \
	../third_party/lwip/src/core/ipv4/ip4_frag.c ../third_party/lwip/src/core/ipv4/icmp.c \
	../port/psp_port.c \
	../shell/main_psp.c

OBJS = $(CORE:.c=.o) sceMpegNal.o

include $(PSPSDK)/lib/build.mak

sceMpegNal.o: sceMpegNal.S
	$(CC) $(ASFLAGS) -c -o $@ $<

-include $(OBJS:.o=.d)

.PHONY: assets
assets:
	python3 ../tools/bake_art.py

# build.mak pulls prxexports.o for PRX builds; a plain EBOOT does not need it.
EXPORT_OBJ =
