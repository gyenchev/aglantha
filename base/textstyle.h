/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Per-byte text style used by the styled text renderer and subtitle parser.
 *
 * The low five bits index a colour palette (0 = the caller's normal colour);
 * the high bits carry rich-text attributes.  Both sides share this header so
 * the JB subtitle parser and the renderer cannot drift apart. */
#ifndef BASE_TEXTSTYLE_H
#define BASE_TEXTSTYLE_H

#define PF_STYLE_COLOR_MASK 0x1Fu
#define PF_STYLE_UNDERLINE  0x20u
#define PF_STYLE_ITALIC     0x40u
#define PF_STYLE_BOLD       0x80u

#endif
