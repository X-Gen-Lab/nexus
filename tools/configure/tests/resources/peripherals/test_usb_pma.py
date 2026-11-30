"""PMA uses the existing USB faces and exact, separate packet-memory facts."""
from dataclasses import FrozenInstanceError
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate
from tools.configure.ir import (UsbEndpointOptions, UsbPmaEp1DeviceOptions,
                                UsbPmaDeviceOptions)


FIXTURE = gate.ROOT / "tests/integration/assemblies/stm32f1_pma_device"


class UsbPmaConfigurationTests(unittest.TestCase):
    def test_f103rb_can_opt_into_the_clock_retained_remote_profile(self):
        fixture = FIXTURE / "f103rb-remote.toml"
        typed = gate.resolve_ir(fixture)
        self.assertTrue(typed.controllers[0].options.remote_wakeup)
        output = Path(self.directory) / "remote"
        gate.configure(fixture, output)
        self.assertIn("set(NEXUS_FEATURE_USB_REMOTE_WAKEUP ON)",
                      (output / "selection.cmake").read_text())

    def test_remote_profile_requires_the_reviewed_pma_owner(self):
        for fixture, board in (("f102rb.toml", "f102rb-board"),
                               ("f103rb-bulk.toml", "rb-board")):
            with self.subTest(fixture=fixture):
                content = (FIXTURE / fixture).read_text()
                content = content.replace(json.dumps(board),
                                          json.dumps(str(FIXTURE / board)))
                content = content.replace("event_capacity = 4",
                                          "remote_wakeup = true\nevent_capacity = 4")
                self.assembly.write_text(content)
                with self.assertRaisesRegex(ValueError, "reviewed control-only owner"):
                    gate.resolve_ir(self.assembly)

    def setUp(self):
        shared = tempfile.TemporaryDirectory()
        self.addCleanup(shared.cleanup)
        self.directory = Path(shared.name)
        self.assembly = self.directory / "assembly.toml"
        self.content = (FIXTURE / "f103rb.toml").read_text().replace(
            'board_package = "rb-board"',
            'board_package = ' + json.dumps(str(FIXTURE / "rb-board")))

    def test_generated_faces_distinguish_pma_bytes_from_fifo_words(self):
        ir = gate.resolve_ir(FIXTURE / "f103rb.toml")
        options = ir.controllers[0].options
        self.assertIsInstance(options, UsbPmaDeviceOptions)
        self.assertEqual((options.pma_layout.bytes, options.pma_layout.table_bytes,
                          options.pma_layout.tx_offset, options.pma_layout.rx_offset),
                         (512, 64, 64, 128))
        with self.assertRaises(FrozenInstanceError):
            options.pma_layout.tx_offset = 100
        self.assertFalse(ir.physical_qualified)
        self.assertTrue(all(isinstance(item.options, UsbEndpointOptions)
                            and not hasattr(item.options, "fifo_words")
                            for item in ir.devices))
        claims = {claim.key for claim in ir.claims}
        self.assertTrue({"pin:PA0", "pin:PA1", "pin:PA11", "pin:PA12",
                         "clock:USBFS48", "memory:usb-can-pma",
                         "irq:USB_LP_CAN1_RX0"} <= claims)

        out = self.directory / "out"
        gate.configure(FIXTURE / "f103rb.toml", out)
        public = (out / "nexus_factory.h").read_text()
        code = (out / "bindings.c").read_text()
        self.assertIn("nx_factory_usb_endpoint", public)
        self.assertIn("USB_LP_CAN1_RX0_IRQHandler", code)
        self.assertIn("nx_stm32f1_usb_pma_board_prepare", code)
        self.assertNotIn("nx_factory_usb_profile", public)
        self.assertNotIn("nx_factory_usb_activation", public)
        self.assertNotIn("fifo_words", code)

    def test_f102_has_its_own_irq_clock_and_packet_memory(self):
        ir = gate.resolve_ir(FIXTURE / "f102rb.toml")
        self.assertIsInstance(ir.controllers[0].options, UsbPmaDeviceOptions)
        claims = {claim.key for claim in ir.claims}
        self.assertIn("irq:USB_LP", claims)
        self.assertIn("memory:usb-pma", claims)
        self.assertNotIn("irq:USB_LP_CAN1_RX0", claims)
        self.assertNotIn("memory:usb-can-pma", claims)
        out = self.directory / "f102"
        gate.configure(FIXTURE / "f102rb.toml", out)
        code = (out / "bindings.c").read_text()
        self.assertIn("USB_LP_IRQHandler", code)
        self.assertNotIn("USB_LP_CAN1_RX0_IRQHandler", code)
        self.assertIn("48000000", (out / "nexus_config.h").read_text())

    def test_rejects_fifo_handoff_wrong_clock_or_missing_ep0(self):
        bad_assemblies = (
            (self.content + "fifo_words = 16\n", "without FIFO"),
            (self.content.replace('direction = "out"', 'direction = "in"'),
             "one EP0 IN and one EP0 OUT"),
            (self.content.replace('clock = "hse8-mco-pll72"', 'clock = "hsi8"'),
             "clock"),
            (self.content.replace('"self-powered-pa0-pa1-pa11-pa12"', '"absent"'),
             "hardware"),
        )
        for content, message in bad_assemblies:
            with self.subTest(message=message):
                self.assembly.write_text(content)
                with self.assertRaisesRegex(ValueError, message):
                    gate.resolve_ir(self.assembly)

    def test_typed_bulk_pair_has_an_activation_face_and_disjoint_offsets(self):
        ir = gate.resolve_ir(FIXTURE / "f103rb-bulk.toml")
        options = ir.controllers[0].options
        self.assertIsInstance(options, UsbPmaEp1DeviceOptions)
        self.assertEqual((options.ep1_layout.tx_offset,
                          options.ep1_layout.rx_offset,
                          options.ep1_layout.max_packet), (192, 256, 64))
        self.assertEqual({(item.options.number, item.options.direction)
                          for item in ir.devices},
                         {(0, "in"), (0, "out"), (1, "in"), (1, "out")})
        self.assertIn("memory:usb-can-pma", {claim.key for claim in ir.claims})
        out = self.directory / "bulk"
        gate.configure(FIXTURE / "f103rb-bulk.toml", out)
        public = (out / "nexus_factory.h").read_text()
        code = (out / "bindings.c").read_text()
        self.assertIn("nx_factory_usb_activation", public)
        self.assertIn("nx_stm32f1_usb_pma_ep1_activation_ops", code)
        self.assertNotIn("nx_factory_usb_profile", public)
        self.assertNotIn("fifo_words", code)

    def test_cdc_profile_adds_only_one_interrupt_in_to_the_bulk_pair(self):
        fixture = FIXTURE / "f103rb-cdc-acm.toml"
        ir = gate.resolve_ir(fixture)
        self.assertEqual({(item.options.number, item.options.direction,
                           item.options.transfer, item.options.max_packet)
                          for item in ir.devices},
                         {(0, "in", "control", 64), (0, "out", "control", 64),
                          (1, "in", "bulk", 64), (1, "out", "bulk", 64),
                          (2, "in", "interrupt", 8)})
        self.assertIn("memory:usb-can-pma", {claim.key for claim in ir.claims})
        self.assertFalse(ir.physical_qualified)
        out = self.directory / "cdc"
        gate.configure(fixture, out)
        public = (out / "nexus_factory.h").read_text()
        code = (out / "bindings.c").read_text()
        self.assertIn("nx_factory_usb_activation", public)
        self.assertIn("nx_factory_usb_profile", public)
        self.assertIn("NX_USB_ENDPOINT_ID_NOTIFICATION", public)
        self.assertIn("NX_USB_PROFILE_PACKET_MEMORY", code)
        self.assertIn("NX_USB_PROFILE_INTERRUPT", code)
        self.assertIn(".ep2_layout = { .tx_address = 320u, .tx_capacity = 8u }", code)

    def test_cdc_notification_requires_the_exact_selected_profile(self):
        content = (FIXTURE / "f103rb-cdc-acm.toml").read_text().replace(
            'board_package = "rb-board"',
            'board_package = ' + json.dumps(str(FIXTURE / "rb-board")))
        prefix, notification = content.split("[usb_endpoint.notification]", 1)
        for edited in (prefix,
                       content.replace("device-pma-bulk-notify", "device-pma-bulk"),
                       prefix + "[usb_endpoint.notification]" +
                       notification.replace('direction = "in"', 'direction = "out"'),
                       content.replace('components = ["st-usb-device"]', 'components = []'),
                       content.replace("max_packet = 8", "max_packet = 16")):
            with self.subTest(assembly=edited):
                self.assembly.write_text(edited)
                with self.assertRaises(ValueError):
                    gate.resolve_ir(self.assembly)

    def test_rejects_partial_wrong_width_and_wrong_type_bulk_selection(self):
        content = (FIXTURE / "f103rb-bulk.toml").read_text().replace(
            'board_package = "rb-board"',
            'board_package = ' + json.dumps(str(FIXTURE / "rb-board")))
        bad_assemblies = (
            (content.rsplit("[usb_endpoint.data_out]", 1)[0],
             "the selected EP1 pair"),
            (content.replace("max_packet = 64", "max_packet = 32"),
             "64-byte"),
            (content.replace('transfer = "bulk"', 'transfer = "interrupt"'),
             "endpoint number and transfer"),
        )
        for edited, message in bad_assemblies:
            with self.subTest(message=message):
                self.assembly.write_text(edited)
                with self.assertRaisesRegex(ValueError, message):
                    gate.resolve_ir(self.assembly)

    def test_f102_pma_data_pair_keeps_its_independent_lp_source(self):
        variants = (("bulk", "BULK"), ("interrupt", "INTERRUPT"),
                    ("st-device", "BULK"))
        for name, transfer in variants:
            with self.subTest(variant=name):
                fixture = FIXTURE / ("f102rb-" + name + ".toml")
                ir = gate.resolve_ir(fixture)
                options = ir.controllers[0].options
                self.assertIsInstance(options, UsbPmaEp1DeviceOptions)
                self.assertEqual((options.ep1_layout.tx_offset,
                                  options.ep1_layout.rx_offset), (192, 256))
                claims = {claim.key for claim in ir.claims}
                self.assertTrue({"memory:usb-pma", "irq:USB_LP"} <= claims)
                self.assertNotIn("memory:usb-can-pma", claims)
                self.assertEqual({(item.options.direction, item.options.transfer)
                                  for item in ir.devices if item.options.number == 1},
                                 {("in", transfer.lower()), ("out", transfer.lower())})
                out = self.directory / name
                gate.configure(fixture, out)
                source = (out / "bindings.c").read_text()
                self.assertIn("USB_LP_IRQHandler", source)
                self.assertNotIn("USB_LP_CAN1_RX0_IRQHandler", source)
                self.assertIn(".ep1_type = USB_EP_" + transfer, source)
                self.assertEqual("NX_USB_PROFILE_PACKET_MEMORY" in source,
                                 name == "st-device")

    def test_interrupt_pair_projects_the_exact_hardware_type_without_fifo(self):
        fixture = FIXTURE / "f103rb-interrupt.toml"
        ir = gate.resolve_ir(fixture)
        self.assertEqual({(item.options.direction, item.options.transfer)
                          for item in ir.devices if item.options.number == 1},
                         {("in", "interrupt"), ("out", "interrupt")})
        self.assertIn("memory:usb-can-pma", {claim.key for claim in ir.claims})
        out = self.directory / "interrupt"
        gate.configure(fixture, out)
        source = (out / "bindings.c").read_text()
        self.assertIn(".ep1_type = USB_EP_INTERRUPT", source)
        self.assertNotIn("fifo_words", source)

    def test_pma_rejects_mixed_interrupt_and_bulk_on_one_hardware_row(self):
        content = (FIXTURE / "f103rb-interrupt.toml").read_text().replace(
            'board_package = "rb-board"',
            'board_package = ' + json.dumps(str(FIXTURE / "rb-board")))
        self.assembly.write_text(content.replace('transfer = "interrupt"',
                                                 'transfer = "bulk"', 1))
        with self.assertRaisesRegex(ValueError, "endpoint number and transfer"):
            gate.resolve_ir(self.assembly)

    def test_only_selected_st_core_requests_a_pma_packet_profile(self):
        out = self.directory / "st-device"
        gate.configure(FIXTURE / "f103rb-st-device.toml", out)
        header = (out / "nexus_factory.h").read_text()
        code = (out / "bindings.c").read_text()
        self.assertIn("nx_factory_usb_profile", header)
        self.assertIn("NX_USB_PROFILE_PACKET_MEMORY", code)
        self.assertIn("48000000U, 0U, 0U, 8U", code)
        gate.configure(FIXTURE / "f103rb-bulk.toml", self.directory / "no-core")
        self.assertNotIn("nx_factory_usb_profile",
                         (self.directory / "no-core/nexus_factory.h").read_text())
