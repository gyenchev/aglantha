# SPDX-License-Identifier: GPL-3.0-or-later
# aglantha build
#
# Host build (tests + simulator):
#   make test        build and run the host tests
#   make sim         build the scripted host simulator
#   make psp         build EBOOT.PBP with pspdev (needs PSPDEV in PATH)
#
# The PSP toolchain is not required for the host build.

CC       ?= cc
PYTHON   ?= python3

CFLAGS   ?= -O2 -g
CFLAGS   += -std=c99 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
            -I. -Ivpn -Ithird_party/lwip/src/include -D_GNU_SOURCE -DPF_HOST_BUILD=1
LDFLAGS  ?=

# libjpeg is only needed by the host simulator to look at real posters.
JPEG_PREFIX ?= $(shell brew --prefix 2>/dev/null)
ifneq ($(JPEG_PREFIX),)
CFLAGS  += -DPF_HAVE_JPEG=1 -I$(JPEG_PREFIX)/include
LDFLAGS += -L$(JPEG_PREFIX)/lib -ljpeg
endif

# FreeType rasterizes the UI and subtitle fonts on both host and PSP.
FREETYPE_CFLAGS ?= $(shell pkg-config --cflags freetype2 2>/dev/null)
FREETYPE_LIBS   ?= $(shell pkg-config --libs freetype2 2>/dev/null)
ifeq ($(strip $(FREETYPE_LIBS)),)
FREETYPE_PREFIX := $(shell brew --prefix freetype 2>/dev/null)
ifneq ($(FREETYPE_PREFIX),)
FREETYPE_CFLAGS := -I$(FREETYPE_PREFIX)/include/freetype2
FREETYPE_LIBS   := -L$(FREETYPE_PREFIX)/lib -lfreetype
endif
endif
CFLAGS  += $(FREETYPE_CFLAGS)
LDFLAGS += $(FREETYPE_LIBS)

CORE_SRC := \
	base/util.c base/mem.c base/arena.c base/json.c base/log.c base/prefs.c \
	base/config.c base/secret.c \
	io/http.c io/net.c \
	vpn/blake2s.c vpn/wg_crypto.c vpn/wg_config.c vpn/wg.c vpn/vpn_net.c \
	jelly/api.c jelly/parse.c jelly/image.c jelly/playback.c jelly/playback_cache.c jelly/mp4.c jelly/hls.c jelly/psmf.c jelly/videostream.c jelly/audiostream.c jelly/subtitle.c \
	model/item.c model/settings.c model/poster_cache.c model/worker.c \
	view/theme.c view/text.c view/widget.c view/font.c view/icons.c view/icon_data.c \
	page/page_home.c page/page_library.c page/page_detail.c page/page_player.c \
	page/page_settings.c page/page_connect.c page/page_diag.c page/page_vpn.c \
	app/app.c \
	third_party/lwip/src/core/init.c third_party/lwip/src/core/def.c \
	third_party/lwip/src/core/dns.c third_party/lwip/src/core/inet_chksum.c \
	third_party/lwip/src/core/ip.c third_party/lwip/src/core/mem.c \
	third_party/lwip/src/core/memp.c third_party/lwip/src/core/netif.c \
	third_party/lwip/src/core/pbuf.c third_party/lwip/src/core/stats.c \
	third_party/lwip/src/core/sys.c third_party/lwip/src/core/tcp.c \
	third_party/lwip/src/core/tcp_in.c third_party/lwip/src/core/tcp_out.c \
	third_party/lwip/src/core/timeouts.c third_party/lwip/src/core/udp.c \
	third_party/lwip/src/core/ipv4/ip4.c third_party/lwip/src/core/ipv4/ip4_addr.c \
	third_party/lwip/src/core/ipv4/ip4_frag.c third_party/lwip/src/core/ipv4/icmp.c \
	third_party/monocypher/monocypher.c \
	port/host_port.c

TEST_SRC := $(wildcard tests/test_*.c)
TEST_INC := $(wildcard tests/*.inc)
TEST_BIN := build/aglantha-tests
SIM_BIN  := build/aglantha-sim

DIST_ZIP := build/aglantha-psp.zip
DIST_DIR := build/dist

.PHONY: all test sim psp psp-eboot dist clean icons

all: test sim

build:
	mkdir -p build

$(TEST_BIN): $(CORE_SRC) $(TEST_SRC) $(TEST_INC) | build
	$(CC) $(CFLAGS) -Itests -o $@ $(CORE_SRC) $(TEST_SRC) $(LDFLAGS)

$(SIM_BIN): $(CORE_SRC) shell/main_host.c | build
	$(CC) $(CFLAGS) -o $@ $(CORE_SRC) shell/main_host.c $(LDFLAGS)

test: $(TEST_BIN)
	./$(TEST_BIN)

sim: $(SIM_BIN)

# The zip is the install artifact: EBOOT plus the bundled TTF faces.
psp: psp-eboot dist

psp-eboot:
	$(MAKE) -C psp

dist: psp-eboot | build
	rm -rf $(DIST_DIR)
	mkdir -p $(DIST_DIR)/PSP/GAME/AGLANTHA/fonts
	cp psp/EBOOT.PBP $(DIST_DIR)/PSP/GAME/AGLANTHA/
	cp third_party/fonts/*.ttf $(DIST_DIR)/PSP/GAME/AGLANTHA/fonts/
	cat third_party/fonts/*LICENSE.txt > $(DIST_DIR)/PSP/GAME/AGLANTHA/fonts/FONT-LICENSES.txt
	rm -f $(DIST_ZIP)
	cd $(DIST_DIR) && zip -qr ../aglantha-psp.zip PSP

icons:
	$(PYTHON) tools/bake_icons.py

clean:
	rm -rf build
	$(MAKE) -C psp clean 2>/dev/null || true
