"""Finite F470 ADC0 owns the internal comparison, DMA lane and package pin."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class FiniteADC(unittest.TestCase):
    def test_hardware_route_and_strong_dma_irq(self):
        ir = configure.resolve_ir(FIXTURE / "assembly.toml")
        keys = {claim.key for claim in ir.claims
                if claim.owner == "sensor" and claim.policy == "exclusive"}
        self.assertEqual(keys, {"controller:ADC0", "controller:TIMER0", "pin:PC0",
                                "dma:DMA1:stream0", "irq:DMA1_Channel0"})
        self.assertFalse(ir.physical_qualified)
        with TemporaryDirectory() as dest:
            configure.generate(ir, Path(dest))
            c = (Path(dest) / "bindings.c").read_text()
            self.assertIn("void DMA1_Channel0_IRQHandler(void) {", c)
            self.assertIn("nx_gd_adc_finite_irq", c)
            self.assertNotIn("void ADC_IRQHandler(void) {", c)
            self.assertNotIn("TIMER0_Channel_IRQHandler(void) {", c)

    def test_only_selected_source_clock_and_shape(self):
        src = (FIXTURE / "assembly.toml").read_text().replace('"board"', '"' + str(FIXTURE / "board") + '"')
        with TemporaryDirectory() as directory:
            asm = Path(directory) / "bad.toml"
            for old, new in (("timer0-ch1", "timer0-ch0"), ("timer0-ch1", "timer2-trgo"),
                             ("[10]", "[10,10]"), ("[7]", "[6]"),
                             ("irc16", "hxtal25-pll240"), ("trigger-dma", "trigger-dma-continuous"),
                             ("irq={priority=5,calls_os=false}", "")):
                with self.subTest(change=new):
                    asm.write_text(src.replace(old, new))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(asm)
