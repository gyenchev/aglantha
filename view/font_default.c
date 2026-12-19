/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The default UI face is linked into both binaries so text renders even when
 * no font file is present on the Memory Stick.  .incbin keeps the checkout
 * free of a generated multi-megabyte C array. */
#ifdef __psp__
#define PF_DEFAULT_FONT_PATH "../third_party/fonts/DejaVuSans.ttf"
#else
#define PF_DEFAULT_FONT_PATH "third_party/fonts/DejaVuSans.ttf"
#endif

__asm__(
    ".section .rodata\n"
    ".balign 16\n"
    ".global pf_default_font\n"
    "pf_default_font:\n"
    ".incbin \"" PF_DEFAULT_FONT_PATH "\"\n"
    ".global pf_default_font_end\n"
    "pf_default_font_end:\n"
);
