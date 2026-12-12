"""Exact support and selected public contracts share one readonly projection.

These configure/emission tests do not replace actual provider and generated
Platform GoogleTests, linked resource measurements or physical qualification.
"""
from tools.configure.tests.native_fixture import native_fixture
from dataclasses import FrozenInstanceError, replace
import importlib
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import matrix, configure, dependencies
from tools.configure.generation import bindings, factory
from tools.configure.ir import ControllerIR


class SelectedContractAuthorityTests(unittest.TestCase):
    def compiler(self):
        return importlib.import_module("tools.configure.selected_contracts")

    def selected(self, fixture):
        result = configure.resolve_ir(configure.ROOT / fixture, test_support=native_fixture(configure.ROOT / fixture))
        records = self.compiler().for_configuration(result)
        return result, records

    def test_host_time_inputs_keep_selected_mechanisms(self):
        root = "cmake/package/verification/io_evolution/"
        choices = (('native-time-pair', {'rtc', 'lptim'}, 'nx_native_lptim_prepare('), ('native-time-empty', set(), 'nx_platform_lifecycle_start_local('))
        for name, expected, mechanism in choices:
            with self.subTest(assembly=name):
                result, records = self.selected(root + name + ".toml")
                self.assertEqual({row.public_class for row in records},
                                 expected)
                self.assertIn(mechanism, bindings.emit(result)[1])
                self.assertFalse(result.physical_qualified)


    def test_catalogue_keeps_exact_parts_by_family(self):
        rows = matrix.support_catalogue(configure.ROOT)
        parts = {}
        for row in rows:
            parts.setdefault(row.family, set()).add(row.part)
        reviewed = json.loads((configure.ROOT / "tests/integration/assemblies/gd32_family_matrix/cases.json").read_text())
        gd_parts = {}
        for case in reviewed["cases"]:
            gd_parts.setdefault(case["family"], set()).add(case["part"])
        self.assertEqual(parts, {
            **gd_parts,
            "stm32f1": {
                "STM32F100RBT6B", "STM32F100ZET6B",
                "STM32F101C6T6A", "STM32F101RBT6", "STM32F101ZET6",
                "STM32F101ZGT6", "STM32F102C6T6A", "STM32F102RBT6",
                "STM32F103C6T6A", "STM32F103C8T6", "STM32F103RBT6",
                "STM32F103ZET6", "STM32F103ZGT6", "STM32F105VCT6",
                "STM32F107VCT6",
            },
            "stm32f4": {
                "STM32F405ZGT6", "STM32F407VET6", "STM32F407ZGT6",
                "STM32F411RET6", "STM32F415ZGT6", "STM32F417ZGT6",
                "STM32F446ZET6", "STM32F479NIH6",
            },
        })
        f1_buses = {
            (row.part, row.controller, row.kind, row.mode): row.reviewed_routes
            for row in rows if row.family == "stm32f1"
            and row.kind in {"spi", "i2c"} and row.reviewed_route_available
        }
        self.assertEqual(f1_buses, {
            ("STM32F103RBT6", "SPI1", "spi", "short-poll"): ("spi1-pa5-pa6-pa7",),
            ("STM32F103RBT6", "SPI2", "spi", "short-poll"): ("spi2-pb13-pb14-pb15",),
            ("STM32F103RBT6", "SPI2", "spi", "irq-transfer"): ("spi2-pb13-pb14-pb15",),
            ("STM32F103RBT6", "SPI2", "spi", "irq-frames"): (
                "spi2-frames-crc8-pb13-pb14-pb15-pb12",
                "spi2-frames-one-wire-pb13-pb15-pb12",
                "spi2-frames-two-line-pb13-pb14-pb15-pb12",),
            ("STM32F103RBT6", "SPI2", "spi", "dma"): ("spi2-pb13-pb14-pb15-dma",),
            ("STM32F103RBT6", "I2C1", "i2c", "poll-messages"): ("i2c1-pb6-pb7",),
            ("STM32F103RBT6", "I2C1", "i2c", "poll-exclusive-recovery"): (
                "i2c1-pb6-pb7-exclusive-recovery",),
            ("STM32F103RBT6", "I2C1", "i2c", "irq-messages"): ("i2c1-pb6-pb7",),
            ("STM32F103RBT6", "I2C1", "i2c", "irq-write-messages"): ("i2c1-pb6-pb7",),
            ("STM32F103RBT6", "I2C1", "i2c", "dma-write-messages"): ("i2c1-pb6-pb7",),
            ("STM32F103RBT6", "I2C1", "i2c", "dma-read-messages"): ("i2c1-pb6-pb7",),
            ("STM32F107VCT6", "SPI3", "spi", "short-poll"): ("spi3-pc10-pc11-pc12",),
        })
        f1_controls = {(row.part, row.controller, row.mode): row.reviewed_routes
                       for row in rows if row.family == "stm32f1"
                       and row.kind in {"pwm", "adc", "exti"} and row.reviewed_route_available}
        base_controls = {
            ("STM32F103RBT6", "TIM3", "fixed-pwm"): ("tim3-pa6-ch1",),
            ("STM32F103RBT6", "ADC1", "single-shot"): ("adc1-pa0-in0",),
            ("STM32F103RBT6", "ADC1", "single-trigger-dma"): (
                "adc1-pa0-in0", "adc1-pa0-tim1-cc1"),
            ("STM32F103RBT6", "EXTI13", "edge-event"): ("exti13-pc13",),
            ("STM32F103RBT6", "PVD", "pvd-level"): ("pvd-level",),
        }
        self.assertEqual({key: f1_controls[key] for key in base_controls}, base_controls)
        self.assertTrue(all(not row.physical_qualified for row in rows))
        self.assertTrue(all(row.review_sources for row in rows))

    def test_f103_spi_irq_uses_the_controller_vector_without_dma(self):
        fixture = "tests/integration/assemblies/stm32f1_buses/f103rb-spi-irq.toml"
        result, records = self.selected(fixture)
        self.assertEqual({record.public_class for record in records}, {"spi", "spi_device"})
        source = bindings.emit(result)[1]
        self.assertIn("SPI2_IRQHandler(void)", source)
        self.assertIn("nx_stm32f1_spi_irq(&s_nx_port_spi2)", source)
        self.assertNotIn("DMA1_Channel4_IRQHandler", source)
        self.assertNotIn("DMA1_Channel5_IRQHandler", source)

    def test_f103_irq_writer_qualifies_only_write_and_no_smbus_binding(self):
        fixture = configure.ROOT / (
            "tests/integration/assemblies/stm32f1_i2c_master_irq/f103rb-write.toml")
        result, records = self.selected(fixture.relative_to(configure.ROOT))
        self.assertEqual({record.fields["write_only"] for record in records}, {1})
        self.assertEqual({record.fields["address_bits"] for record in records}, {7})
        source = bindings.emit(result)[1]
        self.assertEqual(source.count("nx_i2c_v1_irq(&s_nx_port_i2c1)"), 2)
        self.assertIn("nx_stm32f1_i2c_irq_open(&s_nx_port_i2c1", source)
        _, smbus = factory.emit_smbus(
            replace(result, components=(*result.components, "smbus")))
        self.assertNotIn("s_nx_smbus_binding_writer", smbus)

    def test_f103_irq_transfer_publishes_only_seven_bit_smbus_binding(self):
        fixture = ("tests/integration/assemblies/stm32f1_i2c_master_irq/"
                   "f103rb-transfer.toml")
        result, records = self.selected(fixture)
        self.assertEqual({record.fields["address_bits"] for record in records},
                         {0, 7, 10})
        self.assertTrue(all("write_only" not in record.fields for record in records))
        source = bindings.emit(result)[1]
        self.assertEqual(source.count("nx_i2c_v1_irq(&s_nx_port_i2c1)"), 2)
        self.assertIn("nx_stm32f1_i2c_irq_open(&s_nx_port_i2c1", source)
        _, smbus = factory.emit_smbus(result)
        self.assertIn("s_nx_smbus_binding_sensor", smbus)
        self.assertNotIn("s_nx_smbus_binding_extended", smbus)

    def test_f103_i2c_dma_write_owns_only_channel_six(self):
        fixture = ("tests/integration/assemblies/stm32f1_i2c_master_irq/"
                   "f103rb-dma-write.toml")
        result, records = self.selected(fixture)
        self.assertEqual({row.fields["write_only"] for row in records}, {1})
        self.assertEqual({row.fields["address_bits"] for row in records}, {7})
        self.assertEqual({row.max_messages for row in records}, {1})
        i2c, = result.controllers
        lane, = i2c.integration.dma_bindings
        self.assertEqual((lane.channel, lane.irq, lane.handler),
                         ("DMA1_Channel6", "DMA1_Channel6_IRQn",
                          "DMA1_Channel6_IRQHandler"))
        source = bindings.emit(result)[1]
        self.assertIn("nx_i2c_v1_dma_irq(&s_nx_port_i2c1, false)", source)
        self.assertNotIn("DMA1_Channel7_IRQHandler", source)

    def test_f103_i2c_dma_write_conflicts_with_usart2_rx(self):
        assemblies = configure.ROOT / "tests/integration/assemblies"
        i2c = assemblies / "stm32f1_i2c_master_irq/f103rb-dma-write.toml"
        uart = assemblies / "stm32f1_uart_rx_dma"
        board = configure.load(assemblies / "stm32f1_buses/board/board.json")
        board["bindings"].extend(
            configure.load(uart / "software-board/board.json")["bindings"])
        uart_header = "[uart.receive]"
        uart_section = ((uart / "f103rb-rx-dma.toml").read_text()
                        .split(uart_header, 1)[1].split("[factory]", 1)[0])
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "i2c-usart2.toml"
            selected = i2c.read_text().replace("../stm32f1_buses/board", "board")
            assembly.write_text(selected + "\n" + uart_header + uart_section)
            with self.assertRaisesRegex(
                    ValueError, r"Resource conflict dma:DMA1:channel6"):
                configure.resolve_ir(assembly)

    def test_f103_i2c_dma_read_owns_only_channel_seven(self):
        fixture = ("tests/integration/assemblies/stm32f1_i2c_master_irq/"
                   "f103rb-dma-read.toml")
        result, records = self.selected(fixture)
        self.assertEqual({row.features for row in records}, {("IRQ", "RX_DMA")})
        self.assertEqual({row.fields["read_only"] for row in records}, {1})
        self.assertEqual({row.fields["address_bits"] for row in records}, {7})
        self.assertEqual({row.max_messages for row in records}, {1})
        i2c, = result.controllers
        lane, = i2c.integration.dma_bindings
        self.assertEqual((lane.channel, lane.irq, lane.handler),
                         ("DMA1_Channel7", "DMA1_Channel7_IRQn",
                          "DMA1_Channel7_IRQHandler"))
        source = bindings.emit(result)[1]
        self.assertIn(".rx = { .control = &DMA1_Channel7->CCR", source)
        self.assertIn("nx_i2c_v1_dma_irq(&s_nx_port_i2c1, true)", source)
        self.assertNotIn("DMA1_Channel6", source)
        _, smbus = factory.emit_smbus(
            replace(result, components=(*result.components, "smbus")))
        self.assertNotIn("s_nx_smbus_binding_reader", smbus)

    def test_f103_i2c_dma_read_conflicts_with_usart2_tx(self):
        assemblies = configure.ROOT / "tests/integration/assemblies"
        i2c = assemblies / "stm32f1_i2c_master_irq/f103rb-dma-read.toml"
        uart = assemblies / "stm32f1_family/f103rb-dma-tx.toml"
        board = configure.load(assemblies / "stm32f1_buses/board/board.json")
        nucleo = configure.load(
            configure.ROOT / "boards/stm32f103rb_nucleo/board.json")
        uart_binding, = (item for item in nucleo["bindings"] if item["id"] == "uart2")
        board["bindings"].append(uart_binding)
        uart_header = "[uart.console]"
        uart_section = (uart_header + uart.read_text()
                        .split(uart_header, 1)[1].split("[factory]", 1)[0])
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "i2c-usart2.toml"
            selected = i2c.read_text().replace("../stm32f1_buses/board", "board")
            assembly.write_text(selected + "\n" + uart_section.replace(
                'mode = "dma-tx"', 'mode = "irq"'))
            configure.resolve_ir(assembly)
            assembly.write_text(selected + "\n" + uart_section)
            with self.assertRaisesRegex(
                    ValueError, r"Resource conflict dma:DMA1:channel7"):
                configure.resolve_ir(assembly)

    def test_f103_i2c_dma_read_rejects_ten_bit_endpoint(self):
        root = configure.ROOT / "tests/integration/assemblies"
        reference = root / "stm32f1_i2c_master_irq/f103rb-dma-read.toml"
        board = root / "stm32f1_buses/board"
        with tempfile.TemporaryDirectory() as temporary:
            assembly = Path(temporary) / reference.name
            assembly.write_text(reference.read_text().replace(
                "../stm32f1_buses/board", str(board)).replace(
                    "address = 82", "address = 677\naddress_bits = 10"))
            with self.assertRaisesRegex(
                    ValueError, r"(?i)(ten.bit|10.bit|address_bits|7.bit)"):
                configure.resolve_ir(assembly)


    def test_f103_tim1_adc_trigger_and_complementary_pwm_conflict(self):
        fixtures = configure.ROOT / "tests/integration/assemblies"
        adc = fixtures / "stm32f1_adc"
        pwm = fixtures / "stm32f1_advanced_pwm"
        board = configure.load(adc / "board/board.json")
        board["bindings"].extend(configure.load(pwm / "board/board.json")["bindings"])
        header = "[advanced_pwm.pair]"
        pwm_section = header + (pwm / "f103rb-tim1.toml").read_text().split(header, 1)[1]
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "f103rb-adc-pwm.toml"
            assembly.write_text((adc / "f103rb-trigger-dma.toml").read_text() + "\n" + pwm_section)
            configure.resolve_ir(assembly)
            assembly.write_text((adc / "f103rb-tim1-trigger-dma.toml").read_text() + "\n" + pwm_section)
            with self.assertRaisesRegex(ValueError, r"Resource conflict controller:TIM1"):
                configure.resolve_ir(assembly)


    def test_unrouted_f407ve_ethernet_is_not_inherited_from_the_zg_route(self):
        rows = matrix.support_catalogue(configure.ROOT)
        ethernet = {row.part: row for row in rows
                    if row.family == "stm32f4" and row.controller == "ETH"
                    and row.mode == "raw-rmii"}
        self.assertEqual(set(ethernet), {
            "STM32F407VET6", "STM32F407ZGT6", "STM32F417ZGT6"})
        self.assertFalse(ethernet["STM32F407VET6"].reviewed_route_available)
        self.assertEqual(ethernet["STM32F407VET6"].reviewed_routes, ())
        self.assertTrue(ethernet["STM32F407ZGT6"].reviewed_route_available)
        self.assertTrue(ethernet["STM32F407ZGT6"].reviewed_routes)
        self.assertTrue(ethernet["STM32F417ZGT6"].reviewed_route_available)
        self.assertTrue(ethernet["STM32F417ZGT6"].reviewed_routes)


    def test_nine_bit_words_keep_nominal_units_and_frozen_projection(self):
        _, records = self.selected(
            "tests/integration/assemblies/io_evolution_assembly/f407-uart9n1.toml")
        record, = [row for row in records if row.public_class == "uart_word"]
        self.assertEqual((record.unit, record.unit_bytes, record.word_bits),
                         ("words", 2, (9,)))
        self.assertFalse(record.physical_qualified)
        with self.assertRaises(FrozenInstanceError):
            record.unit_bytes = 1

    def test_dma_segment_count_is_words_not_the_parent_byte_limit(self):
        _, records = self.selected(
            "tests/integration/assemblies/io_evolution_assembly/"
            "f407-spi-dma-transaction.toml")
        endpoint, = [row for row in records
                      if row.public_class == "spi_dma_transaction_device"]
        self.assertEqual(endpoint.unit, "words")
        self.assertIsNone(endpoint.unit_bytes)
        self.assertEqual(endpoint.word_bits, (8, 16))
        self.assertEqual(endpoint.max_segment_units, "UINT16_MAX")
        self.assertEqual(endpoint.max_segments, "NX_SPI_MAX_SEGMENTS")
        self.assertEqual(endpoint.max_total_units,
                         "NX_SPI_MAX_SEGMENTS * UINT16_MAX")

    def test_spi_segment_count_does_not_become_an_i2c_message_count(self):
        _, records = self.selected(
            "tests/integration/assemblies/io_evolution_assembly/"
            "f407-spi-dma-transaction.toml")
        for record in records:
            if record.public_class.startswith("spi_dma_transaction"):
                with self.subTest(public_class=record.public_class):
                    self.assertIsNone(record.max_messages)
                    self.assertEqual(record.max_segments,
                                     "NX_SPI_MAX_SEGMENTS")

    def test_polling_endpoint_width_does_not_change_the_byte_controller(self):
        _, records = self.selected(
            "tests/integration/assemblies/io_evolution_assembly/f407-spi-transaction.toml")
        controller, = [row for row in records if row.public_class == "spi"]
        endpoint, = [row for row in records
                      if row.public_class == "spi_transaction_device"]
        self.assertEqual(controller.fields["word_bits"], 8)
        self.assertEqual(controller.word_bits, (8,))
        self.assertEqual(endpoint.word_bits, (8, 16))
        self.assertEqual(endpoint.fields["word_bits"], 0)

    def test_selected_endpoint_ceiling_is_its_authored_device_ceiling(self):
        fixture = configure.ROOT / (
            "tests/integration/assemblies/io_evolution_assembly/f407-spi-transaction.toml")
        original = fixture.read_text().replace(
            'board_package = "../stm32_assembly/zg_board"',
            'board_package = "' + str(configure.ROOT /
                                      "tests/integration/assemblies/stm32_assembly/zg_board")
            + '"')
        beginning, endpoint = original.split("[spi_device.sensor0]", 1)
        endpoint = endpoint.replace("max_hz = 1000000", "max_hz = 500000", 1)
        for driver, namespace in (("spi-transaction", "spi_transaction_device"),
                                   ("spi-endpoint", "spi_device")):
            with self.subTest(driver=driver), \
                    tempfile.TemporaryDirectory() as temporary:
                path = Path(temporary) / "assembly.toml"
                contents = beginning + "[spi_device.sensor0]" + endpoint
                path.write_text(contents.replace('driver = "spi-transaction"',
                                                  'driver = "' + driver + '"'))
                result = configure.resolve_ir(path, test_support=native_fixture(path))
                records = self.compiler().for_configuration(result)
                controller, = [row for row in records
                                if row.public_class == "spi"]
                selected, = [row for row in records
                              if row.public_class == namespace]
                self.assertEqual(controller.fields["configured_max_hz"],
                                 1000000)
                self.assertEqual(selected.fields["configured_max_hz"], 500000)







