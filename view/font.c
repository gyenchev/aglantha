/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runtime TrueType font rendering with an on-demand A8 glyph atlas. */
#include "view/font.h"
#include "base/log.h"
#include "base/mem.h"
#include "port/port.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdio.h>
#include <string.h>

#define FONT_MAX_BYTES (8u * 1024u * 1024u)
#define FONT_HASH_SIZE 4096
#define FONT_NAME_CAP  64

typedef struct FontCache {
    uint32_t cp;
    uint32_t stamp;
    int16_t  adv_q8;
    int16_t  x0, y0;
    uint16_t u, v;
    uint8_t  w, h;
    uint8_t  font;
    uint8_t  px;
    uint8_t  large;
    uint8_t  live;
} FontCache;

static uint8_t  g_atlas_small[FONT_ATLAS_W * FONT_ATLAS_H]
    __attribute__((aligned(16)));
static uint8_t  g_atlas_large[FONT_ATLAS_W * FONT_ATLAS_H]
    __attribute__((aligned(16)));
static FontCache g_cache[FONT_CELLS];
static int16_t  g_hash[FONT_HASH_SIZE];
static int      g_next_small;
static int      g_next_large;
static uint32_t g_stamp;

static FT_Library g_ft;
static FT_Face    g_face[2];
static uint8_t   *g_data[2];
static int        g_order[2] = { 0, 1 };   /* primary, then fallback */
static int        g_font_count;
static int        g_ready;
static int        g_lead_px = -1;
static int        g_lead;
static char       g_default_name[FONT_NAME_CAP] = "DejaVuSans.ttf";
static char       g_selected[FONT_NAME_CAP];

static uint32_t hash_key(uint32_t cp, int font, int px)
{
    uint32_t h = cp * 2654435761u ^ (uint32_t)(font + 1) * 2246822519u ^
                 (uint32_t)px * 3266489917u;
    h ^= h >> 13;
    return h;
}

static void cache_rebuild(void)
{
    int i;
    memset(g_hash, 0xFF, sizeof(g_hash));
    for (i = 0; i < FONT_CELLS; i++) {
        uint32_t h;
        if (!g_cache[i].live) continue;
        h = hash_key(g_cache[i].cp, g_cache[i].font, g_cache[i].px) &
            (FONT_HASH_SIZE - 1);
        while (g_hash[h] >= 0) h = (h + 1) & (FONT_HASH_SIZE - 1);
        g_hash[h] = (int16_t)i;
    }
}

static int cache_find(uint32_t cp, int font, int px)
{
    uint32_t h = hash_key(cp, font, px) & (FONT_HASH_SIZE - 1);
    for (;;) {
        int idx = g_hash[h];
        if (idx < 0) return -1;
        if (g_cache[idx].live && g_cache[idx].cp == cp &&
            g_cache[idx].font == (uint8_t)font &&
            g_cache[idx].px == (uint8_t)px) {
            g_cache[idx].stamp = ++g_stamp;
            return idx;
        }
        h = (h + 1) & (FONT_HASH_SIZE - 1);
    }
}

static int cache_alloc(uint32_t cp, int font, int px, int *evicted)
{
    int idx, first, count, cell_size, cols;
    int large = px > FONT_CELL_SMALL;

    if (large) {
        first = FONT_CELLS_SMALL;
        count = FONT_CELLS_LARGE;
        cell_size = FONT_CELL_LARGE;
        cols = FONT_COLS_LARGE;
        if (g_next_large < count) {
            idx = first + g_next_large++;
            *evicted = 0;
        } else {
            int i;
            idx = first;
            for (i = first + 1; i < first + count; i++)
                if (g_cache[i].stamp < g_cache[idx].stamp) idx = i;
            *evicted = 1;
        }
    } else {
        first = 0;
        count = FONT_CELLS_SMALL;
        cell_size = FONT_CELL_SMALL;
        cols = FONT_COLS_SMALL;
        if (g_next_small < count) {
            idx = g_next_small++;
            *evicted = 0;
        } else {
            int i;
            idx = 0;
            for (i = 1; i < count; i++)
                if (g_cache[i].stamp < g_cache[idx].stamp) idx = i;
            *evicted = 1;
        }
    }
    memset(&g_cache[idx], 0, sizeof(g_cache[idx]));
    g_cache[idx].live = 1;
    g_cache[idx].cp = cp;
    g_cache[idx].font = (uint8_t)font;
    g_cache[idx].px = (uint8_t)px;
    g_cache[idx].large = (uint8_t)large;
    g_cache[idx].stamp = ++g_stamp;
    {
        int cell = idx - first;
        g_cache[idx].u = (uint16_t)((cell % cols) * cell_size);
        g_cache[idx].v = (uint16_t)((cell / cols) * cell_size);
    }
    return idx;
}

