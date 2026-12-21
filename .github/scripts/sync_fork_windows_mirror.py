#!/usr/bin/env python3
"""Publish the latest signed Windows installer to the fork's static HTTPS directory."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import urllib.request

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

LATEST = "https://api.github.com/repos/fortruelove/crossdesk/releases/latest"
RELEASE = "https://github.com/fortruelove/crossdesk/releases/download"
ORIGIN = "https://yupu.fun/crossdesk-updates/"
VERSION = r"[0-9]+(?:\.[0-9]+){3}"


class ReleaseRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if (not req.full_url.startswith(RELEASE + "/") or
                not newurl.startswith(("https://release-assets.githubusercontent.com/",
                                       "https://objects.githubusercontent.com/"))):
            raise ValueError("Unexpected release redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url):
    return urllib.request.build_opener(ReleaseRedirect).open(
        urllib.request.Request(url, headers={"User-Agent": "CrossDesk-mirror"}), timeout=45)


def latest(version, public_key):
    with fetch(LATEST) as response:
        release = json.loads(response.read(1024 * 1024))
    if (not re.fullmatch(VERSION, version) or release["tag_name"] != "v" + version or
            release["draft"] or release["prerelease"]):
        raise ValueError("Expected the current stable release")
    match = re.search(r"<!-- crossdesk-windows-update: (.+) -->\s*\Z", release["body"])
    if not match:
        raise ValueError("Missing GitHub update signature")
    wrapper = json.loads(match[1])
    payload, signature = wrapper["payload"], wrapper["signature"]
    public_key.verify(bytes.fromhex(signature), payload.encode("utf-8"))
    package = json.loads(payload)
    filename = f"crossdesk-win-x64-{version}.exe"
    if (package["schema"] != 1 or package["platform"] != "windows-x64" or
            package["version"] != version or package["filename"] != filename or
            package["url"] != f"{RELEASE}/v{version}/{filename}" or
            package.get("mirror", ORIGIN + filename) != ORIGIN + filename or
            not 0 < package["size"] <= 2 * 1024**3 or not re.fullmatch("[0-9a-f]{64}", package["sha256"])):
        raise ValueError("Invalid signed Windows package")
    return package, {"payload": payload, "signature": signature}


def check_files(directory, filename):
    if (directory.is_symlink() or {item.name for item in directory.iterdir()} != {filename, "windows.json"}
            or any(item.is_symlink() or not item.is_file() for item in directory.iterdir())):
        raise ValueError("Unexpected mirror contents")


def publish(root, version, key, installer=None, replace_sha256=None):
    package, envelope = latest(version, key)
    current = root / "current"
    previous = None
    new = root / ("v" + version)
    if current.is_symlink():
        target = os.readlink(current)
        match = re.fullmatch(r"v(" + VERSION + r")(?:-[0-9a-f]{12})?", target)
        if not match:
            raise ValueError("Unknown mirror directory")
        previous = root / target
        old_version = match[1]
        old_name = f"crossdesk-win-x64-{old_version}.exe"
        check_files(previous, old_name)
        if tuple(map(int, old_version.split("."))) > tuple(map(int, version.split("."))):
            raise ValueError("Refusing a downgrade")
        if old_version == version:
            with (previous / old_name).open("rb") as existing:
                digest = hashlib.file_digest(existing, "sha256").hexdigest()
            if (digest == package["sha256"] and
                    json.loads((previous / "windows.json").read_bytes()) == envelope):
                print(f"Verified current {target}")
                return
            if digest != replace_sha256:
                raise ValueError("Same-version replacement needs the previous installer digest")
            new = root / f"v{version}-{package['sha256'][:12]}"
    elif current.exists():
        raise ValueError("Unknown mirror entry")
    if new.exists() or new.is_symlink():
        raise ValueError("Refusing to overwrite existing files")
    with tempfile.TemporaryDirectory(dir=root, prefix=".upload-") as temp:
        staged = Path(temp) / "files"
        staged.mkdir(mode=0o755)
        filename = package["filename"]
        path = staged / filename
        # Accept an already downloaded copy when GitHub release storage is
        # slow from the server. Apply identical checks to both inputs.
        source = installer.open("rb") if installer is not None else fetch(package["url"])
        with source, path.open("xb") as dest:
            digest = hashlib.sha256()
            while chunk := source.read(256 * 1024):
                if dest.tell() + len(chunk) > package["size"]:
                    raise ValueError("Unexpected package length")
                digest.update(chunk)
                dest.write(chunk)
            if dest.tell() != package["size"] or digest.hexdigest() != package["sha256"]:
                raise ValueError("Windows package integrity check failed")
        (staged / "windows.json").write_text(json.dumps(envelope, separators=(",", ":")), encoding="utf-8")
        check_files(staged, filename)
        if latest(version, key)[1] != envelope:
            raise ValueError("Release changed while downloading")
        link = Path(temp) / "current"
        link.symlink_to(new.name)
        staged.rename(new)
        try:
            link.replace(current)
        except OSError:
            new.rename(staged)
            raise
    if previous is not None:
        check_files(previous, old_name)
        (previous / old_name).unlink()
        (previous / "windows.json").unlink()
        previous.rmdir()
    print(f"Published v{version} ({package['size']} bytes, SHA-256 {package['sha256']})")


if __name__ == "__main__":
    import fcntl

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("public_key", help="Pinned Ed25519 public key from the installed fork")
    parser.add_argument("--installer", type=Path, help="Local copy of the GitHub release installer")
    parser.add_argument("--replace-sha256", help="Only for an approved reissue of the same version")
    args = parser.parse_args()
    base = Path("/opt/crossdesk-updates")
    if not base.is_dir() or base.is_symlink():
        raise ValueError("Missing static site root")
    os.umask(0o022)
    with (base / ".publish.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        publish(base, args.version, Ed25519PublicKey.from_public_bytes(bytes.fromhex(args.public_key)),
                args.installer, args.replace_sha256)
