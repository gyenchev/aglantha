# Home lanes and library visibility

Proposed Home layout and dynamic per-library visibility controls.

## Home lane order

Top to bottom:

1. **Libraries** — one chip per visible library.
2. **Continue watching** — existing resume rail.
3. **Next up** — existing next-up rail.
4. **Recently added in `<Library>`** — one rail per visible library, in the same
   order as the Libraries lane (for example `Recently added in Movies`,
   `Recently added in Shows`, `Recently added in Music`).

The existing global toggles still apply: `Home: continue watching`,
`Home: next up`, and `Home: recently added` hide their lanes, and empty lanes
are skipped. The `Home: libraries` setting becomes the per-library control
below.

## Library visibility

In **Settings → Library**, `Home: libraries` becomes a submenu row showing how
many libraries are visible (`3 shown >`). Opening it shows a **Home libraries**
submenu with a Shown/Hidden toggle for every supported Jellyfin library:

- Movies — Shown
- Shows — Shown
- Music — Shown

Toggling a library off removes its chip from the Libraries lane and omits its
`Recently added in <Library>` lane on Home. The library itself remains
available to browse/search elsewhere. The choice is stored per library and new
libraries default to Shown; if every library is hidden, the Libraries lane and
all per-library Recently added lanes disappear.
