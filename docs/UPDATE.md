# In-app update check

Aglantha can look for a newer build and download it to the Memory Stick. It
**does not replace the running EBOOT**: it writes `EBOOT.PBP.new` or
`aglantha-psp.zip` next to the app and asks you to swap the file after quitting.

## Why not GitHub releases directly?

GitHub's releases API and release assets are **HTTPS-only**, and this client has
no TLS stack (ACC-1 was not selected). The PSP cannot reach
`https://api.github.com` or `https://github.com/...` directly, so pretending it
could would only produce a confusing network error.

Instead the check uses a **plain-HTTP manifest** on your LAN, a NAS or any HTTP
server you control. Put the release files there as well.

## Manifest format

`update.txt` is a small text file. Blank lines, `#` comments and unknown keys are
ignored, so newer tools can add fields without breaking older clients.

```
version=1.5.0
url=http://192.168.1.10/aglantha/EBOOT.PBP
size=1345678
notes=Fixed subtitle centring.
notes=Added diagnostics export.
```

| Key | Meaning |
|---|---|
| `version` | Required. Dotted numeric version; `1.10.0` is newer than `1.9.9`. A `v` prefix and suffixes such as `-beta` are ignored. |
| `url` | Required. `http://` URL of `EBOOT.PBP` or `aglantha-psp.zip`. A root-relative URL such as `/aglantha/EBOOT.PBP` is resolved against the manifest URL. `https://` is rejected with a clear message. |
| `size` | Optional. Exact byte count. When present, a short download is deleted instead of left on the card. |
| `notes` | Optional and repeatable. Each line is shown on the update screen; repeat the key for multiple lines. |

## Where the manifest is read from

1. `update_url` in `settings.txt` (Settings → System → **Update source**), when
   set. Host builds also accept `AGLANTHA_UPDATE_URL` for the simulator and
   tests.
2. Otherwise `update.txt` in the app directory, next to `EBOOT.PBP`.

If neither exists the update screen says so and explains how to set it up.

## Installing what was downloaded

1. Quit Aglantha with its own **Quit** entry so the worker and any open file are
   closed.
2. Connect the Memory Stick to a PC or use the PSP's USB mode.
3. In `PSP/GAME/AGLANTHA/`:
   - for `EBOOT.PBP.new`: rename `EBOOT.PBP` to `EBOOT.PBP.old` (or delete it)
     and rename `EBOOT.PBP.new` to `EBOOT.PBP`;
   - for `aglantha-psp.zip`: extract it at the root of the Memory Stick.
4. Keep the `fonts/` folder, `settings.txt`, `settings.txt.secrets` and
   `cache/` in place so preferences and the poster cache survive.

## Limitations

- Plain HTTP only. Use it on a trusted LAN; there is no TLS and no certificate
  pinning.
- The manifest and download are **not signed**. The client checks that the
  declared size matches and nothing else. Only point `update_url` at a host you
  control.
- The app cannot replace its own EBOOT while it is running, and it does not try
  to relaunch or reboot the console.
- The URL field is bounded (300 characters, short path) to fit the PSP's static
  buffers.
- GitHub's HTTPS API and release assets require TLS (ACC-1). Until that lands,
  a plain-HTTP mirror of the release files is the supported path.
