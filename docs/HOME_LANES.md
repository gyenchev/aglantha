# Home lanes and library visibility

Home lane layout and dynamic per-library visibility controls.

## Home lane order

Top to bottom:

1. **Libraries** — one chip per visible library.
2. **Continue watching** — existing resume rail.
3. **Next up** — existing next-up rail.
4. **Recently added in `<Library>`** — one rail per visible library that has
   its Recently added lane enabled, in the same order as the Libraries lane
   (for example `Recently added in Movies`, `Recently added in Shows`,
   `Recently added in Music`).

The existing global toggles still apply: `Home: continue watching` and
`Home: next up` hide their lanes, and empty lanes are skipped.

## Library visibility controls

Settings → Library has two per-library controls:

- **Visible libraries** (`3 shown >`) opens a submenu with a Shown/Hidden toggle
  for every supported Jellyfin library. These are the defaults and the master
  control: hiding a library removes its chip from the Libraries lane and also
  removes its `Recently added in <Library>` lane.
- **Home: recently added** (`3 shown >`) opens a submenu listing the visible
  libraries, each with its own Shown/Hidden toggle. These toggles control only
  the `Recently added in <Library>` lanes: a visible library can stay in the
  Libraries lane while its Recently added lane is hidden. Hiding a library in
  **Visible libraries** removes it from this submenu and its lane until the
  library is shown again.

By default all libraries are visible and all Recently added lanes are shown.
The choices are saved in `settings.txt` per library ID; if every library is
hidden, the corresponding Home lanes disappear. The libraries remain available
to browse/search elsewhere.

If the server's library list changes, new libraries default to shown and
stale or duplicate saved ids are pruned when Home reloads the list, so removed
libraries cannot consume the bounded toggle storage.
