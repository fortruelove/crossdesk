#!/usr/bin/env python3
"""Write the signed update envelope for the fork's GitHub release notes."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re

from update_version_manifest import sign_update


def sign_package(artifact: Path, version: str, platform: str, filename: str):
    if artifact.name != filename:
        raise ValueError(f"expected package named {filename}")
    size = artifact.stat().st_size
    if not 0 < size <= 2 * 1024**3:
        raise ValueError("package size is outside the updater's supported range")
    with artifact.open("rb") as installer:
        checksum = hashlib.file_digest(installer, "sha256").hexdigest()

    payload = json.dumps(
        {
            "schema": 1,
            "platform": platform,
            "version": version,
            "filename": filename,
            "url": (
                "https://github.com/fortruelove/crossdesk/releases/download/"
                f"v{version}/{filename}"
            ),
            # Only Windows installers opt in. Older readers still verify and
            # download the canonical GitHub URL in the same signed payload.
            **({"mirror": f"https://yupu.fun/crossdesk-updates/{filename}"}
               if platform == "windows-x64" else {}),
            "size": size,
            "sha256": checksum,
        },
        separators=(",", ":"),
    )
    return sign_update(
        payload,
        os.environ["CROSSDESK_UPDATE_PRIVATE_KEY"],
        os.environ["CROSSDESK_UPDATE_PUBLIC_KEY"],
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("installer", type=Path)
    parser.add_argument("--linux", type=Path, help="Include the amd64 DEB in this release")
    args = parser.parse_args()

    version = args.version
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){2,3}", version):
        parser.error("expected a numeric fork release version")
    # Preserve the final line consumed by 1.7.7.2. Each platform independently
    # verifies the exact payload that binds its own filename, URL and hash.
    envelope = sign_package(args.installer, version, "windows-x64",
                            f"crossdesk-win-x64-{version}.exe")
    if args.linux:
        envelope["linux-amd64"] = sign_package(args.linux, version, "linux-amd64",
                                               f"crossdesk-linux-amd64-{version}.deb")
    print(f"<!-- crossdesk-windows-update: {json.dumps(envelope, separators=(',', ':'))} -->")


if __name__ == "__main__":
    main()
