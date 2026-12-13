"""Negative controls for the ESP-IDF host contract."""
import unittest
from tools.esp_idf.identity import verify_revision


class IdentityTests(unittest.TestCase):
    def test_exact_pins(self):
        lock = dict(commit="a", submodules={"sdk/child": "b"})
        verify_revision(lock, "a", [" b sdk/child (v1)"])
        for head, lines in (("z", [" b sdk/child"]), ("a", []),
                            ("a", ["+b sdk/child"]), ("a", [" c sdk/child"]),
                            ("a", [" b sdk/child", " d unlisted"])):
            with self.subTest(head=head, lines=lines), self.assertRaises(ValueError):
                verify_revision(lock, head, lines)

    def test_compiler_substitution(self):
        from pathlib import Path
        import tempfile
        import hashlib
        from tools.esp_idf.identity import verify_tools
        with tempfile.TemporaryDirectory() as tmp:
            driver = Path(tmp) / "bin/riscv32-esp-elf-gcc"
            driver.parent.mkdir()
            driver.write_bytes(b"gcc")
            expected = {"bin/" + driver.name: hashlib.sha256(b"gcc").hexdigest()}
            verify_tools(driver, expected)
            driver.write_bytes(b"g++")
            with self.assertRaises(ValueError):
                verify_tools(driver, expected)
