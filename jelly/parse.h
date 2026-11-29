/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef JELLY_PARSE_H
#define JELLY_PARSE_H

#include "base/json.h"
#include "model/item.h"

void jelly_parse_item(const PfJson *node, Item *out);
/* Accepts either a QueryResult object or a bare array. */
void jelly_parse_items(const PfJson *root, Item *dst, int cap, int *count, int *total);
int  jelly_parse_detail(const PfJson *root, ItemDetail *out);
/* Parses a MediaStreams array into audio/subtitle tracks.  Returns the count. */
int  jelly_parse_tracks(const PfJson *streams, Track *tracks, int cap);
uint32_t jelly_iso_to_unix(const char *iso);

#endif
