"""Resolve STM32F103ZE UART4/5 parity through the usual IRQ mode."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, selected_contracts


FIXTURE = configure.ROOT / "tests/integration/assemblies/stm32f1_uart_ports"


class F103ZeUartParityTests(unittest.TestCase):
    def test_uart5_seven_even_two_keeps_split_bank_owner_and_usart2_vector(self):
        result = configure.resolve_ir(FIXTURE / "f103ze-uart5-7e2.toml")
        uart = next(item for item in result.controllers if item.id == "external")
        self.assertEqual((uart.controller, uart.mode, uart.dma),
                         ("UART5", "irq-byte-event", ()))
        self.assertEqual(tuple(pin["pin"] for pin in uart.pins), ("PC12", "PD2"))
        vector, = uart.integration.vector_bindings
        self.assertEqual((vector.number, vector.handler), (53, "UART5_IRQHandler"))
        cap = selected_contracts.describe(uart)
        self.assertEqual((cap.fields["data_bits"], cap.fields["parity"],
                          cap.fields["stop_half_bits"]), (7, 1, 4))
        self.assertFalse(cap.dma_engines)
        with tempfile.TemporaryDirectory() as directory:
            bundle = Path(directory)
            configure.generate(result, bundle)
            source = (bundle / "bindings.c").read_text(encoding="utf-8")
        self.assertRegex(source, r"void UART5_IRQHandler\(void\) \{\s*"
                                 r"nx_stm32f1_uart_parity_irq\("
                                 r"&s_nx_port_external\.uart\)")
        self.assertRegex(source, r"void USART2_IRQHandler\(void\) \{\s*"
                                 r"nx_stm32f1_uart_irq\(&s_nx_port_console\)")

    def test_seven_even_two_uses_the_exact_parity_vector_without_dma(self):
        fixture = FIXTURE / "f103ze-uart4-7e2.toml"
        source = fixture.read_text(encoding="utf-8")
        source = source.replace('board_package = "uart4-board"',
                                f'board_package = "{FIXTURE / "uart4-board"}"')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assembly = root / "f103ze-uart4-7e2.toml"
            result = configure.resolve_ir(fixture)
            uart = next(item for item in result.controllers if item.id == "external")
            self.assertEqual((uart.controller, uart.mode, uart.dma),
                             ("UART4", "irq-byte-event", ()))
            self.assertEqual(tuple(pin["pin"] for pin in uart.pins), ("PC10", "PC11"))
            vector, = uart.integration.vector_bindings
            self.assertEqual((vector.number, vector.handler), (52, "UART4_IRQHandler"))
            frame = uart.options.frame
            self.assertEqual((frame.data_bits, frame.parity, frame.stop_bits, frame.flow),
                             (7, "even", 2, "none"))
            self.assertEqual((uart.options.rx_profile, uart.options.rx_capacity), ("events", 2))
            console = next(item for item in result.controllers if item.id == "console")
            self.assertIsNone(console.options.frame)
            self.assertEqual(console.options.rx_profile, "bytes")

            cap = selected_contracts.describe(uart)
            self.assertEqual((cap.fields["data_bits"], cap.fields["parity"],
                              cap.fields["stop_half_bits"]), (7, 1, 4))
            self.assertIn("IRQ", cap.features)
            self.assertFalse(cap.dma_engines)
            self.assertFalse(cap.physical_qualified)

            bundle = root / "generated"
            bundle.mkdir()
            configure.generate(result, bundle)
            bindings = (bundle / "bindings.c").read_text()
            self.assertIn("NX_STM32F1_UART_FRAME(7u, 2u, 2u)", bindings)
            self.assertRegex(bindings, r"void UART4_IRQHandler\(void\) \{\s*"
                                       r"nx_stm32f1_uart_parity_irq\(")
            self.assertRegex(bindings, r"void USART2_IRQHandler\(void\) \{\s*"
                                       r"nx_stm32f1_uart_irq\(")
            assembly.write_text(source.replace("stop_bits = 2", "stop_bits = 1.5"),
                                encoding="utf-8")
            with self.assertRaisesRegex(configure.ConfigurationError, "stop bits"):
                configure.resolve_ir(assembly)
