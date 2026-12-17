# PSP-style app chrome

The app-wide shell extends the player OSD's PSP glass language to Home,
Library, Detail, Settings, Search, popups, VPN and the remaining system pages.
Shared chrome and widgets live in `view/widget.c` and `view/widget.h`; pages
inherit them through the existing layout.

## Shared chrome

- Translucent navy glass panels/pills with a thin ice rim, top sheen and cyan
  focus halo/tile.
- Slim dark glass header strip with a shadowed white title, right-aligned
  context and the VPN status pill; slim dark glass footer for button hints.
- Animated PSP-style wave backdrop: four translucent ribbons drift and
  undulate smoothly over the theme gradient with sparse dust. Ribbon edges are
  sampled per screen column and rendered as a continuous triangle strip, driven
  by a time-based quarter-wave lookup table (no per-column libm calls).
- Semantic panel fills and rims keep their bad/warn/good/accent colours.
- Selection uses the blue rounded glass halo and left accent bar for rows,
  cards and action tiles; focused posters get a glass halo/ring around the
  artwork without washing out the image.
- Existing button mapping, layout density, three UI sizes and fixed-size
  pictograms/badges are preserved.

## Settings tab focus

The top tab pills are a real focus row in addition to the existing L/R tab
shortcut:

- With a list row focused, **Up** from the first row moves focus to the active
  tab pill; **L/R** still switches tabs.
- With the tab bar focused, **Left/Right** moves between tab pills and selects
  the new tab; **Down** or **Cross** returns focus to the list rows.
- The active tab with rows focused is a calmer blue glass pill with a short
  cyan underline. With the tab bar focused it gets the bright focus halo and a
  white shadowed label, and the rows lose their selected-row highlight.
- Footer hints change with focus: **Up Tabs** from rows and **Left/Right
  Switch, Down Rows, Cross Open** from the tab bar.
- Tabs, rows, toggles and sliders use the shared glass widgets at Default,
  Small and Extra small UI sizes.

## Implementation map

- `view/widget.c`, `view/widget.h`, `port/`: glass draw helpers, animated wave
  backdrop (`port_ribbon_alpha` draws smooth column-sampled ribbons), header,
  footers, panels, row focus, focus tile, posters, buttons/actions, toggles,
  sliders and tab bars (`ui_tabs_ex` for the focused/calm states).
- `page/page_settings.c`, `app/app.h`: settings tab focus state, shared
  tabs/rows/toggles/sliders and arrow-key tab navigation.
- `page/page_home.c`, `page/page_library.c`, `page/page_detail.c`,
  `page/page_search.c`, `page/page_connect.c`, `page/page_vpn.c`,
  `page/page_now_playing.c` and `page/page_update.c`: glass chips, selection
  rows, action tiles, posters and popups consistent with the shared widgets.
- `tests/test_app.inc`: coverage for Up/Left/Right/Down/Cross settings tab
  navigation alongside the existing L/R and row tests.

## Screens

1. **Home** — glass section chips, artwork cards with focus halo and progress
   bars.
2. **Library** — 6×2 poster grid, glass selection halo, one-line titles,
   progress bars and scrollbar.
3. **Detail** — glass poster halo, overview and action tiles with focus halo.
4. **Settings → System** — full-width glass tab bar with selected pill, row
   focus, value rows, sliders and glass toggles.
5. **Settings → System, Extra small** — same layout at 2/3 text scale with
   shorter rows and tab bar.
6. **Settings → Playback, tab bar focused** — left/right moves between top tab
   pills; rows unfocused, with Down/Cross returning to the list.
7. **Search** — grouped results with glass focus row and header query/range
   context.
8. **Popup** — audio-track sheet reusing the glass panel chrome over dimmed
   Detail.
9. **VPN → Status** — glass tabs, status card, RX/TX tiles and focused peer
   row.
