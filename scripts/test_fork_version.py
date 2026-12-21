"""Four-part desktop updates remain readable by existing fork clients."""

import unittest

from version import fork_version


class ForkVersionTest(unittest.TestCase):
    def test_match_upstream_tag_and_revision(self):
        for version in ("1.7.14.1", "v1.7.14-1-20261221", "1.7.14-20261221-1"):
            self.assertEqual(fork_version(version), "1.7.14.100")
            self.assertEqual(fork_version(version, 1), "1.7.14.101")
        self.assertEqual(fork_version("1.7.14.1", 99), "1.7.14.199")
        self.assertEqual(fork_version("1.7.14.2"), "1.7.14.200")
        self.assertEqual(fork_version("v1.7.14-20261221"), "1.7.14.0")

    def test_invalid_versions(self):
        for upstream, revision in [("1.7.14.1", -1), ("1.7.14.1", 100), ("1.7.14.656", 0),
                                   ("1.7.14.1.0", 0), ("1.7.14-preview", 0)]:
            with self.assertRaises(ValueError):
                fork_version(upstream, revision)


if __name__ == "__main__":
    unittest.main()
