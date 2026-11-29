"""Validate the selected PA4 digital latch and all exclusive resources."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate
from tools.configure import selected_contracts


FIXTURE = gate.ROOT / "tests/integration/assemblies/stm32f1_dac"
PROFILE = FIXTURE / "f103ze-dac-tim6.toml"


class F103TimedDacTests(unittest.TestCase):
    def test_takes_exact_timer_route_without_dma_or_a_publisher(self):
        configuration = gate.resolve_ir(PROFILE)
        face, = configuration.controllers
        self.assertEqual((face.kind, face.mode, face.options.channels, face.options.trigger),
                         ("dac", "triggered", (1,), "tim6-update"))
        self.assertFalse(face.dma)
        claims = {item.key for item in configuration.claims if item.owner == "timed"}
        self.assertEqual(claims, {"controller:DAC", "controller:TIM6",
                                  "pin:PA4", "irq:TIM6"})
        caps, = selected_contracts.for_configuration(configuration)
        self.assertEqual(caps.features, ("POLLING",))
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "generated"
            gate.configure(PROFILE, target)
            generated = (target / "bindings.c").read_text()
        self.assertIn("nx_stm32f1_dac_timed_ops", generated)
        self.assertNotIn("void TIM6_IRQHandler", generated)

    def test_rejects_different_channel_format_and_trigger(self):
        original = PROFILE.read_text().replace(
            'board_package = "ze-board"', f'board_package = "{FIXTURE / "ze-board"}"')
        selections = (("channels = [1]", "channels = [2]", "requires channels"),
                      ('format = "u12-right"', 'format = "u8"', "requires format"),
                      ('trigger = "tim6-update"', 'trigger = "none"', "requires trigger"))
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory) / "timed.toml"
            for source, substitute, reason in selections:
                with self.subTest(reason=reason), self.assertRaisesRegex(
                        gate.ConfigurationError, reason):
                    profile.write_text(original.replace(source, substitute))
                    gate.resolve_ir(profile)
