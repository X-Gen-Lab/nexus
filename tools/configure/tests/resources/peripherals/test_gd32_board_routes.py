"""Public GD32 board selections preserve their reviewed wiring boundaries."""

import tempfile
import unittest
from pathlib import Path

from tools.configure import configure


class GD32BoardRoutesTests(unittest.TestCase):
    def test_status_signals_resolve_to_distinct_active_high_leds(self):
        cases = (
            ("gd32f403z_eval", "user-led.toml", "GPIOF", "PF0", 1),
            ("gd32f470_liangshan", "led-console.toml", "GPIOD", "PD7", 128),
        )
        for board, assembly, port, pin, mask in cases:
            with self.subTest(board=board):
                source = configure.ROOT / "boards" / board / "assemblies" / assembly
                result = configure.resolve_ir(source)
                status, = (item for item in result.controllers if item.id == "status")
                self.assertEqual((status.controller, status.mask, status.initial),
                                 (port, mask, 0))
                self.assertTrue(status.options.active_high)
                self.assertEqual([pad["pin"] for pad in status.pins], [pin])

    def test_internal_crc_is_an_independent_assembly_for_each_board(self):
        for board in ("gd32f403z_eval", "gd32f470_liangshan"):
            with self.subTest(board=board):
                source = configure.ROOT / "boards" / board / "assemblies/checksum.toml"
                checksum, = configure.resolve_ir(source).controllers
                self.assertEqual((checksum.id, checksum.controller, checksum.mode),
                                 ("checksum", "CRC", "crc32-words"))
                self.assertFalse(checksum.pins)

    def test_f403_rejects_ttl_on_the_db9(self):
        source = configure.ROOT / "boards/gd32f403z_eval/assemblies/user-led.toml"
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / "ttl.toml"
            assembly.write_text(source.read_text() +
                                '\n[hardware]\njp5_jp6 = "ttl_3v3"\n')
            with self.assertRaisesRegex(configure.ConfigurationError,
                                        "Unsupported Board hardware choice"):
                configure.resolve_ir(assembly)

    def test_f403_serial_requires_reviewed_board_path(self):
        source = configure.ROOT / "boards/gd32f403z_eval/assemblies/user-led.toml"
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / "serial.toml"
            assembly.write_text(source.read_text() + """
[uart.console]
binding = "console"
mode = "irq-byte-event"
baud = 115200
[uart.console.rx]
format = "events"
capacity = 4
[uart.console.irq]
priority = 5
calls_os = false
""")
            with self.assertRaisesRegex(configure.ConfigurationError,
                                        "Unknown Board binding: console"):
                configure.resolve_ir(assembly)

    def test_liangshan_rejects_second_owner_for_console(self):
        source = configure.ROOT / "boards/gd32f470_liangshan/assemblies/led-console.toml"
        reference = source.read_text()
        serial = reference[reference.index("[uart.console]"):]
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / "duplicate.toml"
            assembly.write_text(reference + "\n" + serial.replace(
                "uart.console", "uart.another"))
            with self.assertRaisesRegex(configure.ConfigurationError,
                                        "conflict|already"):
                configure.resolve_ir(assembly)
