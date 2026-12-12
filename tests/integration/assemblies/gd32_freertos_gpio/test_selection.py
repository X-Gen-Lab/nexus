"""Admit the two static GPIO tasks and reject unreviewed board/kernel combinations."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
BOARDS = (("gd32f403z_eval", "GD32F403ZET6", "gpio-pf0", 7999),
          ("gd32f470_liangshan", "GD32F470ZGT6", "gpio-pd7", 15999))


class Gd32FreeRtosGpio(unittest.TestCase):
    def test_exact_public_selections(self):
        for board, part, route, reload in BOARDS:
            with self.subTest(board=board):
                selected = configure.resolve_ir(ROOT / "boards" / board / "assemblies/freertos-led.toml")
                self.assertEqual(selected.part, part)
                self.assertFalse(selected.physical_qualified)
                self.assertEqual([(item.route, item.mode) for item in selected.controllers],
                                 [(route, "output")])
                k = selected.kernel
                self.assertEqual((k.profile, k.kernel_port, k.tick_source, k.tick_hz,
                                  k.tick_reload, k.syscall_priority),
                                 ("minimal", "GCC/ARM_CM4F", "systick", 1000, reload, 5))

    def test_board_identity_and_kernel_rejections(self):
        for board, _, _, _ in BOARDS:
            directory = ROOT / "boards" / board
            source = (directory / "assemblies/freertos-led.toml").read_text()
            with tempfile.TemporaryDirectory() as temporary:
                area = Path(temporary)
                assembly = area / "app.toml"
                copied = area / "copy"
                copied.mkdir()
                definition = json.loads((directory / "board.json").read_text())
                next(b for b in definition["bindings"] if b["id"] == "status")["id"] = "other"
                (copied / "board.json").write_text(json.dumps(definition))
                variants = {
                    "copied official identity with a changed LED binding": source.replace(
                        f'board = "{board}"', 'board_package = "copy"').replace(
                        'binding = "status"', 'binding = "other"'),
                    "timing override": source.replace('profile = "minimal"',
                        'profile = "minimal"\ntick_hz = 500'),
                    "IRQ ceiling": source.replace('profile = "minimal"',
                        'profile = "minimal"\nsyscall_priority = 3'),
                    "external tick": source.replace('profile = "minimal"',
                        'profile = "minimal"\ntick_source = "external"'),
                    "lowpower": source.replace('profile = "minimal"', 'profile = "lowpower"'),
                    "diagnostics": source.replace('profile = "minimal"', 'profile = "diagnostic"'),
                    "unreviewed peripheral": source + '\n[crc.checksum]\nbinding="checksum"\nmode="crc32-words"\n',
                    "empty": source[:source.index("[gpio.status]")],
                }
                for label, variant in variants.items():
                    with self.subTest(board=board, label=label):
                        assembly.write_text(variant)
                        with self.assertRaisesRegex(ValueError, "reviewed FreeRTOS"):
                            configure.resolve_ir(assembly)

    def test_kernel_callable_uart_irq_and_dma_cannot_enter_gpio_scope(self):
        board = ROOT / "boards/gd32f470_liangshan/assemblies"
        source = (board / "led-console.toml").read_text().replace(
            'backend = "baremetal"', 'backend = "freertos"').replace(
            '[gpio.status]', '[os]\nprofile = "minimal"\n\n[gpio.status]')
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "app.toml"
            for mode in ("irq-byte-event", "dma-tx"):
                for priority in (0, 5):
                    with self.subTest(mode=mode, priority=priority):
                        path.write_text(source.replace('mode = "irq-byte-event"', f'mode = "{mode}"')
                                        .replace('priority = 5', f'priority = {priority}')
                                        .replace('calls_os = false', 'calls_os = true'))
                        with self.assertRaises(ValueError):
                            configure.resolve_ir(path)


if __name__ == "__main__":
    unittest.main()
