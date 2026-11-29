/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/icons.h"
#include "port/port.h"

void ui_icons_init(void)
{
    port_tex_upload(PORT_TEX_ICONS, icon_atlas_pixels, UI_ICON_ATLAS_W,
                    UI_ICON_ATLAS_H, PORT_FMT_RGBA8888);
}

int ui_icon_index(uint32_t codepoint)
{
    if (codepoint >= 0xE000 && codepoint < 0xE000 + UI_ICON_COUNT)
        return (int)(codepoint - 0xE000);
    return -1;
}
