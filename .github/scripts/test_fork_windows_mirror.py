"""Offline tests for the static Windows update mirror, with an ephemeral signing key."""

import hashlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

import sign_fork_windows_update as signer
import sync_fork_windows_mirror as mirror


class MirrorTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.key = Ed25519PrivateKey.generate()
        self.data = b"dummy Windows installer"
        self.network = mock.patch.object(mirror, "fetch", side_effect=self.fetch)
        self.network.start()
        self.addCleanup(self.network.stop)
        self.version = "9.8.7.1"
        self.manifest = self.release(self.version)

    def sign(self, payload, *unused):
        return {"payload": payload, "signature": self.key.sign(payload.encode()).hex()}

    def release(self, version):
        with tempfile.TemporaryDirectory() as temp:
            installer = Path(temp) / f"crossdesk-win-x64-{version}.exe"
            installer.write_bytes(self.data)
            with mock.patch.dict(signer.os.environ, CROSSDESK_UPDATE_PRIVATE_KEY="fixture",
                                 CROSSDESK_UPDATE_PUBLIC_KEY="fixture"), \
                    mock.patch.object(signer, "sign_update", self.sign):
                envelope = signer.sign_package(installer, version, "windows-x64", installer.name)
                self.assertEqual(json.loads(envelope["payload"])["mirror"], mirror.ORIGIN + installer.name)
                linux = signer.sign_package(installer, version, "linux-amd64", installer.name)
                self.assertNotIn("mirror", json.loads(linux["payload"]))
        envelope["linux-amd64"] = {"unused": True}
        return {"tag_name": f"v{version}", "draft": False, "prerelease": False,
                "body": f"Release notes\n<!-- crossdesk-windows-update: {json.dumps(envelope)} -->\n"}

    def fetch(self, url):
        if url == mirror.LATEST:
            return io.BytesIO(json.dumps(self.manifest).encode())
        self.assertEqual(url, f"{mirror.RELEASE}/v{self.version}/crossdesk-win-x64-{self.version}.exe")
        return io.BytesIO(self.data)

    def publish(self, **kwargs):
        mirror.publish(self.root, self.version, self.key.public_key(), **kwargs)

    def test_only_signed_windows_metadata(self):
        package, envelope = mirror.latest(self.version, self.key.public_key())
        self.assertEqual(set(envelope), {"payload", "signature"})
        self.assertEqual(package["sha256"], hashlib.sha256(self.data).hexdigest())
        self.manifest["body"] = self.manifest["body"].replace("yupu.fun", "invalid.example")
        with self.assertRaises(InvalidSignature):
            self.publish()

    def test_latest_only_and_failed_update_preserves_current(self):
        try:
            self.publish()
        except OSError as error:
            if getattr(error, "winerror", 0) == 1314:
                self.skipTest("Run symlink publishing tests on Linux")
            raise
        self.publish()
        previous = (self.root / "current").resolve()
        # Reissuing an existing version requires the exact previous digest.
        old_hash = hashlib.sha256(self.data).hexdigest()
        self.data += b" new build"
        self.manifest = self.release(self.version)
        for wrong in (None, "0" * 64):
            with self.assertRaises(ValueError):
                self.publish(replace_sha256=wrong)
        self.assertEqual(previous, (self.root / "current").resolve())
        self.publish(replace_sha256=old_hash)
        self.assertFalse(previous.exists())
        previous = (self.root / "current").resolve()
        self.publish()
        self.version = "9.8.7.2"
        self.manifest = self.release(self.version)
        original = self.data
        self.data = b"X" + original[1:]
        with self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(previous, (self.root / "current").resolve())
        self.data = original
        self.publish()
        self.assertFalse(previous.exists())
        self.assertEqual({item.name for item in (self.root / "current").iterdir()},
                         {"windows.json", "crossdesk-win-x64-9.8.7.2.exe"})
        self.version = "9.8.7.1"
        self.manifest = self.release(self.version)
        with self.assertRaises(ValueError):
            self.publish()


if __name__ == "__main__":
    unittest.main()
