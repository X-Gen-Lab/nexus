"""Check exact USART0 receiver ownership and case-specific DMA vectors."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class Gd32F470ReceiveDMA(unittest.TestCase):
    def test_exact_receiver_resources_and_typed_face(self):
        ir = configure.resolve_ir(FIXTURE / "assembly.toml")
        owned = {claim.key for claim in ir.claims
                 if claim.owner == "receiver" and claim.policy == "exclusive"}
        self.assertEqual(owned, {"controller:USART0", "pin:PA10", "irq:USART0",
                                 "dma:DMA1:stream2", "irq:DMA1_Channel2"})
        with TemporaryDirectory() as output:
            output = Path(output)
            configure.generate(ir, output)
            generated = (output / "bindings.c").read_text()
            self.assertIn("nx_gd32_uart_rx_dma_ops", generated)
            self.assertIn("void USART0_IRQHandler(void)", generated)
            self.assertIn("void DMA1_Channel2_IRQHandler(void)", generated)
            self.assertNotIn("DMA1_Channel7_IRQHandler", generated)
            self.assertNotIn("nx_uart_rx_event_t", generated)
        self.assertFalse(ir.physical_qualified)

    def test_rejects_different_mode_clock_and_receiver_format(self):
        authored = (FIXTURE / "assembly.toml").read_text()
        authored = authored.replace('"board"', '"' + str(FIXTURE / "board") + '"')
        with TemporaryDirectory() as output:
            candidate = Path(output) / "assembly.toml"
            for old, replacement in (("rx-dma-idle", "rx-dma-continuous"),
                                     ("rx-dma-idle", "dma-duplex"),
                                     ("irc16", "hxtal25-pll240"),
                                     ('"blocks"', '"bytes"'),
                                     ("115200", "1000000")):
                with self.subTest(change=replacement):
                    candidate.write_text(authored.replace(old, replacement))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(candidate)
