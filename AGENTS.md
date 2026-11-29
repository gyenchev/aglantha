# Agent notes

## Verify uncertain behavior

When unsure about platform, SDK, or external-library behavior, search the
official documentation and working project examples before changing code.
Verify assumptions instead of guessing.

## PSP test scripts

When creating `ms0:/PSP/GAME/AGLANTHA/script.txt` for a PPSSPP/capture run:

- always delete `script.txt` when testing finishes, including after a failure;
- also remove temporary `*.ppm`, capture flags and logs from the app directory.

A leftover script puts the PSP shell into scripted-input mode and ignores the
real controls, which looks like broken input until the app is restarted.
