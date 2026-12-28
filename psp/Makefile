# SPDX-License-Identifier: GPL-3.0-or-later
# aglantha PSP build.  Requires pspdev in PATH (psp-config must work).
TARGET = aglantha
PSPSDK := $(shell psp-config --pspsdk-path)
PSPDEV ?= $(shell psp-config --pspdev-path)

ROOT := ..
CONFIG := psp

BUILD_PRX = 0
PSP_FW_VERSION = 660
PSP_LARGE_MEMORY = 0
PSP_EBOOT_TITLE = Aglantha$(if $(VERSION), v$(VERSION))
PSP_EBOOT_ICON = icon0.png
PSP_EBOOT_PIC1 = pic1.png
EXTRA_TARGETS = EBOOT.PBP

# -G0 keeps small data in the normal segments.  Section GC is deliberately
# off: it strips the import-stub sections that psp-fixup-imports needs.
CFLAGS = -O2 -G0 \
         -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
         -std=c99 -Wno-format-truncation -I.. -I../vpn -I../third_party/lwip/src/include \
         -I$(PSPDEV)/psp/include/freetype2 -MMD -MP
LDFLAGS =
LIBS = -lpspgu -lpsputility -lpspjpeg -lpsppower -lpspaudio -lpspaudiocodec -lpspmp3 -lpsprtc \
       -lpspnet_inet -lpspnet_resolver -lpspwlan -lpspsystemctrl_user \
       -lpspkubridge \
       -lfreetype -lpng16 -lz -lbz2 \
       -lmbedtls -lmbedx509 -lmbedcrypto -lm

include $(ROOT)/mk/core.mk

# One object tree for the PSP build; nothing is written next to the sources.
OBJDIR := $(ROOT)/build/$(CONFIG)/obj
PSP_SRC := $(PORTABLE_SRC) $(THIRD_PARTY_SRC) $(PLATFORM_SRC_PSP) \
           shell/main_psp.c
OBJS := $(addprefix $(OBJDIR)/,$(PSP_SRC:.c=.o)) $(OBJDIR)/sceMpegNal.o \
        $(OBJDIR)/sceUtilityLatest.o

ifneq ($(wildcard $(PSPSDK)/lib/build.mak),)
include $(PSPSDK)/lib/build.mak
else
.PHONY: all clean
all:
	@echo "pspdev not found: install pspdev and put psp-config on PATH" >&2; \
	exit 1
clean:
	rm -rf $(ROOT)/build/psp
endif

$(OBJDIR)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OBJDIR)/sceMpegNal.o: sceMpegNal.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c -o $@ $<

$(OBJDIR)/sceUtilityLatest.o: sceUtilityLatest.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c -o $@ $<

-include $(OBJS:.o=.d)

.PHONY: assets
assets:
	python3 ../tools/bake_art.py

# build.mak pulls prxexports.o for PRX builds; a plain EBOOT does not need it.
EXPORT_OBJ =
