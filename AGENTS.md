# Agent notes

## Clarify first

When a bug report or feature request arrives from Telegram, inspect the relevant
code first. If reproduction steps, button mappings, or expected behavior are
ambiguous, ask concise clarifying questions in chat and wait for the answer
before modifying files.

## Text layout spacing

There must always be visible vertical space between stacked text rows. Never
place distinct rows closer than a readable line step (`text_line_height(1)` or
the panel's row height), and keep wrapped-line leading (`text_wrap_line_height`)
visible too. Before committing UI changes, check the panel/popup coordinates
and rendered screenshots for touching or overlapping rows, not just the strings
themselves.

## Build verification

- This repository uses a `Makefile` (no CMake build).
- Build the PSP binary with `make psp`; `psp-config` must be on `PATH`
  (`PSPDEV=/usr/local/pspdev`).
- Confirm the build finishes with zero errors before committing. Run
  `make test` as well when host-side logic changes.
- Build outputs are gitignored and must never be committed: `build/`, `*.o`,
  `*.d`, `*.elf`, `*.prx`, `*.pbp`, `EBOOT.PBP`, `PARAM.SFO`.

## Local real-Jellyfin integration tests (every PR)

Every PR must be tested locally against the real Jellyfin server before asking
for review or sign-off, even if the change looks small. Local server
credentials live in the gitignored file `run/real-jellyfin.env` so they are
never committed or copied into tracked files, logs, scripts or PR text.

```sh
set -a
. run/real-jellyfin.env
set +a
tools/real_jellyfin_integration.py --out /tmp/opencode/jellyfin-integration
```

- Run the suite on the PR branch at the commit you are about to push (or after
  pushing, on the exact PR head), and keep its exit status at 0.
- Run `make test`, `make test-asan` when host logic changed, and `make psp`
  before opening/updating the PR as usual.
- If `run/real-jellyfin.env` is missing, ask the user for the server
  credentials; never invent them or hardcode them.
- Remove `/tmp/opencode/jellyfin-integration*` artifacts after the run; do not
  commit logs, screenshots or connection files.
- When chaining PRs, test each PR branch/head, not only the top branch.

## Versioning

- The version is not committed: the build sets `PF_VERSION` from the newest
  `v*` tag (`mk/core.mk`), and the release workflow passes the next version
  with `VERSION=<x.y.z>`. `base/base.h` only holds the fallback for builds
  without git.
- The latest release is the highest `v*` semver tag. If no tag exists, start
  from `v0.1.0`.
- The release workflow picks the next version: every merge to `main` is a patch
  bump, the daily run is a minor bump, and a manual dispatch defaults to patch
  but can select minor. Do not bump or tag by hand.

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
gh workflow run release.yml -f bump=major         # force a major bump
gh workflow run release.yml -f dry_run=true       # build/test only
gh workflow run release.yml -f allow_empty=true   # release even with no new commits
```

A patch run exits when `main`'s tip already carries the latest release tag. A
minor run exits when no non-release commits landed since the previous minor
tag. It reads the current version from the previous tag and passes the next one
to `make psp` as `VERSION`, so the built binary reports it. No release commit is
made: the tag points at the `main` commit that was built and tested.

The workflow needs `contents: write` through the repository `GITHUB_TOKEN`. It:

- tags `vX.Y.Z` on the `main` commit it checked out, built and tested;
- builds `EBOOT.PBP` and `aglantha-psp.zip`;
- publishes the GitHub Release with the standard description structure:
  commit list since the previous tag, first-install steps, in-app updater and
  manual update steps, and the custom-firmware note;
- for minor and major releases, uploads `aglantha-psp.zip` to PSPStore through
  its MCP endpoint (`tools/pspstore_release.py`) and submits the version for
  PSPStore review; this needs the repository secret `PSPSTORE_TOKEN` (an
  access token from PSPStore My apps). PSPStore review is asynchronous, so the
  store version may not be live immediately;
- after a minor or major release, deletes every patch release and its tag so
  only the minor/major releases remain.

Do not push release tags by hand. A manual dispatch with `dry_run=true` builds
and tests the artifacts without tagging or publishing.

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
