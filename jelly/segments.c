/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/segments.h"

#include <strings.h>

int pf_segment_type_from_wire(const char *wire)
{
    if (!wire) return PF_SEG_UNKNOWN;
    if (!strcasecmp(wire, "Intro")) return PF_SEG_INTRO;
    if (!strcasecmp(wire, "Outro")) return PF_SEG_OUTRO;
    if (!strcasecmp(wire, "Credits")) return PF_SEG_OUTRO;
    if (!strcasecmp(wire, "Recap")) return PF_SEG_RECAP;
    if (!strcasecmp(wire, "Preview")) return PF_SEG_PREVIEW;
    if (!strcasecmp(wire, "Commercial")) return PF_SEG_COMMERCIAL;
    return PF_SEG_UNKNOWN;
}

const char *pf_segment_type_name(int type)
{
    switch (type) {
    case PF_SEG_INTRO: return "Intro";
    case PF_SEG_OUTRO: return "Credits";
    case PF_SEG_RECAP: return "Recap";
    case PF_SEG_PREVIEW: return "Preview";
    case PF_SEG_COMMERCIAL: return "Commercial";
    default: return "";
    }
}

static void segment_sort(PfSegment *seg, int count)
{
    int i, j;
    for (i = 1; i < count; i++) {
        PfSegment key = seg[i];
        for (j = i - 1; j >= 0 && seg[j].start_ticks > key.start_ticks; j--)
            seg[j + 1] = seg[j];
        seg[j + 1] = key;
    }
}

int jelly_parse_chapters(const PfJson *root, Chapter *out, int cap)
{
    const PfJson *arr;
    int n = 0;
    if (!root || !out || cap <= 0) return 0;
    arr = pf_json_get(root, "Chapters");
    if (!arr || arr->type != PF_JSON_ARRAY) return 0;
    {
        const PfJson *node;
        for (node = arr->v.kids.first; node && n < cap; node = node->next) {
            long long start = pf_json_int(pf_json_get(node, "StartPositionTicks"),
                                          -1);
            const char *name;
            if (start < 0) continue;
            out[n].start_ticks = start;
            name = pf_json_str(pf_json_get(node, "Name"), "");
            pf_strlcpy(out[n].name, name, sizeof(out[n].name));
            pf_sanitize(out[n].name);
            n++;
        }
    }
    return n;
}

int jelly_parse_segments(const PfJson *root, PfSegment *out, int cap)
{
    const PfJson *arr;
    int n = 0;
    if (!root || !out || cap <= 0) return 0;
    if (root->type == PF_JSON_ARRAY)
        arr = root;
    else
        arr = pf_json_get(root, "Items");
    if (!arr || arr->type != PF_JSON_ARRAY) return 0;
    {
        const PfJson *node;
        for (node = arr->v.kids.first; node && n < cap; node = node->next) {
            long long start = pf_json_int(pf_json_get(node, "StartTicks"), -1);
            long long end = pf_json_int(pf_json_get(node, "EndTicks"), -1);
            if (start < 0 || end <= start) continue;
            out[n].start_ticks = start;
            out[n].end_ticks = end;
            out[n].type = pf_segment_type_from_wire(
                pf_json_str(pf_json_get(node, "Type"), ""));
            n++;
        }
    }
    segment_sort(out, n);
    return n;
}

int pf_chapter_index_at(const Chapter *ch, int count, long long pos_ticks)
{
    int i, found = -1;
    if (!ch || count <= 0) return -1;
    for (i = 0; i < count; i++) {
        if (pos_ticks >= ch[i].start_ticks) found = i;
        else break;
    }
    return found;
}

int pf_chapter_step(const Chapter *ch, int count, long long pos_ticks,
                    int dir, long long min_gap_ticks, long long *target)
{
    int i;
    if (!ch || count <= 0 || dir == 0) return -1;
    if (dir > 0) {
        for (i = 0; i < count; i++) {
            if (ch[i].start_ticks > pos_ticks + min_gap_ticks) {
                if (target) *target = ch[i].start_ticks;
                return 0;
            }
        }
        return -1;
    }
    for (i = count - 1; i >= 0; i--) {
        if (ch[i].start_ticks < pos_ticks - min_gap_ticks) {
            if (target) *target = ch[i].start_ticks;
            return 0;
        }
    }
    return -1;
}

int pf_segment_at(const PfSegment *seg, int count, long long pos_ticks,
                  int type)
{
    int i;
    if (!seg || count <= 0) return -1;
    for (i = 0; i < count; i++) {
        if (type && seg[i].type != type) continue;
        if (pos_ticks >= seg[i].start_ticks && pos_ticks < seg[i].end_ticks)
            return i;
    }
    return -1;
}
