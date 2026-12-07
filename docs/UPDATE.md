# Software update

Aglantha can check GitHub for a newer release, download the release zip and
install it without a helper application or a manual copy. The running EBOOT
cannot replace itself, so the download stages the new build and launches it;
the new build applies the loose files and performs the EBOOT swap on its first
frames.

Open **Settings → System → Software update**:

- **Installed** shows the running version.
- **Releases** lists the stable GitHub releases that carry an update asset,
  newest first. The first entry is the latest release. The full
  `aglantha-psp.zip` is preferred; older releases that only attach
  `EBOOT.PBP` still work.
- The left panel shows the selected release's tag, date, size and notes.
  Explicit line breaks and blank lines between paragraphs are preserved.
- **L + R** opens the selected release notes fullscreen; Up/Down scrolls.
- **Cross** asks `Install vX? Aglantha will restart.`; **Circle** backs out.
- **Square** checks again.

## Source

```
GET https://api.github.com/repos/gyenchev/aglantha/releases?per_page=10
Accept: application/vnd.github+json
```

The request goes through the TLS transport (ACC-1) and the client's usual
`User-Agent: aglantha/<version>`. It uses the normal Wi-Fi route, never the
WireGuard tunnel, so a release check works while the VPN is down or connecting.
Drafts and prereleases are skipped, as are
releases without an update asset. Up to eight stable releases are kept.
Notes keep explicit line breaks and one blank line between paragraphs;
whitespace is collapsed and the result is truncated to the UI's notes limit.

The host simulator and tests point at a fake server instead:

```sh
AGLANTHA_UPDATE_API=http://127.0.0.1:18120/api/github/releases \
    ./build/aglantha-sim --data build/sim-update
```

`AGLANTHA_UPDATE_API` is compiled in only for `PF_HOST_BUILD`; the PSP always
uses the GitHub URL.

| Settings row | Latest release and version list |
|---|---|
| ![Software update row](screenshots/self-update/update-settings.png) | ![Latest release](screenshots/self-update/update-latest.png) |

| Confirmation | Download | Ready | Manual fallback |
|---|---|---|---|
| ![Confirm](screenshots/self-update/update-confirm.png) | ![Progress](screenshots/self-update/update-progress.png) | ![Ready](screenshots/self-update/update-ready.png) | ![Fallback](screenshots/self-update/update-fallback.png) |

## Staged self-commit

The download streams the release zip to `<data>/staging/package.zip`, then
extracts it below `<data>/staging/pkg/` with zlib (`stored` and `deflate`
entries, CRC checked, paths confined to the app folder). The extracted EBOOT
is copied to `<data>/EBOOT.PBP.tmp`; the rest of the tree (fonts and any future
files) stays in the package.

Release zips are rooted at the game folder (`EBOOT.PBP` and `fonts/`), the same
files a user extracts inside `PSP/GAME/AGLANTHA/`. Zips from older releases
carry a `PSP/GAME/AGLANTHA/` prefix instead; both layouts strip to the same
tree, so an older build can install a new release and a new build can still
install an older one.

```
<data>/staging/pkg/EBOOT.PBP   staged build launched by the CFW loader
<data>/staging/pkg/fonts/...   loose files applied before font_init
<data>/EBOOT.PBP.tmp           rename source for the commit
```

`<data>` is `port_data_dir()` (`ms0:/PSP/GAME/AGLANTHA` on the PSP). Nothing
is buffered in RAM: the HTTP body is streamed, and the zip is extracted entry
by entry. A bare `EBOOT.PBP` release asset is still supported as a fallback.

When the download finishes, the worker checks the GitHub asset size and the PBP
magic (`00 50 42 50`), then writes `<data>/update.pending`:

```
v1
version=1.5.0
size=<EBOOT bytes>
package=1
pkg=ms0:/PSP/GAME/AGLANTHA/staging/pkg
target=ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP
staged=ms0:/PSP/GAME/AGLANTHA/staging/pkg/EBOOT.PBP
tmp=ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP.tmp
```

