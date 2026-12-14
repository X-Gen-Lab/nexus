"""Reject a foreign object, short-enum compilation and damaged flash image."""
import unittest
from scripts.ci.esp_hosted import check_abi, check_image


class HostedEvidenceTests(unittest.TestCase):
    def test_compiled_providers_match_assembly(self):
        from pathlib import Path
        from scripts.ci.esp_hosted import check_providers
        root = Path("source")
        folder = root / "soc/espressif"
        bindings = [{"kind": "gpio"}, {"kind": "i2c"}]
        sources = {folder / name for name in ("gpio.c", "i2c.c", "advanced/adc.c")}
        check_providers(root, sources, bindings, extensions={"adc"})
        for wrong in (sources - {folder / "gpio.c"}, sources | {folder / "spi.c"}):
            with self.assertRaisesRegex(ValueError, "provider"):
                check_providers(root, wrong, bindings, extensions={"adc"})

    def test_direct_extensions_must_match_the_consumer(self):
        from pathlib import Path
        from scripts.ci.esp_hosted import check_providers
        root = Path("relocated/sdk")
        folder = root / "soc/espressif"
        bindings = [{"kind": "gpio"}, {"kind": "uart"}]
        ports = {folder / "gpio.c", folder / "uart.c"}
        socket = root / "integrations/esp_idf/nexus/socket.c"
        adc = folder / "advanced/adc.c"
        check_providers(root, ports, bindings, extensions=set())
        with self.assertRaisesRegex(ValueError, "wake"):
            check_providers(root, ports | {root / "io/src/mechanisms/wake.c"}, bindings,
                            extensions=set())
        check_providers(root, ports | {socket, adc}, bindings, extensions={"adc", "socket"})
        for extra in (socket, adc, folder / "advanced/twai.c", folder / "advanced/wave.c",
                      folder / "advanced/counter.c", folder / "advanced/partition.c"):
            with self.subTest(extra=extra), self.assertRaisesRegex(ValueError, "extension"):
                check_providers(root, ports | {extra}, bindings, extensions=set())
        with self.assertRaisesRegex(ValueError, "extension"):
            check_providers(root, ports | {adc}, bindings, extensions={"adc", "socket"})

    def test_reference_compiles_each_direct_extension(self):
        from pathlib import Path
        from scripts.ci.esp_hosted import check_providers
        root = Path("source")
        folder = root / "soc/espressif/advanced"
        sources = {folder / f"{name}.c" for name in ("adc", "counter", "partition", "twai", "wave")}
        sources.add(root / "integrations/esp_idf/nexus/socket.c")
        check_providers(root, sources, [])
        with self.assertRaisesRegex(ValueError, "extension"):
            check_providers(root, sources | {folder / "other.c"}, [])
        for missing in sources:
            with self.subTest(missing=missing), self.assertRaisesRegex(ValueError, "extension"):
                check_providers(root, sources - {missing}, [])

    def test_mismatched_abi(self):
        header = bytearray(52)
        header[:7] = b"\x7fELF\x01\x01\x01"
        header[16] = 1
        header[18] = 243
        header[36] = 1
        check_abi(header, "esp32c3", False, "gcc")
        with self.assertRaises(ValueError):
            check_abi(header, "esp32", False, "gcc")
        with self.assertRaises(ValueError):
            check_abi(header, "esp32c3", False, "gcc -fshort-enums")
        header[36] = 5
        with self.assertRaises(ValueError):
            check_abi(header, "esp32c3", False, "gcc")

    def test_missing_image_digest(self):
        with self.assertRaises(ValueError):
            check_image(bytes(512), bytes(52), "esp32")

    def test_atomic_providers(self):
        from scripts.ci.esp_hosted import atomic_providers
        name = "__atomic_fetch_add_4"
        data = f"libnexus.a:task.o: U {name}\n"
        linked = f"hosted_check.elf:00000100 T {name}\n"
        self.assertEqual(atomic_providers(data, linked, True), {name: "esp_libc"})
        self.assertEqual(atomic_providers("", "", False), {})
        self.assertEqual(atomic_providers(data, "", True), {})
        for bad, workaround in ((data, False), ("", True), (data + "U __atomic_load_8", True)):
            with self.assertRaises(ValueError):
                atomic_providers(bad, linked, workaround)

    def test_bound_compilers(self):
        from scripts.ci.esp_hosted import check_driver
        check_driver("esp32s3", "xtensa-esp32s3-elf-g++")
        check_driver("esp32c3", "riscv32-esp-elf-gcc")
        for driver in ("xtensa-esp32-elf-gcc", "xtensa-esp32s3-elf-ar", "gcc"):
            with self.assertRaises(ValueError):
                check_driver("esp32s3", driver)

    def test_s3_psram_link_contract(self):
        from scripts.ci.esp_hosted import expected_owners
        self.assertEqual(expected_owners(False, True), {
            **expected_owners(False),
            "__atomic_compare_exchange_4": "esp_libc",
            "__atomic_s32c1i_compare_exchange_4": "esp_libc",
            "nx_arch_atomic_storage": "nexus"})
        self.assertEqual(expected_owners(True, True), expected_owners(True))

    def test_only_exact_idf_generated_placeholder_is_empty(self):
        from pathlib import Path
        import tempfile
        from scripts.ci.esp_hosted import source_evidence
        from tools.evidence.common import EvidenceError
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            for build in (root / "build", root / "build/bootloader"):
                build.mkdir()
                marker = build / "project_elf_src_esp32.c"
                marker.touch()
                self.assertEqual(source_evidence({marker}, root, build, "esp32"),
                                 {str(marker): "e3b0c44298fc1c149afbf4c8996fb924"
                                               "27ae41e4649b934ca495991b7852b855"})
                for other in (root / marker.name, build / "project_elf_src_esp32c3.c"):
                    other.touch()
                    with self.assertRaises(EvidenceError):
                        source_evidence({marker, other}, root, build, "esp32")
                marker.write_text("int unexpected;")
                with self.assertRaises(ValueError):
                    source_evidence({marker}, root, build, "esp32")
                marker.unlink()
                with self.assertRaises(EvidenceError):
                    source_evidence({marker}, root, build, "esp32")
