# SPDX-License-Identifier: GPL-3.0-or-later
# aglantha build
#
# Host build (tests + simulator):
#   make test        build and run the host tests
#   make sim         build the scripted host simulator
#   make psp         build EBOOT.PBP with pspdev (needs PSPDEV in PATH)
#
# Quality checks:
#   make strict      first-party sources with the full warning set
#   make test-asan   host tests with AddressSanitizer and UBSan
#   make analyze     GCC -fanalyzer on first-party sources
#   make format-check  clang-format --dry-run (skipped without clang-format)
#   make check       strict test test-asan format-check
#
# The PSP toolchain is not required for the host build.

CC       ?= cc
PYTHON   ?= python3

CFLAGS   ?= -O2 -g
CFLAGS   += -std=c99 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
            -I. -Ivpn -Ithird_party/lwip/src/include -Itests \
            -D_GNU_SOURCE -DPF_HOST_BUILD=1
LDFLAGS  ?=

# libjpeg is only needed by the host simulator to look at real posters.
# pkg-config finds it on the Linux distros; Homebrew needs its prefix; some
# systems only have the header and the library in the default search paths.
JPEG_CFLAGS := $(shell pkg-config --cflags libjpeg 2>/dev/null || \
                       pkg-config --cflags libjpeg-turbo 2>/dev/null)
JPEG_LIBS   := $(shell pkg-config --libs libjpeg 2>/dev/null || \
                       pkg-config --libs libjpeg-turbo 2>/dev/null)
ifeq ($(strip $(JPEG_LIBS)),)
JPEG_PREFIX ?= $(shell brew --prefix 2>/dev/null)
ifneq ($(JPEG_PREFIX),)
JPEG_CFLAGS := -I$(JPEG_PREFIX)/include
JPEG_LIBS   := -L$(JPEG_PREFIX)/lib -ljpeg
endif
endif
ifeq ($(strip $(JPEG_LIBS)),)
ifneq ($(wildcard /usr/include/jpeglib.h),)
JPEG_CFLAGS :=
JPEG_LIBS   := -ljpeg
endif
endif
ifneq ($(strip $(JPEG_LIBS)),)
CFLAGS  += -DPF_HAVE_JPEG=1 $(JPEG_CFLAGS)
LDFLAGS += $(JPEG_LIBS)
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

# TLS for the update/GitHub client.  mbedTLS 2.28 on pspdev, 3.x on the host;
# the code keeps to the API both versions share.
MBEDTLS_CFLAGS := $(shell pkg-config --cflags mbedtls 2>/dev/null)
MBEDTLS_LIBS   := $(shell pkg-config --libs mbedtls 2>/dev/null)
ifeq ($(strip $(MBEDTLS_LIBS)),)
ifneq ($(wildcard /opt/homebrew/opt/mbedtls),)
MBEDTLS_PREFIX ?= /opt/homebrew/opt/mbedtls
MBEDTLS_CFLAGS := -I$(MBEDTLS_PREFIX)/include
MBEDTLS_LIBS   := -L$(MBEDTLS_PREFIX)/lib -lmbedtls -lmbedx509 -lmbedcrypto
else
# Linux packages put the headers and libs on the default search path.
MBEDTLS_CFLAGS :=
MBEDTLS_LIBS   := -lmbedtls -lmbedx509 -lmbedcrypto
endif
else
MBEDTLS_LIBS   += -lmbedx509 -lmbedcrypto
endif
CFLAGS  += $(MBEDTLS_CFLAGS)
LDFLAGS += $(MBEDTLS_LIBS)
LDFLAGS += -lz

include mk/core.mk

# Host tests and the simulator share one object tree.
CONFIG      ?= host
HOST_CFLAGS := $(CFLAGS)

# Everything the PSP shares with the host, plus the host port and the
# test-only PSMF muxer.
HOST_CORE_SRC := $(PORTABLE_SRC) $(TEST_ONLY_SRC) $(THIRD_PARTY_SRC) \
                 $(PLATFORM_SRC_HOST)

TEST_SRC := $(wildcard tests/test_*.c)
TEST_BIN := build/aglantha-tests
SIM_BIN  := build/aglantha-sim

# First-party sources checked by strict/analyze (no third_party/).
FIRST_PARTY_SRC := $(PORTABLE_SRC) $(TEST_ONLY_SRC) $(PLATFORM_SRC_HOST) \
                   shell/main_host.c $(TEST_SRC)

HOST_OBJDIR := build/$(CONFIG)/obj
HOST_OBJ    := $(HOST_CORE_SRC:%.c=$(HOST_OBJDIR)/%.o)
TEST_OBJ    := $(TEST_SRC:%.c=$(HOST_OBJDIR)/%.o)
SIM_OBJ     := $(HOST_OBJDIR)/shell/main_host.o

ASAN_OBJDIR := build/asan/obj
ASAN_OBJ    := $(HOST_CORE_SRC:%.c=$(ASAN_OBJDIR)/%.o)
ASAN_TEST_OBJ := $(TEST_SRC:%.c=$(ASAN_OBJDIR)/%.o)
ASAN_BIN    := build/aglantha-tests-asan
ASAN_CFLAGS := $(HOST_CFLAGS) -fsanitize=address,undefined \
               -fno-sanitize-recover=all -fno-omit-frame-pointer