`phase=1` is implicit.  A bare-EBOOT pending file has `package=0` and an empty
`pkg` value. The UI syncs the card, flushes the log and calls the CFW
loader with the **absolute** staged path:

```c
sctrlKernelLoadExecVSHWithApitype(PSP_INIT_APITYPE_MS2, staged_path, &vsh);
```

The path must be absolute: a relative path leaves the loader in a blank boot.
`getcwd()` is not reliable after loadexec, so nothing depends on the working
directory or `argv`.

The staged build starts normally. After its first few frames, the app reads
`update.pending`:

1. No pending file → remove stale `staging/` and `EBOOT.PBP.tmp`, continue.
2. `pending.version` does not equal `PF_VERSION` → the old build booted after a
   failed launch; delete the pending file, tmp copy and staging folder.
3. `EBOOT.PBP.tmp` missing, wrong size, or not a PBP → delete the pending file
   and the tmp copy; the old EBOOT is untouched.
4. Remove `EBOOT.PBP.bak`, rename `EBOOT.PBP` → `EBOOT.PBP.bak`, rename
   `EBOOT.PBP.tmp` → `EBOOT.PBP`. If the second rename fails, restore the
   backup.
5. Sync the card, delete `update.pending`, log and toast `Updated to <version>`.

If applying the package files fails, the EBOOT swap is skipped and the old
build stays in place. The pending file is cleaned on the next boot.

The staged build keeps running from `staging/EBOOT.PBP` for the rest of that
session; the next boot from `EBOOT.PBP` removes the staging folder. A crash
anywhere before step 4 leaves the old `EBOOT.PBP` untouched, so the next boot is
an automatic rollback.

`EBOOT.PBP.bak` is kept for manual recovery. It is never deleted by the commit
or by the boot-time cleanup.

If the loader returns (it normally does not), the UI logs the return code,
removes `update.pending` and `EBOOT.PBP.tmp` so the next boot cannot retry the
failed launch, keeps `staging/EBOOT.PBP` for a manual copy in that session, and
shows the manual fallback. A reboot after that removes the stale staging folder.

## Limitations

- **TLS-only trust in v1.** The update trusts GitHub over HTTPS and validates
  the asset size and PBP magic. There is no Ed25519/signed manifest check. A
  future custom HTTP feed must add signed manifests before it can be trusted;
  the old `update.txt` idea is not wired into v1.
- **GitHub's unauthenticated API limit is 60 requests/hour per address.** A
  403/429 response shows GitHub's own message (for example `API rate limit
  exceeded`) and the page offers a retry.
- **Stable releases only.** Drafts and prereleases are hidden. Older stable
  versions are listed and can be selected, but there is no channel picker.
- **Package extraction limits.** ZIP64, encryption and methods other than
  stored/deflate are rejected. The extractor caps entries at 4,096, a file at
  8 MB and the whole package at 16 MB, and refuses absolute/`..` paths.
- **CFW with `SystemCtrlForUser` is required** for the staged launch (ARK-4/5,
  PRO, LME). The EBOOT links `-lpspsystemctrl_user`.
- **No boot-counter rollback after a post-commit crash.** Once the swap has
  happened, a build that crashes on startup must be replaced manually with
  `EBOOT.PBP.bak` from a file manager or a card reader.
- **Hardware validation is still pending.** The build, host simulator and unit
  tests exercise the list, download and commit, but the PSP loadexec and the
  rename-over-FAT swap still need a run on a real console.

## Host simulator and screenshots

`tests/ui_update_walkthrough.txt` drives the real page against the fake server
and `tools/capture_update_shots.sh` refreshes
`docs/screenshots/self-update/*.png`. The fake server's asset is a small valid
PBP; the delay is only there so the progress frame can be captured. The host has
no CFW loader, so its last frame is the manual fallback.
