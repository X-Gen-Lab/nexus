"""Bind each F103 timer sequence to its exact update DMA request."""

import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings, factory


ASSEMBLIES = configure.ROOT / "tests/integration/assemblies"
FIXTURE = ASSEMBLIES / "timer_waveform_assembly"
ASSEMBLY = FIXTURE / "f103rb-sequence.toml"


class F1TimerSequenceConfigurationTests(unittest.TestCase):
    def test_selects_halfword_rows_on_tim1_update_and_preserves_timebase(self):
        result = configure.resolve_ir(ASSEMBLY)
        selected, = result.controllers
        self.assertEqual((selected.controller, selected.mode, selected.dma),
                         ("TIM1", "dma-burst", ("DMA1:channel5",)))
        self.assertEqual((selected.options.channels, selected.options.native_bits,
                          selected.options.burst_base, selected.options.burst_items),
                         ((1,), 16, 11, 6))
        lane, = selected.integration.dma_bindings
        self.assertEqual((lane.channel, lane.irq, lane.handler),
                         ("DMA1_Channel5", "DMA1_Channel5_IRQn",
                          "DMA1_Channel5_IRQHandler"))
        claims = {claim.key: claim.owner for claim in result.resource_plan.claims}
        self.assertEqual(claims["controller:TIM2"], "soc-timebase")
        self.assertEqual(claims["controller:TIM1"], "drive")
        self.assertEqual(claims["dma:DMA1:channel5"], "drive")
        self.assertFalse(selected.integration.vector_bindings)
        source = bindings.emit(result)[1]
        self.assertIn("DMA1_Channel5_IRQHandler(void)", source)
        self.assertNotIn("TIM1_UP_IRQHandler(void)", source)
        self.assertIn("NX_TIMER_SEQUENCE_REF_DRIVE", factory.emit_strong(result))

    def test_selects_halfword_rows_on_tim8_update_and_preserves_timebase(self):
        result = configure.resolve_ir(FIXTURE / "f103ze-sequence.toml")
        selected, = result.controllers
        self.assertEqual((selected.controller, selected.mode, selected.dma),
                         ("TIM8", "dma-burst", ("DMA2:channel1",)))
        self.assertEqual((selected.options.channels, selected.options.native_bits,
                          selected.options.burst_base, selected.options.burst_items),
                         ((1,), 16, 11, 6))
        lane, = selected.integration.dma_bindings
        self.assertEqual((lane.channel, lane.irq, lane.handler),
                         ("DMA2_Channel1", "DMA2_Channel1_IRQn",
                          "DMA2_Channel1_IRQHandler"))
        claims = {claim.key: claim.owner for claim in result.resource_plan.claims}
        self.assertEqual(claims["controller:TIM2"], "soc-timebase")
        self.assertEqual(claims["controller:TIM8"], "drive")
        self.assertEqual(claims["dma:DMA2:channel1"], "drive")
        self.assertEqual(claims["pin:PC6"], "drive")
        self.assertFalse(selected.integration.vector_bindings)
        self.assertFalse(result.physical_qualified)
        source = bindings.emit(result)[1]
        self.assertIn("DMA2_Channel1_IRQHandler(void)", source)
        self.assertNotIn("TIM8_UP_IRQHandler(void)", source)
        self.assertNotIn("DMA1_Channel5_IRQHandler(void)", source)
        self.assertIn("NX_TIMER_SEQUENCE_REF_DRIVE", factory.emit_strong(result))

    def test_rejects_budget_that_reaches_the_next_update(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            (path / "f103rb-sequence").mkdir()
            (path / "f103rb-sequence/board.json").write_bytes(
                (FIXTURE / "f103rb-sequence/board.json").read_bytes())
            assembly = path / ASSEMBLY.name
            base = ASSEMBLY.read_text()
            assembly.write_text(base)
            configure.resolve_ir(assembly)
            assembly.write_text(base.replace("burst_budget_hclk_cycles = 128",
                                             "burst_budget_hclk_cycles = 8000"))
            with self.assertRaisesRegex(configure.ConfigurationError, "burst budget"):
                configure.resolve_ir(assembly)

    def test_rejects_spi2_tx_on_the_same_fixed_channel(self):
        spi = ASSEMBLIES / "stm32f1_spi_dma"
        spi_assembly = spi / "f103rb-spi-dma.toml"
        configure.resolve_ir(spi_assembly)
        board = configure.load(FIXTURE / "f103rb-sequence/board.json")
        board["bindings"].extend(configure.load(spi / "board/board.json")["bindings"])
        spi_body = spi_assembly.read_text().split("[spi.spi2]", 1)[1]
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            (path / "f103rb-sequence").mkdir()
            (path / "f103rb-sequence/board.json").write_text(json.dumps(board))
            assembly = path / ASSEMBLY.name
            assembly.write_text(ASSEMBLY.read_text() + "\n[spi.spi2]" + spi_body)
            with self.assertRaisesRegex(configure.ConfigurationError,
                                        r"Resource conflict dma:DMA1:channel5"):
                configure.resolve_ir(assembly)