ASAN_LDFLAGS := $(LDFLAGS) -fsanitize=address,undefined

STRICT_OBJDIR := build/strict/obj
STRICT_LOG    := build/strict/warnings.log
STRICT_CFLAGS := -std=c99 -pedantic -Wall -Wextra -Wconversion \
	-Wsign-conversion -Wshadow -Wcast-align -Wstrict-prototypes -Wvla \
	-Wdouble-promotion -Wformat=2 -Wundef -Wpointer-arith \
	-Wno-unused-parameter -Wno-missing-field-initializers \
	-I. -Ivpn -Ithird_party/lwip/src/include -Itests \
	-D_GNU_SOURCE -DPF_HOST_BUILD=1 $(FREETYPE_CFLAGS) $(MBEDTLS_CFLAGS)
ifeq ($(STRICT_WERROR),1)
STRICT_CFLAGS += -Werror
endif

ANALYZE_OBJDIR := build/analyze/obj

FORMAT_DIRS := base io jelly model view page app vpn port shell tests
FORMAT_SRC  := $(shell find $(FORMAT_DIRS) -type f \
                 \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) 2>/dev/null)

# The checked-in sources are not clang-formatted yet, so CI sets CHECK_FORMAT=0
# until a separate reformatting change lands.
CHECK_FORMAT ?= 1

DIST_ZIP := build/aglantha-psp.zip
DIST_DIR := build/dist

.PHONY: all test test-asan sim psp psp-eboot dist clean icons \
        strict analyze format-check check

all: test sim

build:
	mkdir -p build

$(HOST_OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -MMD -MP -c -o $@ $<

$(ASAN_OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(ASAN_CFLAGS) -MMD -MP -c -o $@ $<

$(TEST_BIN): $(HOST_OBJ) $(TEST_OBJ) | build
	$(CC) $(HOST_CFLAGS) -o $@ $(HOST_OBJ) $(TEST_OBJ) $(LDFLAGS)

$(SIM_BIN): $(HOST_OBJ) $(SIM_OBJ) | build
	$(CC) $(HOST_CFLAGS) -o $@ $(HOST_OBJ) $(SIM_OBJ) $(LDFLAGS)

$(ASAN_BIN): $(ASAN_OBJ) $(ASAN_TEST_OBJ) | build
	$(CC) $(ASAN_CFLAGS) -o $@ $(ASAN_OBJ) $(ASAN_TEST_OBJ) $(ASAN_LDFLAGS)

-include $(HOST_OBJ:.o=.d) $(TEST_OBJ:.o=.d) $(SIM_OBJ:.o=.d)
-include $(ASAN_OBJ:.o=.d) $(ASAN_TEST_OBJ:.o=.d)

test: $(TEST_BIN)
	./$(TEST_BIN)

test-asan: $(ASAN_BIN)
	./$(ASAN_BIN)

sim: $(SIM_BIN)

strict: | build
	@mkdir -p $(STRICT_OBJDIR)
	@rm -f $(STRICT_LOG)
	@fail=0; \
	for src in $(FIRST_PARTY_SRC); do \
		obj=$(STRICT_OBJDIR)/$${src%.c}.o; \
		mkdir -p "$$(dirname "$$obj")"; \
		$(CC) $(STRICT_CFLAGS) -c "$$src" -o "$$obj" \
			2>>$(STRICT_LOG) || fail=1; \
	done; \
	warnings=$$(grep -c 'warning:' $(STRICT_LOG) 2>/dev/null || true); \
	echo "strict: $$warnings warning(s) in $(words $(FIRST_PARTY_SRC)) first-party file(s)"; \
	if [ "$$fail" -ne 0 ]; then \
		echo "strict: compile failed; see $(STRICT_LOG)" >&2; \
		grep -E 'error:' $(STRICT_LOG) >&2 || true; \
		exit 1; \
	fi

analyze: | build
	@if $(CC) --version 2>/dev/null | grep -qi clang; then \
		echo "analyze: skipped (-fanalyzer needs GCC)"; \
	else \
		mkdir -p $(ANALYZE_OBJDIR); \
		fail=0; \
		for src in $(FIRST_PARTY_SRC); do \
			obj=$(ANALYZE_OBJDIR)/$${src%.c}.o; \
			mkdir -p "$$(dirname "$$obj")"; \
			$(CC) $(HOST_CFLAGS) -fanalyzer -c "$$src" -o "$$obj" || fail=1; \
		done; \
		if [ "$$fail" -ne 0 ]; then exit 1; fi; \
	fi

format-check:
ifeq ($(CHECK_FORMAT),1)
	@if command -v clang-format >/dev/null 2>&1; then \
		clang-format --dry-run --Werror --style=file $(FORMAT_SRC); \
	else \
		echo "format-check: clang-format not found; skipping"; \
	fi
else
	@echo "format-check: skipped (CHECK_FORMAT=$(CHECK_FORMAT))"
endif

check: strict test test-asan format-check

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

# Only generated trees are removed; sources and run/ data are left alone.
clean:
	rm -rf build psp/obj
