#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Submit a built Aglantha release archive to PSPStore through its MCP API.

Used by the release workflow after the GitHub Release has been published for a
minor or major bump.  The access token comes from the PSPSTORE_TOKEN
environment variable (a My apps token with access to the developer's apps).
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path

DEFAULT_ENDPOINT = "https://pspstore.baboonlabs.io/mcp"
DEFAULT_SLUG = "aglantha"


class PspStoreError(RuntimeError):
    pass


class McpClient:
    def __init__(self, endpoint, token):
        self.endpoint = endpoint
        self.token = token
        self._id = 0

    def _post(self, payload):
        body = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(
            self.endpoint,
            data=body,
            method="POST",
            headers={
                "Authorization": "Bearer " + self.token,
                "Content-Type": "application/json",
                "Accept": "application/json, text/event-stream",
                "MCP-Protocol-Version": "2025-06-18",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=90) as resp:
                raw = resp.read().decode("utf-8", "replace")
                ctype = resp.headers.get("Content-Type", "")
        except urllib.error.HTTPError as exc:
            detail = exc.read().decode("utf-8", "replace")
            raise PspStoreError(
                "PSPStore MCP HTTP %d: %s" % (exc.code, detail.strip()[:600])
            ) from None
        except urllib.error.URLError as exc:
            raise PspStoreError(
                "PSPStore MCP connection failed: %s" % (exc.reason,)
            ) from None
        return self._decode(raw, ctype)

    @staticmethod
    def _decode(raw, ctype):
        raw = raw.strip()
        if not raw:
            return {}
        if "text/event-stream" in ctype:
            chunks = []
            for line in raw.splitlines():
                if line.startswith("data:"):
                    data = line[5:].strip()
                    if data and data != "[DONE]":
                        chunks.append(data)
            if not chunks:
                raise PspStoreError("PSPStore MCP returned an empty event stream")
            raw = chunks[-1]
        try:
            return json.loads(raw)
        except json.JSONDecodeError as exc:
            raise PspStoreError("PSPStore MCP returned invalid JSON: %s" % exc) from None

    def rpc(self, method, params):
        self._id += 1
        payload = {
            "jsonrpc": "2.0",
            "id": self._id,
            "method": method,
            "params": params,
        }
        reply = self._post(payload)
        if "error" in reply:
            err = reply["error"] or {}
            raise PspStoreError("PSPStore MCP error: %s" % (err.get("message") or err))
        return reply.get("result") or {}

    def initialize(self):
        self.rpc(
            "initialize",
            {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "aglantha-release", "version": "1"},
            },
        )
        try:
            self._post({"jsonrpc": "2.0", "method": "notifications/initialized"})
        except PspStoreError:
            pass

    def tool(self, name, arguments):
        result = self.rpc("tools/call", {"name": name, "arguments": arguments})
        content = result.get("content") or []
        text = "\n".join(
            item.get("text", "")
            for item in content
            if isinstance(item, dict) and item.get("type") == "text"
        )
        if result.get("isError"):
            raise PspStoreError(
                "PSPStore %s failed: %s" % (name, text.strip()[:2000] or "unknown error")
            )
        try:
            parsed = json.loads(text)
        except json.JSONDecodeError:
            parsed = None
        return text, parsed


def cap_notes(text, limit=2000):
    text = (text or "").strip()
    if len(text) <= limit:
        return text
    cut = text[:limit]
    pos = cut.rfind("\n")
    if pos > limit // 2:
        cut = cut[:pos]
    return cut.rstrip()


def get_app(client, app_id):
    text, parsed = client.tool("get_app", {"app_id": app_id})
    if not isinstance(parsed, dict):
        raise PspStoreError("PSPStore get_app returned unexpected data: %s" % text[:500])
    return parsed


def find_app(client, slug):
    text, parsed = client.tool("list_apps", {})
    apps = parsed
    if isinstance(parsed, dict):
        apps = parsed.get("apps")
    if not isinstance(apps, list):
        raise PspStoreError("PSPStore list_apps returned unexpected data: %s" % text[:500])
    for app in apps:
        if isinstance(app, dict) and app.get("slug") == slug:
            return app
    raise PspStoreError("PSPStore app %r was not found on this account" % slug)


def find_version(app, version):
    for item in app.get("versions") or []:
        if isinstance(item, dict) and str(item.get("version", "")).lstrip("v") == version:
            return item
    return None


def walk_strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for item in value.values():
            yield from walk_strings(item)
    elif isinstance(value, list):
        for item in value:
            yield from walk_strings(item)


def find_curl_command(text, parsed):
    candidates = []
    for value in walk_strings(parsed):
        value = value.strip()
        if value.startswith("curl "):
            candidates.append(value)
    if not candidates:
        for line in text.splitlines():
            line = line.strip()
            if line.startswith("curl "):
                candidates.append(line)
    if candidates:
        return candidates[0]
    raise PspStoreError(
        "PSPStore create_upload_link did not return a curl command: %s"
        % text.strip()[:1200]
    )


def rewrite_upload_command(command, package):
    try:
        argv = shlex.split(command)
    except ValueError as exc:
        raise PspStoreError("could not parse upload command: %s" % exc) from None
    if not argv or argv[0] != "curl":
        raise PspStoreError("PSPStore upload command is not curl")
    path = str(package.resolve())
    changed = False

    def swap_at(value, require_at):
        nonlocal changed
        if require_at:
            if "@" not in value:
                return value
            prefix, rest = value.split("@", 1)
            file_path, sep, tail = rest.partition(";")
            if not file_path:
                return value
            changed = True
            return prefix + "@" + path + sep + tail
        changed = True
        return path

    i = 1
    while i < len(argv):
        arg = argv[i]
        if arg in ("-F", "--form") and i + 1 < len(argv):
            argv[i + 1] = swap_at(argv[i + 1], True)
            i += 2
            continue
        if arg.startswith("--form="):
            argv[i] = "--form=" + swap_at(arg[len("--form="):], True)
        elif arg.startswith("-F") and len(arg) > 2:
            argv[i] = "-F" + swap_at(arg[2:], True)
        elif arg in ("-T", "--upload-file") and i + 1 < len(argv):
            argv[i + 1] = swap_at(argv[i + 1], False)
            i += 2
            continue
        elif arg.startswith("--upload-file="):
            argv[i] = "--upload-file=" + swap_at(arg[len("--upload-file="):], False)
        elif arg in ("-d", "--data", "--data-binary", "--data-raw") and i + 1 < len(argv):
            if argv[i + 1].startswith("@"):
                argv[i + 1] = "@" + path
                changed = True
            i += 2
            continue
        elif arg.startswith("--data-binary=@"):
            argv[i] = "--data-binary=@" + path
            changed = True
        i += 1

    if not changed:
        placeholders = ("<file>", "<path>", "PATH_TO_FILE", "FILE_PATH",
                        "YOUR_FILE", "/path/to/file", "@file", "@FILE")
        for i in range(1, len(argv)):
            for token in placeholders:
                if token in argv[i]:
                    if token.startswith("@"):
                        argv[i] = argv[i].replace(token, "@" + path)
                    else:
                        argv[i] = argv[i].replace(token, path)
                    changed = True
    if not changed:
        raise PspStoreError(
            "could not find the file argument in PSPStore upload command: %s"
            % command[:800]
        )
    return argv


def run_upload(client, app_id, version_id, package):
    text, parsed = client.tool(
        "create_upload_link",
        {"app_id": app_id, "target": "package", "version_id": version_id},
    )
    command = find_curl_command(text, parsed)
    argv = rewrite_upload_command(command, package)
    proc = subprocess.run(argv, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise PspStoreError(
            "PSPStore package upload failed (curl exit %d): %s"
            % (proc.returncode, (proc.stderr or proc.stdout).strip()[:1200])
        )
    output = (proc.stdout or "").strip()
    if output:
        try:
            result = json.loads(output)
        except json.JSONDecodeError:
            result = None
        if isinstance(result, dict) and result.get("error"):
            raise PspStoreError("PSPStore package upload failed: %s" % result["error"])
        print("upload:", output[:1000])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="MAJOR.MINOR.PATCH")
    parser.add_argument("--package", default="build/aglantha-psp.zip")
    parser.add_argument("--notes-file")
    parser.add_argument("--slug", default=DEFAULT_SLUG)
    parser.add_argument("--endpoint", default=DEFAULT_ENDPOINT)
    parser.add_argument("--token-env", default="PSPSTORE_TOKEN")
    parser.add_argument(
        "--check",
        action="store_true",
        help="read-only: report what would happen without creating or uploading",
    )
    args = parser.parse_args()

    version = args.version.lstrip("v")
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise PspStoreError("version must be MAJOR.MINOR.PATCH: %r" % args.version)
    token = os.environ.get(args.token_env, "").strip()
    if not token:
        raise PspStoreError("missing %s (PSPStore My apps access token)" % args.token_env)
    package = Path(args.package)
    notes = ""
    if args.notes_file:
        notes = cap_notes(Path(args.notes_file).read_text(encoding="utf-8"))
    if not args.check:
        if not package.is_file() or package.stat().st_size <= 0:
            raise PspStoreError("package not found or empty: %s" % package)

    client = McpClient(args.endpoint, token)
    client.initialize()
    summary = find_app(client, args.slug)
    app_id = summary.get("id")
    if not app_id:
        raise PspStoreError("PSPStore list_apps did not return an id for %s" % args.slug)
    app = get_app(client, app_id)
    existing = find_version(app, version)
    version_id = None
    if existing:
        status = str(existing.get("status", ""))
        version_id = existing.get("id")
        if status == "draft":
            print("%s already exists as a PSPStore draft (%s); resuming" % (version, version_id))
        elif status in ("approved", "pending", "in_review", "published"):
            print("%s is already on PSPStore with status %s; nothing to do" % (version, status))
            return 0
        else:
            raise PspStoreError(
                "%s already exists on PSPStore with status %s; refusing to overwrite"
                % (version, status)
            )
    elif args.check:
        print("would create PSPStore version %s for %s (%s)" % (version, args.slug, app_id))
        print("would upload %s and submit it for review" % package)
        return 0
    else:
        print("creating PSPStore version %s for %s" % (version, args.slug))
        client.tool(
            "create_version",
            {
                "app_id": app_id,
                "version": version,
                "releaseNotes": notes or ("Aglantha " + version),
            },
        )
        app = get_app(client, app_id)
        created = find_version(app, version)
        if not created or not created.get("id"):
            raise PspStoreError("PSPStore did not report the created version %s" % version)
        version_id = created["id"]

    if args.check:
        print("would upload %s to version %s and submit it for review" % (package, version_id))
        return 0

    print("uploading %s (%d bytes) to PSPStore version %s"
          % (package, package.stat().st_size, version_id))
    run_upload(client, app_id, version_id, package)

    print("submitting PSPStore version %s for review" % version)
    text, _ = client.tool(
        "submit_version", {"app_id": app_id, "version_id": version_id}
    )
    if text.strip():
        print(text.strip()[:1000])
    final = get_app(client, app_id)
    submitted = find_version(final, version)
    if submitted:
        print("PSPStore %s status: %s" % (version, submitted.get("status")))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except PspStoreError as exc:
        print("error: %s" % exc, file=sys.stderr)
        sys.exit(1)
