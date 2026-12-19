# Updating Aglantha

## In-app update

Open **Settings → System → Software update**. The page checks GitHub and lists
the stable releases that carry an update asset, newest first.

- Up/Down selects a release; the right panel shows its tag, date, size and notes.
- **L + R** opens the notes fullscreen; Up/Down scrolls.
- **Cross** asks for confirmation and installs the selected release.
- **Square** checks again. **Circle** backs out.

Aglantha prefers the full `aglantha-psp.zip`, so the extra `fonts/` and any
future loose files are updated too. Older releases that only attach a bare
`EBOOT.PBP` still work; the default font is bundled inside the executable. It downloads the asset with download progress, then shows install progress
while unpacking and staging the update. The restart notice waits three seconds
so it can be read before the new build starts. The new build replaces
`EBOOT.PBP`, applies the bundled files, then deletes the staged copy. Settings,
cache and credentials are preserved.

If the automatic restart does not happen, the app shows a manual fallback.
Reboot once; the next start cleans up the unfinished staging.

## Manual update

1. Download `aglantha-psp.zip` from the
   [releases page](https://github.com/gyenchev/aglantha/releases).
2. Extract it inside `PSP/GAME/AGLANTHA/`, replacing `EBOOT.PBP` and the
   optional `fonts/` folder. The zip is rooted at the game folder.
3. Keep your existing `settings.txt`, `settings.txt.secrets`,
   `wireguard.conf` and `cache/` files; only the program files need replacing.

Older releases used a `PSP/GAME/AGLANTHA/` prefix inside the zip. The in-app
updater accepts both layouts, so an older build can install a newer release and
vice versa.

## Notes and limits

- The updater trusts GitHub over HTTPS and checks the asset size and PBP magic.
  There is no signed manifest; a future non-GitHub feed would need one.
- GitHub's unauthenticated API allows 60 requests per hour. A 403/429 shows
  GitHub's message and the page offers a retry.
- Drafts and prereleases are hidden; older stable versions can be selected.
- The staged launch needs custom firmware with `SystemCtrlForUser` (ARK-4/5,
  PRO or LME).
- `EBOOT.PBP.bak` is kept for manual recovery. If a new build crashes after
  the swap, copy the backup back with a file manager or card reader. A crash
  before the swap leaves the old EBOOT untouched and boot cleans up the staging.
- ZIP64, encrypted archives and compression methods other than stored/deflate
  are rejected. Packages are capped at 16 MB, single files at 8 MB.
