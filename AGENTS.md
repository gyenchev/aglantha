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
- The release workflow bumps the version: every merge to `main` is a patch
  bump, the daily run is a minor bump, and a manual dispatch defaults to patch
  but can select minor. Do not bump it by hand.

## PR and patch release workflow

When asked to fix an issue or add a feature:

1. Create a branch: `fix/<slug>` or `feat/<slug>`.
2. Implement the change, run `make psp` (and relevant tests), and commit.
3. Open a PR with `gh pr create --fill`. When screenshots were requested, use
   the attachment flow below instead.
4. Unless auto-merge was explicitly requested, send the PR link to the user and
   ask for confirmation/sign-off. Do not merge before that confirmation.
5. After sign-off (or an explicit auto-merge request):
   - `gh pr merge --squash --delete-branch`
   - `git checkout main && git pull`

## PR screenshots

When the user asks for screenshots or pictures in a PR, put them only in the PR
description. Do not commit image files (PNG, JPG, PPM, ...) to the repository.

- Save the images in a temporary directory outside the repository, for example
  `/tmp/opencode/pr-shots/`.
- Reference each image in the PR body with a relative path, for example
  `![Resume popup](./02-resume-popup.png)`.
- Attach the files with the GitHub CLI `--attach` flag. It uploads them and
  rewrites the relative references in the body to permanent
  `https://github.com/user-attachments/assets/...` URLs.

For a new PR:

```sh
gh pr create --title "..." --body-file /tmp/opencode/pr-shots/body.md \
  --attach /tmp/opencode/pr-shots/01.png \
  --attach /tmp/opencode/pr-shots/02.png
```

For an existing PR:

```sh
gh pr edit <number> --body-file /tmp/opencode/pr-shots/body.md \
  --attach /tmp/opencode/pr-shots/01.png \
  --attach /tmp/opencode/pr-shots/02.png
```

Verify that the description now contains the uploaded
`github.com/user-attachments/assets` URLs and that `git status --porcelain`
shows no image files. Remove the temporary images and body file afterwards.

Only update tracked images under `docs/screenshots/` when the task explicitly
changes documentation. Keep generated captures in `build/` (gitignored)
otherwise.

## Publishing a release

Releases go through the single GitHub Actions workflow
`.github/workflows/release.yml`. It publishes a patch release for every merge
to `main`, and a minor release once a day at 04:00 UTC when `main` has new
commits since the previous minor. It can also be started on demand:

```sh
gh workflow run release.yml                       # patch, the default
gh workflow run release.yml -f bump=minor         # force a minor bump
gh workflow run release.yml -f dry_run=true       # build/test only
```

A patch run exits when `main`'s tip already carries the latest release tag. A
minor run exits when no non-release commits landed since the previous minor
tag. It reads the current version from `base/base.h`, uses the previous tag
(or the previous minor tag for a minor) as the changelog start, and uses
`tools/set_version.sh` so every tracked version mention is updated.

The workflow needs `contents: write` and `pull-requests: write` through the
repository `GITHUB_TOKEN`; the repository setting *Allow GitHub Actions to
create and approve pull requests* must stay enabled. It:

- opens and merges a `release/vX.Y.Z` PR (main requires a PR, not a direct
  push);
- tags `vX.Y.Z` on the merged main commit;
- builds `EBOOT.PBP` and `aglantha-psp.zip`;
- publishes the GitHub Release with the standard description structure:
  commit list since the previous tag, first-install steps, in-app updater and
  manual update steps, and the custom-firmware note;
- after a minor release, deletes every patch release and its tag so only the
  minor releases remain.

Do not push version-bump commits or release tags by hand. A manual dispatch with
`dry_run=true` builds and tests the artifacts without bumping, merging, or
publishing.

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
