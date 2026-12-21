/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PAGE_PAGE_H
#define PAGE_PAGE_H

#include "app/app.h"

void page_connect_enter(App *a);
/* Focus the Network button and ask for the Wi-Fi dialog on the next frame. */
void page_connect_prompt_network(App *a);
void page_connect_draw(App *a);
void page_connect_input(App *a, PfKey key);

void page_home_enter(App *a);
void page_home_draw(App *a);
void page_home_input(App *a, PfKey key);

void page_library_enter(App *a);
void page_library_draw(App *a);
void page_library_input(App *a, PfKey key);
int  page_library_page_size(const App *a);
void page_library_search(App *a);
void page_library_start(App *a);

void page_search_enter(App *a);
void page_search_draw(App *a);
void page_search_input(App *a, PfKey key);
/* Applies an OSK result: trims it, records it as recent and loads page 0. */
void page_search_set_query(App *a, const char *text);

void page_detail_enter(App *a);
void page_detail_draw(App *a);
void page_detail_input(App *a, PfKey key);
/* Number of action tiles on the current detail page (0 when not loaded). */
int  page_detail_action_count(const App *a);

void page_player_enter(App *a);
void page_player_draw(App *a);
void page_player_input(App *a, PfKey key);
/* Auto-hides the OSD after inactivity; called once per frame. */
void page_player_tick(App *a);

void page_settings_enter(App *a);
void page_settings_draw(App *a);
void page_settings_input(App *a, PfKey key);
/* Font picker rows: 0 is the bundled default, then optional faces. */
int         page_settings_font_choice_count(void);
const char *page_settings_font_choice(int index);

void page_diag_enter(App *a);
void page_diag_draw(App *a);
void page_diag_input(App *a, PfKey key);

void page_now_playing_enter(App *a);
void page_now_playing_draw(App *a);
void page_now_playing_input(App *a, PfKey key);

void page_vpn_enter(App *a);
void page_vpn_draw(App *a);
void page_vpn_input(App *a, PfKey key);

void page_update_enter(App *a);
void page_update_draw(App *a);
void page_update_input(App *a, PfKey key);

void page_update_notes_enter(App *a);
void page_update_notes_draw(App *a);
void page_update_notes_input(App *a, PfKey key);

/* shared helpers */
int  page_home_section_count(const App *a);
int  page_home_section_items(const App *a, int section, const Item **items,
                             const char **label);
void page_home_refresh(App *a);
void page_library_apply_sort(App *a);
void page_detail_default_tracks(App *a, Page *p, ItemDetail *d);

#endif
