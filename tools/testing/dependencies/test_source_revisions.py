"""Independent fork and OS overlay revision contracts."""
from copy import deepcopy
from pathlib import Path
import tempfile
import unittest

from tools.configure.metadata import read_json
from tools.maintenance import source_revisions as revisions

ROOT = Path(__file__).resolve().parents[3]


class SourceRevisionTests(unittest.TestCase):
    def setUp(self):
        self.review = read_json(ROOT / revisions.REVIEW)

    def test_reviewed_forks_and_port_sets(self):
        revisions.verify(ROOT, self.review)
        self.assertEqual(set(self.review["forks"]), {
            "freertos", "googletest", "lwip", "letter_shell", "coremqtt",
            "mcuboot", "mbedtls", "tf_psa_crypto"})
        self.assertEqual(set(self.review["ports"]), {
            "freertos/m7-integer", "freertos/mpu", "threadx/linux"})

    def test_retention_branch_and_abbreviated_snapshot_are_not_revisions(self):
        for tag in ("main", "nexus/pins/" + "a" * 40, "nexus/foo/r0",
                    "nexus/foo/r01", "nexus/snapshot/03432e82/r1",
                    "nexus/snapshot/r2", "nexus/v1.0/r1/other"):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                self.review["forks"]["letter_shell"]["tag"] = tag
                revisions.verify(ROOT, self.review)

    def test_missing_or_substituted_revision_rejects(self):
        for name, replacement in (
                ("letter_shell", "nexus/snapshot/" + "0" * 40 + "/r1"),
                ("freertos", "nexus/V11.1.0/r1"),
                ("googletest", "nexus/v0.0.1/r1"),
                ("coremqtt", "nexus/pins/r1"),
                ("tf_psa_crypto", "nexus/mbedtls-4.3.0/r1")):
            with self.subTest(name=name), self.assertRaises(ValueError):
                review = deepcopy(self.review)
                review["forks"][name]["tag"] = replacement
                revisions.verify(ROOT, review)
        del self.review["forks"]["tf_psa_crypto"]
        with self.assertRaises(ValueError):
            revisions.verify(ROOT, self.review)

    def test_independent_revision_proof_binds_group_input_and_patch_names(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            patch = folder / "port.patch"
            patch.write_bytes(b"original\n")
            args = ("freertos/mpu", 2, "a" * 40)
            expected = revisions.port_digest(folder, *args)
            for other in (("threadx/linux", 2, args[2]), (args[0], 3, args[2]),
                          (args[0], 2, "b" * 40)):
                self.assertNotEqual(expected, revisions.port_digest(folder, *other))
            patch.write_bytes(b"original\r\n")
            self.assertNotEqual(expected, revisions.port_digest(folder, *args))
            patch.write_bytes(b"original\n")
            patch.rename(folder / "renamed.patch")
            self.assertNotEqual(expected, revisions.port_digest(folder, *args))

    def test_fail_closed_when_retiring_or_revising_a_port_set(self):
        for key, value in (("revision", True), ("revision", 0),
                           ("revision", 3), ("sha256", "0" * 64),
                           ("retire_when", " ")):
            with self.subTest(field=key), self.assertRaises(ValueError):
                review = deepcopy(self.review)
                review["ports"]["freertos/mpu"][key] = value
                revisions.verify(ROOT, review)
        del self.review["ports"]["freertos/mpu"]
        with self.assertRaises(ValueError):
            revisions.verify(ROOT, self.review)
