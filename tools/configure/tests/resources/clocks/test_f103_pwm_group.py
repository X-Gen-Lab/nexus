"""Check the exact F103 TIM3 group route and conflict boundary."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate


FIXTURE = gate.ROOT / "tests/integration/assemblies/stm32f1_pwm"
PROFILE = FIXTURE / "f103rb-group.toml"


class F103PwmGroupTests(unittest.TestCase):
    def test_resolves_exact_hardware_without_generating_a_timer_irq_handler(self):
        result = gate.resolve_ir(PROFILE)
        face, = result.controllers
        self.assertEqual((face.kind, face.controller, face.options.channels),
                         ("pwm_group", "TIM3", (1, 2)))
        claims = {claim.key for claim in result.claims if claim.owner == "drive"}
        self.assertEqual(claims, {"controller:TIM3", "pin:PA6", "pin:PA7", "irq:TIM3"})
        self.assertFalse(result.trigger_plan.edges)
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "generated"
            gate.configure(PROFILE, output)
            emitted = (output / "bindings.c").read_text()
        self.assertIn("nx_stm32f1_pwm_group_prepare", emitted)
        self.assertNotIn("void TIM3_IRQHandler", emitted)

    def test_rejects_overlap_and_unreviewed_waveform_options(self):
        group = PROFILE.read_text().replace(
            'board_package = "board"', f'board_package = "{FIXTURE / "board"}"')
        single = (FIXTURE / "f103rb-pwm.toml").read_text().split("[pwm.waveform]", 1)[1]
        single = single.split("[factory]", 1)[0]
        cases = (
            (group + "\n[pwm.waveform]" + single, "Resource conflict controller:TIM3"),
            (group.replace("idle_high = false", "idle_high = true"), "requires idle_high"),
            (group.replace("tick_hz = 1000000", "tick_hz = 3000000"), "exactly divide"),
            (group.replace("poll_limit = 16", "poll_limit = 65"), "poll_limit"),
        )
        with tempfile.TemporaryDirectory() as temporary:
            assembly = Path(temporary) / "group.toml"
            for text, reason in cases:
                with self.subTest(reason=reason), self.assertRaisesRegex(
                        gate.ConfigurationError, reason):
                    assembly.write_text(text)
                    gate.resolve_ir(assembly)
