# PSP-style app chrome mockups

Visual-only design direction for extending the player OSD's PSP glass style to
the rest of the app (Home, Library, Detail, Settings, Search, popups and VPN).
No page code or behaviour is changed by this PR; the rendered mockups are
attached to the pull request.

## Shared direction

- Same translucent navy glass panels/pills, thin ice rim, top sheen and cyan
  focus halo/tile used by the player OSD.
- Slim dark glass header strip with a white title and right-aligned context;
  slim dark footer with button hints.
- Subtle static PSP-style wave backdrop on pages instead of flat blocks;
  content sits on glass so text remains readable.
- Selection uses the blue rounded halo and left accent bar consistently across
  rows, cards, tiles and tabs.
- Keep existing button mapping, layout density, three UI sizes and readable
  fixed-size pictograms/badges.

## Settings tab focus behaviour

The top tab pills become a real focus row in addition to the current L/R tab
shortcut:

- With a list row focused, **Up** from the first row moves focus to the active
  tab pill; **L/R** still switches tabs as before.
- With the tab bar focused, **Left/Right** moves between the tab pills and
  selects the new tab; **Down** or **Cross** returns focus to the list rows.
- Active tab when rows are focused is a calmer blue glass pill with a short
  cyan underline. When the tab bar has focus, the active pill gets the bright
  focus halo and white shadowed label, and the rows lose their selected-row
  highlight.
- Footer hints change with focus, advertising **Up Tabs** from rows and
  **Left/Right Switch / Down Rows / Cross Open** from the tab bar.

## Mockup states

1. **Home** — glass section chips, artwork cards with focus halo and progress
   bars, larger titles below the selected card.
2. **Library** — 6×2 poster grid, glass selection halo, one-line titles,
   cyan progress bars and scrollbar.
3. **Detail** — dark glass hero over artwork, overview, and glass action tiles
   with focus halo.
4. **Settings → System** — full-width glass tab bar with selected pill, row
   focus, value rows, sliders and glass toggles.
5. **Settings → System, Extra small** — same layout at 2/3 text scale with
   shorter rows and tab bar.
6. **Settings → Playback, tab bar focused** — left/right moves between top tab
   pills; rows unfocused, with Down/Cross returning to the list.
7. **Search** — glass search field, grouped results and focused result row.
8. **Popup** — audio-track sheet reusing the player panel chrome over a dimmed
   Detail page.
9. **VPN → Status** — glass tabs, status card, RX/TX tiles and focused peer row.

Mockups are rendered at 480×272 in the same framebuffer/font pipeline as the
host simulator; copies attached to the PR are 2× nearest-neighbour.