static int render_glyph(int font, uint32_t cp, int px, int idx)
{
    FT_Face face = g_face[font];
    FT_GlyphSlot slot;
    FT_Bitmap *bm;
    uint8_t *atlas;
    int cell_size, w, h, x0, y0, copy_w, copy_h, y, pitch;

    if (!face) return 0;
    if (FT_Get_Char_Index(face, cp) == 0) return 0;
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px);
    if (FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL))
        return 0;
    slot = face->glyph;
    bm = &slot->bitmap;
    if (bm->pixel_mode != FT_PIXEL_MODE_GRAY) return 0;

    cell_size = g_cache[idx].large ? FONT_CELL_LARGE : FONT_CELL_SMALL;
    atlas = g_cache[idx].large ? g_atlas_large : g_atlas_small;
    x0 = slot->bitmap_left;
    y0 = -slot->bitmap_top;
    w = (int)bm->width;
    h = (int)bm->rows;
    g_cache[idx].x0 = (int16_t)x0;
    g_cache[idx].y0 = (int16_t)y0;
    /* FreeType advances are 26.6 fixed point; the cache wants 8.8. */
    g_cache[idx].adv_q8 = (int16_t)(slot->advance.x * 4);
    if (g_cache[idx].adv_q8 <= 0) g_cache[idx].adv_q8 = 4 * 256;

    {
        uint8_t *p = atlas + (size_t)g_cache[idx].v * FONT_ATLAS_W +
                     g_cache[idx].u;
        for (y = 0; y < cell_size; y++) {
            memset(p, 0, (size_t)cell_size);
            p += FONT_ATLAS_W;
        }
    }
    if (w <= 0 || h <= 0) {
        g_cache[idx].w = 0;
        g_cache[idx].h = 0;
        return 1;
    }
    copy_w = w > cell_size ? cell_size : w;
    copy_h = h > cell_size ? cell_size : h;
    g_cache[idx].w = (uint8_t)copy_w;
    g_cache[idx].h = (uint8_t)copy_h;
    pitch = bm->pitch;
    if (pitch < 0) pitch = -pitch;
    {
        uint8_t *dst = atlas + (size_t)g_cache[idx].v * FONT_ATLAS_W +
                       g_cache[idx].u;
        for (y = 0; y < copy_h; y++)
            memcpy(dst + (size_t)y * FONT_ATLAS_W,
                   bm->buffer + (size_t)y * (size_t)pitch, (size_t)copy_w);
    }
    port_tex_dirty(g_cache[idx].large ? PORT_TEX_FONT_LARGE : PORT_TEX_FONT,
                   g_cache[idx].u, g_cache[idx].v, cell_size, cell_size);
    return 1;
}

static void fill_glyph(const FontCache *c, FontGlyph *g)
{
    g->u = c->u;
    g->v = c->v;
    g->x0 = c->x0;
    g->y0 = c->y0;
    g->w = c->w;
    g->h = c->h;
    g->large = c->large;
    g->adv_q8 = c->adv_q8;
}

static void cache_clear(void)
{
    memset(g_atlas_small, 0, sizeof(g_atlas_small));
    memset(g_atlas_large, 0, sizeof(g_atlas_large));
    memset(g_cache, 0, sizeof(g_cache));
    memset(g_hash, 0xFF, sizeof(g_hash));
    g_next_small = 0;
    g_next_large = 0;
    g_stamp = 0;
}

static int cache_reset(void)
{
    g_lead_px = -1;
    cache_clear();
    font_bind_texture();
    return 0;
}

void font_bind_texture(void)
{
    port_tex_upload(PORT_TEX_FONT, g_atlas_small, FONT_ATLAS_W, FONT_ATLAS_H,
                    PORT_FMT_A8);
    port_tex_upload(PORT_TEX_FONT_LARGE, g_atlas_large, FONT_ATLAS_W,
                    FONT_ATLAS_H, PORT_FMT_A8);
}

