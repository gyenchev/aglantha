# Agent notes

## Clarify first

When a bug report or feature request arrives from Telegram, inspect the relevant
code first. If reproduction steps, button mappings, or expected behavior are
ambiguous, ask concise clarifying questions in chat and wait for the answer
before modifying files.

## Build verification

- This repository uses a `Makefile` (no CMake build).
- Build the PSP binary with `make psp`; `psp-config` must be on `PATH`
  (`PSPDEV=/usr/local/pspdev`).
- Confirm the build finishes with zero errors before committing. Run
  `make test` as well when host-side logic changes.
- Build outputs are gitignored and must never be committed: `build/`, `*.o`,
  `*.d`, `*.elf`, `*.prx`, `*.pbp`, `EBOOT.PBP`, `PARAM.SFO`.

## Versioning

- The version is stored in `base/base.h` (`PF_VERSION`) and `docs/API.md`.
- Change it only with `tools/set_version.sh <old> <new>`; the script fails if a
  stale mention is left behind.
- The latest release is the highest `v*` semver tag. If no tag exists, start
  from `v0.1.0`.
- The release workflow bumps the patch version; do not bump it by hand.

## PR and patch release workflow

When asked to fix an issue or add a feature:

1. Create a branch: `fix/<slug>` or `feat/<slug>`.
2. Implement the change, run `make psp` (and relevant tests), and commit.
3. Open a PR with `gh pr create --fill`.
4. Unless auto-merge was explicitly requested, send the PR link to the user and
   ask for confirmation/sign-off. Do not merge before that confirmation.
5. After sign-off (or an explicit auto-merge request):
   - `gh pr merge --squash --delete-branch`
   - `git checkout main && git pull`

## Publishing a release

Releases are produced by the `Release` workflow
(`.github/workflows/release.yml`), which runs daily at 04:00 UTC and can also
be started manually with `gh workflow run release.yml`. If there are no commits
since the latest release, it exits without doing anything.

The workflow:

- computes the next patch version from `base/base.h`;
- runs `tools/set_version.sh`, opens a `release/vX.Y.Z` PR, and merges it
  (main requires a PR);
- tags `vX.Y.Z` on the merged main commit;
- builds `EBOOT.PBP` and `aglantha-psp.zip`;
- publishes the GitHub Release with the standard description structure:
  commit list, first-install steps, update steps, and the custom-firmware note.

Do not push version-bump commits or release tags by hand. A manual dispatch with
`dry_run=true` builds the artifacts without bumping, merging, or publishing.

## Post-sign-off build and test cleanup

Keep the toolchain, services, and git repository intact. Immediately after a
feature/fix is signed off, merged, and tagged (or when a task is cancelled):

- run `make clean` and delete `build/`, `psp/obj`, `*.o`, `*.d`, `*.elf`,
  `*.prx`, `PARAM.SFO`, and `EBOOT.PBP`;
- remove temporary test binaries, scratch textures/audio assets, debug logs,
  and `/tmp` files created during that task;
- verify `git status --porcelain` is empty;
- include the remaining free space from `df -h /` in the final Telegram
  confirmation message.

## PSP test scripts

When creating `ms0:/PSP/GAME/AGLANTHA/script.txt` for a PPSSPP/capture run:

- always delete `script.txt` when testing finishes, including after a failure;
- also remove temporary `*.ppm`, capture flags and logs from the app directory.

A leftover script puts the PSP shell into scripted-input mode and ignores the
real controls, which looks like broken input until the app is restarted.

## Verify uncertain behavior

When unsure about platform, SDK, or external-library behavior, search the
official documentation and working project examples before changing code.
Verify assumptions instead of guessing.
