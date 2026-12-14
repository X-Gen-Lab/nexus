"""Admit the two static GPIO tasks and reject unreviewed board/kernel combinations."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from tests.integration.assemblies.gd32_freertos_gpio import verify
from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
BOARDS = (("gd32f403z_eval", "GD32F403ZET6", "gpio-pf0", 7999),
          ("gd32f470_liangshan", "GD32F470ZGT6", "gpio-pd7", 15999))


class Gd32TimebaseCalls(unittest.TestCase):
    def inspect_park(self, instruction, target="nx_gd_timer1_park.constprop.0"):
        assembly = {
            "TIMER1_IRQHandler": f" 80005ba:\tf7ff fe7f\tbl\t80002bc <{target}>",
            target: instruction,
            "nx_arch_isb": " 80009b0:\t4770\tbx\tlr",
        }

        def objdump(command, *, text):
            name = command[2].removeprefix("--disassemble=")
            return f"<{name}>:\n{assembly[name]}\n"

        with mock.patch.object(verify.subprocess, "check_output", side_effect=objdump):
            return verify.timebase_calls("objdump", "image.elf")

    def test_park_clone_and_barrier_are_inspected_by_linked_name(self):
        calls = self.inspect_park(
            " 80002ea:\tf000 fb5f\tbl\t80009ac <nx_arch_isb>\n"
            " 80002fe:\te7fc\tb.n\t80002fa <nx_gd_timer1_park.constprop.0+0x3e>")
        self.assertEqual(calls, ["TIMER1_IRQHandler", "nx_arch_isb",
                                 "nx_gd_timer1_park.constprop.0"])

    def test_park_cannot_hide_unknown_or_indirect_calls(self):
        error = r"Unreviewed TIMER1 transfer in nx_gd_timer1_park\.constprop\.0:"
        for instruction in (" 80002ea:\tf000 fb5f\tbl\t80009ac <xTaskCreateStatic>",
                            " 80002ea:\t4798\tblx\tr3"):
            with self.subTest(instruction=instruction):
                with self.assertRaisesRegex(ValueError, error):
                    self.inspect_park(instruction)

    def test_unreviewed_park_suffix_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Unreviewed TIMER1 transfer in TIMER1_IRQHandler"):
            self.inspect_park(" 80002ea:\t4770\tbx\tlr", "nx_gd_timer1_park.constprop.0.other")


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
