"""Exercise the in-tree GD32F470 package through production assembly selection."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


FIXTURE = Path(__file__).resolve().parent


class Gd32ProductionPackage(unittest.TestCase):
    def test_selects_gpio_and_usart_without_test_support(self):
        selection = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertEqual(selection.soc_family, "gd32f4xx")
        self.assertEqual(selection.part, "GD32F470ZGT6")
        self.assertEqual(selection.provider_context.package.scope, "production")
        self.assertFalse(selection.physical_qualified)
        self.assertEqual({(item.kind, item.controller, item.mode)
                          for item in selection.controllers},
                         {("gpio", "GPIOD", "output"), ("uart", "USART0", "irq-byte-event")})

    def test_gpio_only_omits_console(self):
        selection = configure.resolve_ir(FIXTURE / "gpio-only.toml")
        self.assertEqual([(item.kind, item.controller) for item in selection.controllers],
                         [("gpio", "GPIOD")])

    def test_crc_only_selects_internal_fixed_polynomial(self):
        selection = configure.resolve_ir(FIXTURE / "crc-only.toml")
        self.assertEqual([(item.kind, item.controller, item.mode) for item in selection.controllers],
                         [("crc", "CRC", "crc32-words")])

    def test_rejects_unreviewed_uart_dma(self):
        source = (FIXTURE / "assembly.toml").read_text()
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "wrong.toml"
            path.write_text(source.replace('board_package="board"',
                'board_package="' + (FIXTURE / "board").as_posix() + '"').replace(
                    'mode="irq-byte-event"', 'mode="dma-tx"'))
            with self.assertRaisesRegex(ValueError, "[Mm]ode|does not support"):
                configure.resolve_ir(path)


if __name__ == "__main__":
    unittest.main()
