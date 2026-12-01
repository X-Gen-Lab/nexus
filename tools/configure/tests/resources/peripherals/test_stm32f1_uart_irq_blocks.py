"""Check F103RB UART receive storage and interrupt ownership."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, selected_contracts


FIXTURE = (configure.ROOT / "tests/integration/assemblies/stm32f1_uart_ports"
           / "f103rb-irq-blocks.toml")


class F103UartIrqBlocksTests(unittest.TestCase):
    def test_uses_caller_blocks_without_dma_or_a_static_ring(self):
        result = configure.resolve_ir(FIXTURE)
        uart = next(item for item in result.controllers if item.id == "external")
        self.assertEqual((uart.controller, uart.mode, uart.dma),
                         ("USART2", "irq-blocks", ()))
        self.assertEqual((uart.options.rx_profile, uart.options.rx_capacity),
                         ("blocks", None))
        console = next(item for item in result.controllers if item.id == "console")
        self.assertEqual((console.controller, console.options.rx_profile),
                         ("USART1", "bytes"))
        cap = selected_contracts.describe(uart)
        self.assertIn("IRQ", cap.features)
        self.assertFalse(cap.dma_engines)
        self.assertFalse(cap.physical_qualified)
        with tempfile.TemporaryDirectory() as directory:
            bundle = Path(directory)
            configure.generate(result, bundle)
            source = (bundle / "bindings.c").read_text(encoding="utf-8")
        self.assertIn("void USART2_IRQHandler(void) {", source)
        self.assertIn("void USART1_IRQHandler(void) {", source)
        self.assertNotIn("s_nx_rx_bytes_external", source)
        self.assertNotIn("s_nx_rx_events_external", source)

    def test_polling_uses_no_vector_or_ring_beside_usart1_irq(self):
        assembly = FIXTURE.with_name("f103rb-poll-bytes.toml")
        result = configure.resolve_ir(assembly)
        uart = next(item for item in result.controllers if item.id == "external")
        self.assertEqual((uart.controller, uart.mode, uart.dma),
                         ("USART2", "poll-bytes", ()))
        self.assertEqual((uart.options.rx_profile, uart.options.rx_capacity,
                          uart.options.irq), ("bytes", None, None))
        self.assertEqual(uart.integration.vector_bindings, ())
        self.assertEqual(selected_contracts.describe(uart).features, ("POLLING",))
        self.assertEqual({claim.key for claim in result.claims
                          if claim.key.startswith("irq:") and
                          claim.owner in {"external", "console"}},
                         {"irq:USART1"})
        with tempfile.TemporaryDirectory() as directory:
            bundle = Path(directory)
            configure.generate(result, bundle)
            source = (bundle / "bindings.c").read_text(encoding="utf-8")
        self.assertIn("void USART1_IRQHandler(void) {", source)
        self.assertNotIn("USART2_IRQHandler", source)
        self.assertNotIn("s_nx_rx_bytes_external", source)
