"""Exercise the fixed DAC1 finite DMA assembly and resource admission."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate, selected_contracts


FIXTURE = gate.ROOT / "tests/integration/assemblies/stm32f1_dac"
TIMED = FIXTURE / "f103ze-dac-tim6.toml"


class F103DacDmaTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.profile = Path(directory.name) / "finite.toml"
        self.source = (TIMED.read_text()
                       .replace('"ze-board"', f'"{FIXTURE / "ze-board"}"')
                       .replace('mode = "triggered"', 'mode = "trigger-dma"')
                       .replace('[factory]', 'irq = { priority = 5, calls_os = false }\n\n'
                                '[factory]'))

    def resolve(self, source=None):
        self.profile.write_text(self.source if source is None else source)
        return gate.resolve_ir(self.profile)

    def test_resolves_fixed_timer_dma_channel_and_one_publisher(self):
        ir = self.resolve()
        face, = ir.controllers
        self.assertEqual((face.kind, face.mode, face.options.channels, face.options.trigger),
                         ("dac", "trigger-dma", (1,), "tim6-update"))
        claims = {item.key for item in ir.claims if item.owner == "timed"}
        self.assertIn("controller:DAC", claims)
        self.assertIn("controller:TIM6", claims)
        self.assertEqual({key for key in claims
                          if key.startswith(("pin:", "irq:", "dma:", "clock:"))},
                         {"pin:PA4", "irq:TIM6", "irq:DMA2_Channel3",
                          "dma:DMA2:channel3", "clock:DMA2"})
        caps, = selected_contracts.for_configuration(ir)
        self.assertEqual(caps.dma_engines, ("DMA2",))
        self.assertIn("TX_DMA", caps.features)
        self.assertFalse(caps.physical_qualified)
        target = self.profile.parent / "generated"
        gate.configure(self.profile, target)
        generated = (target / "bindings.c").read_text()
        self.assertIn("void DMA2_Channel3_IRQHandler", generated)
        self.assertNotIn("void TIM6_IRQHandler", generated)
        self.assertIn("const nx_dac_tx_port_t", generated)

    def test_rejects_wrong_geometry_and_missing_publisher_priority(self):
        selections = (("channels = [1]", "channels = [2]", "requires channels"),
                      ('format = "u12-right"', 'format = "u12-left"', "requires format"),
                      ("irq = { priority = 5, calls_os = false }", "",
                       "requires an explicit IRQ priority"))
        for before, after, reason in selections:
            with self.subTest(reason=reason), self.assertRaisesRegex(
                    gate.ConfigurationError, reason):
                self.resolve(self.source.replace(before, after))

    def test_rejects_circular_playback_and_the_cpu_only_binding(self):
        selections = (('mode = "trigger-dma"', 'mode = "trigger-dma-circular"'),
                      ('binding = "dac1-tim6"', 'binding = "dac1"'))
        for before, after in selections:
            with self.subTest(selection=after), self.assertRaisesRegex(
                    gate.ConfigurationError, "Unsupported mode"):
                self.resolve(self.source.replace(before, after))

    def test_refuses_a_second_timer_dac_owner(self):
        another = (
            "\n[dac.other]\n"
            'binding = "dac1-tim6"\n'
            'mode = "triggered"\n'
            'channels = [1]\n'
            'format = "u12-right"\n'
            'idle_codes = [123]\n'
            'output_buffer = true\n'
            'trigger = "tim6-update"\n'
        )
        with self.assertRaisesRegex(gate.ConfigurationError, "(?i)conflict"):
            self.resolve(self.source + another)