static int load_font(int slot, const char *path)
{
    uint32_t size = 0;
    size_t len = 0;
    uint8_t *buf;
    if (port_fs_stat(path, &size, NULL) != PF_OK || size < 12 ||
        size > FONT_MAX_BYTES)
        return -1;
    buf = (uint8_t *)pf_mem_alloc(size);
    if (!buf) return -1;
    if (port_fs_read_file(path, buf, size, &len) != PF_OK || len < 12) {
        pf_mem_free(buf);
        return -1;
    }
    if (g_face[slot]) {
        FT_Done_Face(g_face[slot]);
        g_face[slot] = NULL;
    }
    if (FT_New_Memory_Face(g_ft, buf, (FT_Long)len, 0, &g_face[slot]) ||
        FT_Set_Pixel_Sizes(g_face[slot], 0, FONT_PIXEL_H)) {
        if (g_face[slot]) {
            FT_Done_Face(g_face[slot]);
            g_face[slot] = NULL;
        }
        pf_mem_free(buf);
        return -1;
    }
    if (g_data[slot]) pf_mem_free(g_data[slot]);
    g_data[slot] = buf;
    return 0;
}

int font_ascent(int px)
{
    FT_Face primary = g_face[g_order[0]];
    int ascent;
    if (!primary || px < 1) return 11;
    FT_Set_Pixel_Sizes(primary, 0, (FT_UInt)px);
    ascent = (int)(primary->size->metrics.ascender >> 6);
    return ascent > 0 ? ascent : 1;
}

/* Blank rows between the line top and the tallest ascender.  The ascent
 * metric sits above the glyphs, so text drawn from the line top looks lower
 * than it is; callers centre background boxes with this value. */
int font_top_leading(int px)
{
    static const char tall[] = "bdlhk";
    FT_Face primary = g_face[g_order[0]];
    int best = 0;
    int i;

    if (!primary || px < 1) return 0;
    if (px == g_lead_px) return g_lead;
    FT_Set_Pixel_Sizes(primary, 0, (FT_UInt)px);
    for (i = 0; tall[i]; i++) {
        FT_UInt gi = FT_Get_Char_Index(primary, (FT_ULong)tall[i]);
        int top;
        if (!gi || FT_Load_Glyph(primary, gi, FT_LOAD_DEFAULT)) continue;
        top = (int)((primary->glyph->metrics.horiBearingY + 32) >> 6);
        if (top > best) best = top;
    }
    if (best > 0) best = (int)(primary->size->metrics.ascender >> 6) - best;
    g_lead = best > 0 ? best : 0;
    g_lead_px = px;
    return g_lead;
}

static int has_ext(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    return !strcmp(name + n - 4, ".ttf") || !strcmp(name + n - 4, ".TTF") ||
           !strcmp(name + n - 4, ".otf") || !strcmp(name + n - 4, ".OTF");
}

typedef struct PickCtx {
    char name[FONT_NAME_CAP];
} PickCtx;

static void pick_cb(const char *name, void *ctx)
{
    PickCtx *p = (PickCtx *)ctx;
    /* macOS leaves AppleDouble metadata beside extracted files; names such as
     * ._DejaVuSans.ttf pass the extension check but are not fonts. */
    if (p->name[0] || name[0] == '.' || !has_ext(name)) return;
    pf_strlcpy(p->name, name, sizeof(p->name));
}

static int default_path(char *buf, size_t cap)
{
    snprintf(buf, cap, "%s/fonts/%s", port_data_dir(), g_default_name);
    if (port_fs_exists(buf)) return 0;
    if (!port_on_psp()) {
        snprintf(buf, cap, "third_party/fonts/%s", g_default_name);
        if (port_fs_exists(buf)) return 0;
    }
    return -1;
}

int font_init(void)
{
    char path[512];
    PickCtx pick;

    if (g_ready) return 0;
    /* A previous failed init may have left a library behind. */
    font_shutdown();
    g_order[0] = 0;
    g_order[1] = 1;
    if (FT_Init_FreeType(&g_ft)) {
        g_ft = NULL;
        pf_logf("font: FreeType init failed");
        return -1;
    }
    pf_strlcpy(g_default_name, "DejaVuSans.ttf", sizeof(g_default_name));
    if (default_path(path, sizeof(path)) != 0) {
        memset(&pick, 0, sizeof(pick));
        snprintf(path, sizeof(path), "%s/fonts", port_data_dir());
        port_fs_list_dir(path, pick_cb, &pick);
        if (!pick.name[0]) {
            pf_logf("font: no usable font in %s/fonts", port_data_dir());
            font_shutdown();
            return -1;
        }
        pf_strlcpy(g_default_name, pick.name, sizeof(g_default_name));
        if (default_path(path, sizeof(path)) != 0) {
            pf_logf("font: no usable font in %s/fonts", port_data_dir());
            font_shutdown();
            return -1;
        }
    }
    if (load_font(0, path) != 0) {
        pf_logf("font: cannot load %s", path);
        font_shutdown();
        return -1;
    }
    g_font_count = 1;
    g_ready = 1;
    pf_strlcpy(g_selected, g_default_name, sizeof(g_selected));
    cache_reset();
    pf_logf("font: %s loaded", g_default_name);
    return 0;
}

