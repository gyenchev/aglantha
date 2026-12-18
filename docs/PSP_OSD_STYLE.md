# PSP-style player OSD

Design direction for the player OSD in the style of Sony's built-in PSP video
player. The direction is implemented in `page/page_player.c`, `view/widget.c`
and `app/app_volume.c`; the review mockups are attached to the PR.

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
  Left/Right move within a row, Up/Down switch rows, Circle closes).
- Keep Jellyfin-specific items reachable through the same controls:
  Subtitles and Video & audio on the function row; Back 30/10, Play/Pause,
  Forward 10/30 on the transport row.
- The outer previous/forward transport buttons are **chapter-aware**:
  when a chapter exists in that direction they show the chapter-skip
  pictogram (`|◀` / `▶|`) and the caption `Previous chapter` /
  `Next chapter`; otherwise they fall back to double-triangle `-30 s` /
  `+30 s` skips with `Back 30 seconds` / `Forward 30 seconds`. The inner
  ±10 second buttons stay single-triangle skips.
- Restyle the in-player overlays to the same glass language: Subtitles,
  Video & audio, Chapters, Playback info, Skip Intro chip, volume OSD,
  autoplay countdown, seek preview, finished and interrupted cards.
- **Scaling:** tiles, pills, rails, margins, captions and text scale with
  the UI size (Default / Small / Extra small), while the glass pictograms
  keep their pixel size so they remain legible. Panels stay centred and use
  the same row-height floor and fixed label/value columns as the current OSD.
  Mockups include the control panel at all three sizes and the Subtitles
  panel at Extra small.

## Mockup states

1. Control panel — Play/Pause focused, chapter icons available
2. Control panel — Next chapter focused and caption
3. Control panel — Subtitles focused and caption
4. Control panel — fallback +30 s icon and caption when there are no chapters
5. Control panel — Small scale
6. Control panel — Extra small scale
7. Video & audio panel
8. Subtitles panel
9. Subtitles panel — Extra small scale
10. Chapters panel
11. Playback info panel
12. Skip Intro chip + volume overlay over clean video
13. Autoplay countdown card
14. Seek preview + Seeking pill
15. Playback interrupted card
16. Playback finished card

Mockups are rendered at 480×272 in the same framebuffer/font pipeline as the
host simulator; copies attached to the PR are 2× nearest-neighbour for easier
inspection.
