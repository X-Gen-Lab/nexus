"""Exercise the exact F103 pulse pads, clock and dedicated update vector."""

import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate
from tools.configure.generation import factory


FIXTURE = gate.ROOT / "tests/integration/assemblies/stm32f1_timer_pulse"
ASSEMBLY = FIXTURE / "f103rb-tim3.toml"
SYNC = FIXTURE / "f103rb-tim1-tim3-itr0.toml"


class F1TimerPulseConfigurationTests(unittest.TestCase):
    def test_tim1_update_arms_tim3_itr0_and_keeps_the_system_timebase(self):
        result = gate.resolve_ir(SYNC)
        controllers = {item.id: item for item in result.controllers}
        lead, follow = controllers["lead"], controllers["follow"]
        self.assertEqual((lead.controller, lead.options.master_trigger),
                         ("TIM1", "update"))
        self.assertEqual((follow.controller, follow.options.sync_source,
                          follow.options.itr, follow.options.sync_mode),
                         ("TIM3", "lead", 0, "trigger"))
        self.assertEqual((lead.dma, follow.dma), ((), ()))
        lead_irq, = lead.integration.vector_bindings
        follow_irq, = follow.integration.vector_bindings
        self.assertEqual((lead_irq.handler, lead_irq.number),
                         ("TIM1_UP_IRQHandler", 25))
        self.assertEqual((follow_irq.handler, follow_irq.number),
                         ("TIM3_IRQHandler", 29))
        claims = {claim.key: claim.owner for claim in result.resource_plan.claims}
        for resource, owner in (("controller:TIM1", "lead"), ("pin:PA8", "lead"),
                                ("controller:TIM3", "follow"), ("pin:PA6", "follow"),
                                ("controller:TIM2", "soc-timebase"),
                                ("irq:TIM2", "soc-timebase")):
            self.assertEqual(claims[resource], owner)
        header = factory.emit_strong(result)
        self.assertIn("NX_TIMER_PULSE_REF_LEAD", header)
        self.assertIn("NX_TIMER_PULSE_REF_FOLLOW", header)

        with tempfile.TemporaryDirectory() as root:
            profile = Path(root) / SYNC.name
            board = SYNC.parent / "tim1-tim3-board"
            authored = SYNC.read_text().replace('board_package = "tim1-tim3-board"',
                                                f'board_package = "{board}"')
            profile.write_text(authored.replace('source = "lead"',
                                                'source = "soc-timebase"'))
            with self.assertRaisesRegex(gate.ConfigurationError, "source"):
                gate.resolve_ir(profile)

    def test_other_waveforms_keep_their_existing_trigger_limits(self):
        cases = (
            ("timer_waveform_assembly/f103rb-sequence.toml",
             "f103rb-sequence", 'master_trigger = "update"', "master trigger"),
            ("stm32f1_pwm/f103rb-group.toml",
             "board", 'synchronization = { source = "lead", mode = "trigger" }',
             "synchronization"),
        )
        with tempfile.TemporaryDirectory() as temporary:
            assembly = Path(temporary) / "adjacent.toml"
            for fixture, board, attempted, cause in cases:
                with self.subTest(fixture=fixture):
                    original = FIXTURE.parent / fixture
                    gate.resolve_ir(original)
                    text = original.read_text().replace(
                        f'board_package = "{board}"',
                        f'board_package = "{original.parent / board}"')
                    assembly.write_text(text.replace("[factory]",
                                                     attempted + "\n\n[factory]"))
                    with self.assertRaisesRegex(gate.ConfigurationError, cause):
                        gate.resolve_ir(assembly)

    def test_selected_hardware_owns_one_irq_and_no_dma(self):
        result = gate.resolve_ir(ASSEMBLY)
        selected, = result.controllers
        vector, = selected.integration.vector_bindings
        self.assertEqual((selected.controller, selected.kind, selected.mode,
                          vector.irq, vector.handler, vector.number),
                         ("TIM3", "timer_pulse", "one-pulse",
                          "TIM3_IRQn", "TIM3_IRQHandler", 29))
        self.assertEqual(selected.options.channels, (1,))
        self.assertEqual(selected.options.tick_hz, 1000000)
        self.assertEqual({claim.key for claim in result.resource_plan.claims
                          if claim.owner == "waveform"},
                         {"controller:TIM3", "irq:TIM3", "pin:PA6"})

    def test_rejects_unreviewed_levels_and_second_timer_owner(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            board = json.loads((FIXTURE / "board/board.json").read_text())
            board["bindings"].append({
                "id": "pwm0", "controller": "TIM3", "route": "tim3-pa6-ch1",
                "mask": 64, "initial": 0})
            (path / "board").mkdir()
            (path / "board/board.json").write_text(json.dumps(board))
            original = ASSEMBLY.read_text()
            assembly = path / "pulse.toml"
            assembly.write_text(original)
            gate.resolve_ir(assembly)
            extra = ('\n[pwm.periodic]\nbinding = "pwm0"\n'
                     'mode = "fixed-pwm"\ntick_hz = 1000000\n'
                     'period_ticks = 1000\nduty_ticks = 250\n')
            mutations = (original.replace("idle_high = false",
                                          "idle_high = true"),
                         original.replace("period_ticks = 1000",
                                          "period_ticks = 65537"),
                         original + extra)
            for authored in mutations:
                with self.subTest(authored=authored), self.assertRaises(
                        gate.ConfigurationError):
                    assembly.write_text(authored)
                    gate.resolve_ir(assembly)