class ExistingConsumerAuthorityTests(unittest.TestCase):

    def test_selected_compiler_is_a_real_configuration_dependency(self):
        paths, identity = dependencies.snapshot(mode="platform",
                                                family="stm32f4")
        helper = "tools/configure/selected_contracts.py"
        self.assertIn(helper, paths)
        self.assertEqual(sum(row["path"] == helper
                             for row in identity["files"]), 1)


    def test_factory_model_flag_cannot_disagree_with_its_actual_provider(self):
        item = ControllerIR.create({
            "id": "pin", "binding": "pin", "kind": "gpio",
            "pins": (), "route": "capability-rejection-fixture",
            "controller": "GPIO0", "mode": "input", "mask": 1,
            "initial": 0}, "native")
        resolved = configure.resolve_ir(configure.ROOT /
            "tests/support/native/assemblies/native-gpio.toml",
            test_support=True)
        item = replace(item, provider_context=resolved.provider_context)
        with self.assertRaisesRegex(ValueError, "model.*provider"):
            factory._capability(item, False)

    def test_capability_class_cannot_invent_a_face_for_another_kind(self):
        item = ControllerIR.create({
            "id": "pin", "binding": "pin", "kind": "gpio",
            "pins": (), "route": "capability-rejection-fixture",
            "controller": "GPIO0", "mode": "input", "mask": 1,
            "initial": 0}, "native")
        resolved = configure.resolve_ir(configure.ROOT /
            "tests/support/native/assemblies/native-gpio.toml",
            test_support=True)
        item = replace(item, provider_context=resolved.provider_context)
        with self.assertRaisesRegex(ValueError, "class.*selected"):
            factory._capability(item, True, public_class="mdio")


if __name__ == "__main__":
    unittest.main()
