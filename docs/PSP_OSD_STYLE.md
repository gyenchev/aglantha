# PSP-style player OSD mockups

Visual-only design direction for restyling the player OSD in the style of
Sony's built-in PSP video player. No behaviour, button mapping or player code
is changed by this document; the rendered mockups are attached to the review
PR.

## Reference

- Sony PSP video player **Control Panel** opened with Triangle: a grid of
  glassy white icons over the video, a blue focus halo, and the selected
  action's caption centred below the grid.
- Sony PSP **Display** overlay: title at the top edge, status pills and
  elapsed / total time at the bottom edge, with a thin blue progress rail.

## Direction

- White / ice-blue glass icons with soft dark shadows and no opaque card
  behind the icon grid.
- Cyan-blue focus halo and progress fill; translucent navy glass pills and
  panels with a thin light rim and subtle top sheen.
- Keep the existing button mapping (Triangle toggles the OSD, Cross selects,
  L/R moves focus, Circle closes).
- Keep Jellyfin-specific items reachable through the same controls:
  Subtitles and Video & audio on the function row; Back 30/10, Play/Pause,
  Forward 10/30 on the transport row.
- Restyle the in-player overlays to the same glass language: Subtitles,
  Video & audio, Chapters, Playback info, Skip Intro chip, volume OSD,
  autoplay countdown, seek preview, finished and interrupted cards.
- UI-size scaling and the readability rules for small icons/badges remain as
  implemented in the player OSD.

## Mockup states

1. Control panel — Play/Pause focused, Default scale
2. Control panel — Subtitles focused, showing caption
3. Video & audio panel
4. Subtitles panel
5. Chapters panel
6. Playback info panel
7. Skip Intro chip + volume overlay over clean video
8. Autoplay countdown card
9. Seek preview + Seeking pill
10. Playback interrupted card
11. Playback finished card

Mockups are rendered at 480×272 in the same framebuffer/font pipeline as the
host simulator; copies attached to the PR are 2× nearest-neighbour for easier
inspection.