void font_shutdown(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        if (g_face[i]) {
            FT_Done_Face(g_face[i]);
            g_face[i] = NULL;
        }
        if (g_data[i]) {
            pf_mem_free(g_data[i]);
            g_data[i] = NULL;
        }
    }
    g_font_count = 0;
    g_order[0] = 0;
    g_order[1] = 1;
    g_ready = 0;
    g_selected[0] = '\0';
    g_lead_px = -1;
    cache_clear();
    if (g_ft) {
        FT_Done_FreeType(g_ft);
        g_ft = NULL;
    }
}

int font_select(const char *file)
{
    char path[512];

    if (!g_ready) return -1;
    if (!file || !file[0] || !strcmp(file, g_default_name)) {
        if (g_font_count > 1 && g_data[1]) {
            if (g_face[1]) {
                FT_Done_Face(g_face[1]);
                g_face[1] = NULL;
            }
            pf_mem_free(g_data[1]);
            g_data[1] = NULL;
        }
        g_font_count = 1;
        g_order[0] = 0;
        g_order[1] = 1;
        pf_strlcpy(g_selected, g_default_name, sizeof(g_selected));
        cache_reset();
        return 0;
    }
    snprintf(path, sizeof(path), "%s/fonts/%s", port_data_dir(), file);
    if (!port_fs_exists(path) && !port_on_psp())
        snprintf(path, sizeof(path), "third_party/fonts/%s", file);
    if (load_font(1, path) != 0) {
        pf_logf("font: cannot load %s", file);
        return -1;
    }
    g_font_count = 2;
    g_order[0] = 1;   /* the chosen face wins; DejaVu stays as fallback */
    g_order[1] = 0;
    pf_strlcpy(g_selected, file, sizeof(g_selected));
    cache_reset();
    pf_logf("font: %s loaded", file);
    return 0;
}

const char *font_selected(void)
{
    return g_selected;
}

const char *font_default_name(void)
{
    return g_default_name;
}

int font_has_glyph(uint32_t cp)
{
    int i;
    if (!g_ready) return 0;
    for (i = 0; i < g_font_count; i++)
        if (FT_Get_Char_Index(g_face[g_order[i]], cp) > 0) return 1;
    return 0;
}

int font_glyph(uint32_t cp, int px, FontGlyph *g)
{
    int font;
    if (!g_ready || !g || px < 1) return 0;
    if (px > 32) px = 32;
    for (font = 0; font < g_font_count; font++) {
        int idx, evicted;
        int slot = g_order[font];
        idx = cache_find(cp, font, px);
        if (idx >= 0) {
            fill_glyph(&g_cache[idx], g);
            return 1;
        }
        if (FT_Get_Char_Index(g_face[slot], cp) == 0) continue;
        idx = cache_alloc(cp, font, px, &evicted);
        if (!render_glyph(slot, cp, px, idx)) {
            g_cache[idx].live = 0;
            cache_rebuild();
            continue;
        }
        if (evicted) cache_rebuild();
        else {
            uint32_t h = hash_key(cp, font, px) & (FONT_HASH_SIZE - 1);
            while (g_hash[h] >= 0) h = (h + 1) & (FONT_HASH_SIZE - 1);
            g_hash[h] = (int16_t)idx;
        }
        fill_glyph(&g_cache[idx], g);
        return 1;
    }
    return 0;
}

int font_advance_q8(uint32_t cp, int px)
{
    FontGlyph g;
    if (font_glyph(cp, px, &g)) return g.adv_q8;
    return 4 * 256;
}

int font_advance(uint32_t cp, int px)
{
    return (font_advance_q8(cp, px) + 128) >> 8;
}

int font_cache_full(void)
{
    return g_next_small >= FONT_CELLS_SMALL &&
           g_next_large >= FONT_CELLS_LARGE;
}

void font_cache_trim(void)
{
    if (!g_ready) return;
    cache_clear();
}
