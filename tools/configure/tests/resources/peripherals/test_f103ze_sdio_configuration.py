"""Check the exact F103ZE socket and factory contracts."""

import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate, selected_contracts
from tools.configure.generation import bindings, factory


FIXTURE = gate.ROOT / 'tests/integration/assemblies/stm32f1_sdio'
ASSEMBLY = FIXTURE / 'ze-4bit.toml'


class F103zeSdioConfigurationTests(unittest.TestCase):
    def test_function_card_has_cmd52_control_and_no_payload_claim(self):
        assembly = FIXTURE.parent / 'stm32f1_sdio_io' / 'ze-1bit.toml'
        result = gate.resolve_ir(assembly)
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(capability.mode, 'sdio-cmd52-poll')
        self.assertEqual(capability.features, ('POLLING',))
        self.assertIsNone(capability.unit_bytes)
        self.assertIsNone(capability.max_transfer_units)
        self.assertEqual(capability.dma_engines, ())
        self.assertFalse(capability.physical_qualified)

    def test_function_card_read_projection_is_one_word_aligned_block(self):
        assembly = FIXTURE.parent / 'stm32f1_sdio_io' / 'ze-1bit-read.toml'
        result = gate.resolve_ir(assembly)
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(capability.mode, 'sdio-cmd53-read-poll')
        self.assertEqual(capability.features, ('POLLING',))
        self.assertEqual((capability.unit_bytes, capability.max_transfer_units,
                          capability.buffer_alignment), (1, 512, 4))
        self.assertEqual(capability.dma_engines, ())
        self.assertFalse(capability.physical_qualified)

    def test_function_card_write_selects_one_small_polled_block(self):
        assembly = FIXTURE.parent / 'stm32f1_sdio_io' / 'ze-1bit-write.toml'
        result = gate.resolve_ir(assembly)
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.features, capability.unit_bytes,
             capability.max_transfer_units, capability.buffer_alignment,
             capability.dma_engines, capability.physical_qualified),
            ('sdio-cmd53-write-poll', ('POLLING',), 1, 32, 4, (), False))

    def test_function_card_read_dma_reserves_only_channel4_and_one_block(self):
        fixture = FIXTURE.parent / 'stm32f1_sdio_io'
        authored = (fixture / 'ze-1bit-read.toml').read_text().replace(
            'board_package = "board"',
            f'board_package = "{fixture / "board"}"').replace(
            '"sdio-cmd53-read-poll"', '"sdio-cmd53-read-dma-poll"')
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / 'function-dma.toml'
            assembly.write_text(authored)
            result = gate.resolve_ir(assembly)
            capability, = selected_contracts.for_configuration(result)
            self.assertEqual(
                (capability.mode, capability.features, capability.unit_bytes,
                 capability.max_transfer_units, capability.buffer_alignment,
                 capability.dma_engines, capability.physical_qualified),
                ('sdio-cmd53-read-dma-poll', ('POLLING', 'RX_DMA'), 1, 512, 4,
                 ('DMA2',), False))
            self.assertEqual(
                {claim.key for claim in result.resource_plan.claims
                 if claim.owner == 'media'
                 and claim.key.startswith(('dma:', 'irq:', 'clock:'))},
                {'dma:DMA2:channel4', 'clock:DMA2'})
            for setting, invalid in (('bus_width = 1', 'bus_width = 4'),
                                     ('max_blocks = 1', 'max_blocks = 2')):
                with self.subTest(invalid=invalid):
                    assembly.write_text(authored.replace(setting, invalid))
                    with self.assertRaises(gate.ConfigurationError):
                        gate.resolve_ir(assembly)

    def test_function_dma_irq_claims_only_the_sdio_vector(self):
        assembly = FIXTURE.parent / 'stm32f1_sdio_io' / 'ze-1bit-read-dma-irq.toml'
        result = gate.resolve_ir(assembly)
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.features, capability.unit_bytes,
             capability.max_transfer_units, capability.buffer_alignment,
             capability.dma_engines, capability.physical_qualified),
            ('sdio-cmd53-read-dma-irq', ('IRQ', 'RX_DMA'), 1, 512, 4,
             ('DMA2',), False))
        self.assertEqual(
            {claim.key for claim in result.resource_plan.claims
             if claim.owner == 'media'
             and claim.key.startswith(('dma:', 'irq:', 'clock:'))},
            {'dma:DMA2:channel4', 'irq:SDIO', 'clock:DMA2'})
        emitted = bindings.emit(result)[1]
        self.assertIn('nx_stm32f1_sdio_function_read_dma_irq_prepare'
                      '(&s_nx_port_media, 6u)', emitted)
        self.assertIn('void SDIO_IRQHandler(void)', emitted)
        self.assertIn('nx_stm32f1_sdio_irq(&s_nx_port_media)', emitted)
        self.assertNotIn('DMA2_Channel4_5_IRQHandler', emitted)
        self.assertIn('return &s_nx_sdio_io_media', factory.emit(result)[1])

    def test_one_bit_function_lease_conflicts_with_real_uart4_tx(self):
        fixture = FIXTURE.parent / 'stm32f1_sdio_io'
        uart_fixture = FIXTURE.parent / 'stm32f1_uart_ports'
        board = json.loads((fixture / 'board/board.json').read_text())
        uart_board = json.loads((uart_fixture / 'uart4-board/board.json').read_text())
        uart4 = next(item for item in uart_board['bindings'] if item['id'] == 'uart4')
        board['bindings'].append(uart4)
        uart = (uart_fixture / 'f103ze-uart4.toml').read_text()
        telemetry = uart[uart.index('[uart.'):uart.index('[uart.console]')]
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory) / 'sdio.toml'
            board_dir = profile.parent / 'board'
            board_dir.mkdir()
            (board_dir / 'board.json').write_text(json.dumps(board))
            for name in ('ze-1bit-read-dma', 'ze-1bit-read-dma-irq'):
                with self.subTest(assembly=name):
                    profile.write_text((fixture / (name + '.toml')).read_text()
                                       + '\n' + telemetry)
                    with self.assertRaisesRegex(gate.ConfigurationError,
                                                'Resource conflict pin:PC10'):
                        gate.resolve_ir(profile)

    def test_function_block_cap_reaches_the_typed_provider(self):
        fixtures = FIXTURE.parent / 'stm32f1_sdio_io'
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory) / 'function.toml'
            for name, blocks, max_bytes in (
                    ('read', 1, 512), ('read', 3, 1536),
                    ('read', 511, 65536), ('write', 8, 32)):
                with self.subTest(name=name, blocks=blocks):
                    authored = (fixtures / f'ze-1bit-{name}.toml').read_text()
                    profile.write_text(authored.replace(
                        'board_package = "board"',
                        f'board_package = "{fixtures / "board"}"').replace(
                        'max_blocks = 1', f'max_blocks = {blocks}'))
                    result = gate.resolve_ir(profile)
                    controller, = result.controllers
                    self.assertEqual(controller.options.max_blocks, blocks)
                    capability, = selected_contracts.for_configuration(result)
                    self.assertEqual(capability.max_transfer_units, max_bytes)
                    self.assertIn(
                        'nx_stm32f1_sdio_function_payload_prepare'
                        f'(&s_nx_port_media, {blocks}u)', bindings.emit(result)[1])

    def test_function_block_cap_refuses_control_and_direction_overflow(self):
        fixtures = FIXTURE.parent / 'stm32f1_sdio_io'
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory) / 'function.toml'
            for suffix, blocks in (('', 2), ('-read', 0), ('-read', 512),
                                   ('-write', 9)):
                with self.subTest(suffix=suffix, blocks=blocks):
                    authored = (fixtures / f'ze-1bit{suffix}.toml').read_text()
                    profile.write_text(authored.replace(
                        'board_package = "board"',
                        f'board_package = "{fixtures / "board"}"').replace(
                        'max_blocks = 1', f'max_blocks = {blocks}'))
                    with self.assertRaisesRegex(gate.ConfigurationError, 'max_blocks'):
                        gate.resolve_ir(profile)

    def test_mmc_declares_a_distinct_finite_one_bit_route(self):
        result = gate.resolve_ir(FIXTURE / 'ze-mmc-1bit.toml')
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.features, capability.dma_engines,
             capability.unit_bytes, capability.max_transfer_units,
             capability.physical_qualified),
            ('sdio-mmc-poll', ('POLLING',), (), 512, 1, False))
        self.assertEqual(
            {c.key for c in result.resource_plan.claims if c.owner == 'media'},
            {'controller:SDIO', 'pin:PC8', 'pin:PC9', 'pin:PC10',
             'pin:PC12', 'pin:PD2', 'pin:PC13'})

    def test_four_lines_claim_all_data_pins_on_one_polled_block_port(self):
        result = gate.resolve_ir(ASSEMBLY)
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.public_class, capability.features,
             capability.unit_bytes, capability.max_transfer_units,
             capability.dma_engines, capability.physical_qualified),
            ('sdio-poll-4bit', 'block', ('POLLING',), 512, 1, (), False))
        claims = {entry.key for entry in result.resource_plan.claims
                  if entry.owner == 'media'}
        self.assertEqual(claims, {
            'controller:SDIO', 'pin:PC8', 'pin:PC9', 'pin:PC10', 'pin:PC11',
            'pin:PC12', 'pin:PD2', 'pin:PC13'})

    def test_four_line_write_uses_same_socket_and_one_block_limit(self):
        result = gate.resolve_ir(FIXTURE / 'ze-4bit-write.toml')
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.public_class, capability.features,
             capability.unit_bytes, capability.max_transfer_units,
             capability.dma_engines, capability.physical_qualified),
            ('sdio-poll-4bit-write', 'block', ('POLLING',), 512, 1, (), False))
        baseline = gate.resolve_ir(ASSEMBLY)
        self.assertEqual({(c.key, c.owner) for c in result.resource_plan.claims},
                         {(c.key, c.owner) for c in baseline.resource_plan.claims})

    def test_dma_reserves_fixed_channel_and_clock_without_shared_irq(self):
        result = gate.resolve_ir(FIXTURE / 'ze-4bit-rx-dma.toml')
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.features, capability.dma_engines,
             capability.unit_bytes, capability.max_transfer_units,
             capability.physical_qualified),
            ('sdio-rx-dma-poll', ('POLLING', 'RX_DMA'), ('DMA2',), 512, 1, False))
        self.assertEqual(
            {c.key for c in result.resource_plan.claims if c.owner == 'media'
             and c.key.startswith(('dma:', 'irq:', 'clock:'))},
            {'dma:DMA2:channel4', 'clock:DMA2'})

    def test_memory_dma_irq_claims_only_the_sdio_vector(self):
        for direction in ('rx', 'tx'):
            with self.subTest(direction=direction):
                mode = f'sdio-{direction}-dma-irq'
                result = gate.resolve_ir(
                    FIXTURE / f'ze-4bit-{direction}-dma-irq.toml')
                capability, = selected_contracts.for_configuration(result)
                self.assertEqual(
                    (capability.mode, capability.kind, capability.features,
                     capability.dma_engines, capability.unit_bytes,
                     capability.max_transfer_units,
                     capability.physical_qualified),
                    (mode, 'block', ('IRQ', f'{direction.upper()}_DMA'),
                     ('DMA2',), 512, 1, False))
                self.assertEqual(
                    {claim.key for claim in result.resource_plan.claims
                     if claim.owner == 'media'
                     and claim.key.startswith(('dma:', 'irq:', 'clock:'))},
                    {'dma:DMA2:channel4', 'irq:SDIO', 'clock:DMA2'})
                emitted = bindings.emit(result)[1]
                self.assertIn('void SDIO_IRQHandler(void)', emitted)
                self.assertIn('nx_stm32f1_sdio_irq(&s_nx_port_media)', emitted)
                self.assertNotIn('DMA2_Channel4_5_IRQHandler', emitted)

    def test_tx_dma_reserves_the_same_lane_for_one_block_without_rx_dma(self):
        result = gate.resolve_ir(FIXTURE / 'ze-4bit-tx-dma.toml')
        capability, = selected_contracts.for_configuration(result)
        self.assertEqual(
            (capability.mode, capability.features, capability.dma_engines,
             capability.unit_bytes, capability.max_transfer_units,
             capability.physical_qualified),
            ('sdio-tx-dma-poll', ('POLLING', 'TX_DMA'), ('DMA2',), 512, 1, False))
        baseline = gate.resolve_ir(FIXTURE / 'ze-4bit-rx-dma.toml')
        self.assertEqual({(c.key, c.owner) for c in result.resource_plan.claims},
                         {(c.key, c.owner) for c in baseline.resource_plan.claims})

    def test_width_single_bit_socket_and_write_mode_cannot_silently_mix(self):
        original = ASSEMBLY.read_text().replace(
            '"four-bit-board"', f'"{FIXTURE / "four-bit-board"}"')
        mutations = (
            original.replace('bus_width = 4', 'bus_width = 1'),
            original.replace(str(FIXTURE / 'four-bit-board'),
                             str(FIXTURE / 'board')),
            original.replace('"sdio-poll-4bit"', '"sdio-poll-write"'),
            original.replace('"sdio-poll-4bit"', '"sdio-rx-dma-poll"')
                    .replace('bus_width = 4', 'bus_width = 1'),
            original.replace('"sdio-poll-4bit"', '"sdio-tx-dma-poll"')
                    .replace('max_blocks = 1', 'max_blocks = 2'),
        )
        with tempfile.TemporaryDirectory() as temporary:
            assembly = Path(temporary) / 'sdio.toml'
            for authored in mutations:
                with self.subTest(authored=authored), self.assertRaises(
                        gate.ConfigurationError):
                    assembly.write_text(authored)
                    gate.resolve_ir(assembly)
