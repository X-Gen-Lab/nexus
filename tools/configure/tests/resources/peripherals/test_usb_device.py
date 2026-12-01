"""Exact selected USB directions/FIFOs, cold clock ownership and typed faces."""
from tools.configure.tests.native_fixture import native_fixture
from dataclasses import FrozenInstanceError
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure as gate


class UsbConfigurationTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)

    def assembly(self, family="stm32-zg", mutate=None):
        source = gate.ROOT / "tests/integration/assemblies/usb_assembly" / (family + ".toml")
        content = source.read_text()
        package = source.parent / (family + "-board")
        content = content.replace(f'board_package="{family}-board"',
                                  'board_package=' + json.dumps(str(package)))
        if mutate is not None:
            content = mutate(content)
        path = self.root / "assembly.toml"
        path.write_text(content)
        return path

    def test_two_parts_resolve_exact_software_only_fs_irq_and_no_dma_claim(self):
        for family in ('stm32-zg', 'stm32-ve'):
            with self.subTest(family=family):
                ir = gate.resolve_ir(self.assembly(family), test_support=native_fixture(self.assembly(family)))
                self.assertFalse(ir.physical_qualified)
                self.assertEqual(len(ir.controllers), 1)
                self.assertEqual(len(ir.devices), 4)
                self.assertEqual(ir.controllers[0].options.rx_fifo_words, 96)
                self.assertFalse(ir.controllers[0].options.vbus_sensing)
                with self.assertRaises(FrozenInstanceError):
                    ir.controllers[0].options.rx_fifo_words = 100
                claims = {item.key for item in ir.claims}
                self.assertIn("pin:PA11", claims)
                self.assertIn("pin:PA12", claims)
                self.assertIn("irq:OTG_FS", claims)
                self.assertFalse(any(item.startswith("dma:") for item in claims))
                self.assertIn("clock:USBFS48", claims)

    def interrupt_endpoint(self, **changes):
        fields = {"controller": '"fs"', "number": "2", "direction": '"in"',
                  "transfer": '"interrupt"', "max_packet": "10",
                  "fifo_words": "16"}
        fields.update(changes)
        return ("\n[usb_endpoint.notification]\n" +
                "\n".join(key + "=" + value for key, value in fields.items()
                          if value is not None) + "\n")

    def test_isochronous_endpoints_preserve_type_and_real_fifo_limits(self):
        path = self.assembly(mutate=lambda text: text.replace(
            'transfer="bulk"', 'transfer="isochronous"'))
        output = self.root / "iso"
        gate.configure(path, output, test_support=native_fixture(path))
        self.assertIn("NX_USB_PROFILE_ISOCHRONOUS",
                      (output / "bindings.c").read_text())
        ir = gate.resolve_ir(path, test_support=native_fixture(path))
        self.assertEqual(ir.devices[2].options.transfer, "isochronous")
        path.write_text(path.read_text().replace(
            'transfer="isochronous"\nmax_packet=64\nfifo_words=32',
            'transfer="isochronous"\nmax_packet=1023\nfifo_words=256', 1))
        # An endpoint maximum is not permission to exceed the 320-word core.
        with self.assertRaisesRegex(ValueError, "FIFO"):
            gate.resolve_ir(path, test_support=native_fixture(path))

    def test_interrupt_in_preserves_exact_typed_plan_and_existing_bulk_ports(self):
        for family in ('stm32-zg', 'stm32-ve'):
            with self.subTest(family=family):
                path = self.assembly(family, mutate=lambda text:
                                     text + self.interrupt_endpoint())
                ir = gate.resolve_ir(path, test_support=native_fixture(path))
                options = next(item.options for item in ir.devices
                               if item.id == "notification")
                self.assertEqual((options.number, options.direction,
                                  options.transfer, options.max_packet,
                                  options.fifo_start,
                                  options.fifo_words),
                                 (2, "in", "interrupt", 10, 160, 16))
                self.assertEqual(len(ir.devices), 5)
                self.assertFalse(ir.physical_qualified)
                with self.assertRaises(FrozenInstanceError):
                    options.transfer = "bulk"
                claims = {item.key for item in ir.claims}
                controller = "OTG_FS"
                self.assertIn("usb:" + controller + ":endpoint:2:in", claims)
                self.assertFalse(any(item.startswith("dma:") for item in claims))
                output = self.root / (family + "-interrupt")
                gate.configure(path, output, test_support=native_fixture(path))
                source = (output / "bindings.c").read_text()
                self.assertIn("static nx_usb_endpoint_t s_nx_usb_endpoints_fs[5]",
                              source)
                self.assertIn("NX_USB_PROFILE_INTERRUPT", source)
                self.assertIn("NX_USB_PROFILE_BULK", source)
                self.assertNotIn("malloc", source)

    def test_full_speed_interrupt_out_uses_shared_rx_fifo_without_tx_storage(self):
        path = self.assembly(mutate=lambda text: text +
            self.interrupt_endpoint(direction='"out"', fifo_words=None))
        ir = gate.resolve_ir(path, test_support=native_fixture(path))
        options = next(item.options for item in ir.devices
                       if item.id == "notification")
        self.assertEqual(options.direction, "out")
        self.assertEqual(options.fifo_words, 0)

    def test_interrupt_in_accepts_full_speed_non_power_of_two_packet_bounds(self):
        for maximum in (1, 10, 64):
            with self.subTest(maximum=maximum):
                path = self.assembly(mutate=lambda text: text +
                    self.interrupt_endpoint(max_packet=str(maximum)))
                ir = gate.resolve_ir(path, test_support=native_fixture(path))
                options = next(item.options for item in ir.devices
                               if item.id == "notification")
                self.assertEqual(options.max_packet, maximum)

    def test_interrupt_in_rejects_unsupported_and_ambiguous_authored_fields(self):
        changes = ({"max_packet": "0"}, {"max_packet": "65"},
                   {"max_packet": "true"}, {"direction": '"out"',
                    "fifo_words": "16"}, {"number": "0"}, {"number": "4"},
                   {"transfer": '"unsupported"'}, {"interval_frames": "16"},
                   {"fifo_words": "15"}, {"fifo_words": "161"},
                   {"polling_worker": "true"})
        for change in changes:
            with self.subTest(change=change), self.assertRaises(ValueError):
                gate.resolve_ir(self.assembly(mutate=lambda text:
                    text + self.interrupt_endpoint(**change)), test_support=native_fixture(self.assembly(mutate=lambda text:
                    text + self.interrupt_endpoint(**change))))
        for legacy in ('transfer="control"', 'transfer="bulk"'):
            with self.subTest(legacy=legacy), self.assertRaises(ValueError):
                gate.resolve_ir(self.assembly(mutate=lambda text:
                    text.replace(legacy, legacy + "\ninterval_frames=1", 1)), test_support=native_fixture(self.assembly(mutate=lambda text:
                    text.replace(legacy, legacy + "\ninterval_frames=1", 1))))

    def test_interrupt_in_keeps_optional_profile_emission_opt_out(self):
        path = self.assembly(mutate=lambda text:
            text.replace("capabilities=true", "capabilities=false") +
            self.interrupt_endpoint())
        output = self.root / "interrupt-no-capabilities"
        gate.configure(path, output, test_support=native_fixture(path))
        header = (output / "nexus_factory.h").read_text()
        source = (output / "bindings.c").read_text()
        self.assertNotIn("nx_factory_usb_profile", header)
        self.assertNotIn("nx_usb_endpoint_profile_t", source)
        self.assertIn("static nx_usb_endpoint_t s_nx_usb_endpoints_fs[5]", source)

    def test_fifo_starts_are_one_typed_plan_with_exact_selected_storage(self):
        ir = gate.resolve_ir(self.assembly(), test_support=native_fixture(self.assembly()))
        directions = {(item.options.number, item.options.direction): item.options
                      for item in ir.devices}
        self.assertEqual(directions[(0, "in")].fifo_start, 96)
        self.assertEqual(directions[(1, "in")].fifo_start, 128)
        self.assertEqual(directions[(1, "out")].fifo_start, 0)
        with self.assertRaises(FrozenInstanceError):
            ir.devices[0].options.max_packet = 8
        output = self.root / "generated"
        gate.configure(self.assembly(), output, test_support=native_fixture(self.assembly()))
        source = (output / "bindings.c").read_text()
        header = (output / "nexus_factory.h").read_text()
        self.assertIn("static nx_usb_endpoint_t s_nx_usb_endpoints_fs[4]", source)
        self.assertIn("static nx_usb_event_t s_nx_usb_events_fs[8]", source)
        self.assertIn("const nx_usb_device_port_t* nx_factory_usb_device(", header)
        self.assertIn("const nx_usb_endpoint_port_t* nx_factory_usb_endpoint(", header)
        self.assertIn("&nx_usb_fs_device_ops, &s_nx_port_fs", source)
        self.assertIn(".ops = &nx_usb_fs_endpoint_ops, "
                      ".context = &s_nx_usb_endpoints_fs[", source)
        self.assertNotIn("malloc", source)

    def test_cold_failure_retains_typed_prepare_and_close_responsibility(self):
        output = self.root / "generated"
        gate.configure(self.assembly(), output, test_support=native_fixture(self.assembly()))
        source = (output / "bindings.c").read_text()
        self.assertIn("(nx_lifecycle_acquisition_t){ "
                      "nx_stm32_usb_cold_prepare(&s_nx_port_fs, "
                      "&s_nx_usb_config_fs, &s_nx_usb_pin_leases_fs), true }",
                      source)
        self.assertIn("nx_stm32_usb_cold_close(", source)
        self.assertIn(".resources_release = nx_platform_resources_release,",
                      source)
        self.assertIn("static const nx_stm32_usb_cold_config_t", source)
        self.assertIn("static const nx_usb_endpoint_config_t", source)
        self.assertNotIn("nx_stm32_usb_clock_start(", source)
        self.assertNotIn("nx_stm32_pin_restore(", source)

    def test_packet_type_direction_number_and_fifo_bounds_fail_closed(self):
        changes = (("rx_fifo_words=96", "rx_fifo_words=47"),
                   ("fifo_words=32", "fifo_words=15"),
                   ("fifo_words=32", "fifo_words=240"),
                   ("max_packet=64", "max_packet=65"),
                   ('transfer="bulk"', 'transfer="unsupported"'),
                   ('direction="in"', 'direction="sideways"'),
                   ("number=1", "number=4"),
                   ("poll_limit=128", "poll_limit=0"),
                   ("drain_timeout_us=1000", "drain_timeout_us=0"),
                   ("clock_timeout_us=5000", "clock_timeout_us=0"),
                   ("event_capacity=8", "event_capacity=true"))
        for before, after in changes:
            with self.subTest(after=after), self.assertRaisesRegex(ValueError, "USB"):
                gate.resolve_ir(self.assembly(mutate=lambda text: text.replace(before, after)), test_support=native_fixture(self.assembly(mutate=lambda text: text.replace(before, after))))

    def test_ep0_directions_are_required_and_cannot_be_bulk_or_non64(self):
        changes = (('number=0\ndirection="out"', 'number=2\ndirection="out"'),
                   ('transfer="control"', 'transfer="bulk"'),
                   ('number=0\ndirection="in"\ntransfer="control"\nmax_packet=64',
                    'number=0\ndirection="in"\ntransfer="control"\nmax_packet=32'))
        for before, after in changes:
            with self.subTest(after=after), self.assertRaisesRegex(ValueError, "USB"):
                gate.resolve_ir(self.assembly(mutate=lambda text: text.replace(before, after)), test_support=native_fixture(self.assembly(mutate=lambda text: text.replace(before, after))))

    def test_duplicate_directions_out_fifo_and_unknown_options_are_rejected(self):
        changes = (('number=1\ndirection="out"', 'number=0\ndirection="out"'),
                   ('direction="out"\ntransfer="bulk"\nmax_packet=64',
                    'direction="out"\ntransfer="bulk"\nmax_packet=64\nfifo_words=16'),
                   ('vbus_sensing=false', 'vbus_sensing=false\ndma=true'))
        for before, after in changes:
            with self.subTest(after=after), self.assertRaises(ValueError):
                gate.resolve_ir(self.assembly(mutate=lambda text: text.replace(before, after)), test_support=native_fixture(self.assembly(mutate=lambda text: text.replace(before, after))))

    def test_unknown_external_vbus_electrical_path_is_not_promoted_by_pin_facts(self):
        with self.assertRaisesRegex(ValueError, "VBUS.*reviewed"):
            gate.resolve_ir(self.assembly(mutate=lambda text: text.replace(
                "vbus_sensing=false", "vbus_sensing=true")), test_support=native_fixture(self.assembly(mutate=lambda text: text.replace(
                "vbus_sensing=false", "vbus_sensing=true"))))

    def test_reserved_shared_clock_is_rejected_before_emission(self):
        path = self.assembly("stm32-zg")
        package = self.root / "board"
        package.mkdir()
        source = gate.ROOT / "tests/integration/assemblies/usb_assembly/stm32-zg-board/board.json"
        board = gate.load(source)
        board["reserved_resources"].append("clock:USBFS48")
        (package / "board.json").write_text(json.dumps(board))
        content = path.read_text()
        start = content.index("board_package=")
        end = content.index("\n", start)
        path.write_text(content[:start] + 'board_package="board"' + content[end:])
        with self.assertRaisesRegex(ValueError, "Resource conflict clock:USBFS48"):
            gate.resolve_ir(path, test_support=native_fixture(path))

    def test_unselected_usb_generates_no_state_clock_or_vectors(self):
        output = self.root / "generated"
        gate.configure(gate.ROOT / "tools/configure/assemblies/qiming-baremetal.toml", output, test_support=native_fixture(gate.ROOT / "tools/configure/assemblies/qiming-baremetal.toml"))
        source = (output / "bindings.c").read_text()
        self.assertNotIn("static nx_usb_controller_t", source)
        self.assertNotIn("nx_stm32_usb_clock_start", source)
        self.assertNotIn("OTG_FS_IRQHandler", source)


if __name__ == "__main__":
    unittest.main()


class ConnectivityUsbDeviceTests(unittest.TestCase):
    def test_f107_iso_in_uses_one_extra_endpoint_and_one_tx_fifo(self):
        fixture = (gate.ROOT / "tests/integration/assemblies"
                   / "stm32f1_connectivity_dwc/f107vc-iso-in.toml")
        result = gate.resolve_ir(fixture)
        self.assertEqual(result.part, "STM32F107VCT6")
        self.assertEqual(len(result.devices), 3)
        iso, = [device.options for device in result.devices
                if device.options.number == 1]
        self.assertEqual((iso.direction, iso.transfer, iso.max_packet,
                          iso.fifo_start, iso.fifo_words),
                         ("in", "isochronous", 32, 80, 16))
        self.assertFalse(result.physical_qualified)

    def test_ep2_notification_adds_one_independent_in_direction(self):
        fixture = gate.ROOT / "tests/integration/assemblies/stm32f1_connectivity_dwc"
        for part in ("f105vc", "f107vc"):
            with self.subTest(part=part):
                resolved = gate.resolve_ir(fixture / (part + "-ep2.toml"))
                self.assertEqual(len(resolved.devices), 5)
                (notification,) = [item.options for item in resolved.devices
                                   if item.options.number == 2]
                self.assertEqual(
                    (notification.direction, notification.transfer,
                     notification.max_packet, notification.fifo_start,
                     notification.fifo_words), ("in", "interrupt", 8, 96, 16))

    def test_otg_fs_data_pair_keeps_its_own_fifo_and_endpoint_storage(self):
        fixture = gate.ROOT / "tests/integration/assemblies/stm32f1_connectivity_dwc"
        with tempfile.TemporaryDirectory() as directory:
            profiles = ("f105vc-bulk", "f107vc-bulk", "f105vc-interrupt",
                        "f107vc-interrupt")
            for profile in profiles:
                with self.subTest(profile=profile):
                    transfer = profile.split("-")[1]
                    assembly = fixture / (profile + ".toml")
                    ir = gate.resolve_ir(assembly)
                    data = [item.options for item in ir.devices
                            if item.options.number == 1]
                    self.assertEqual(
                        {(item.direction, item.transfer, item.fifo_start,
                          item.fifo_words, item.max_packet) for item in data},
                        {("in", transfer, 80, 16, 64), ("out", transfer, 0, 0, 64)})
                    output = Path(directory) / profile
                    gate.configure(assembly, output)
                    source = (output / "bindings.c").read_text()
                    public = (output / "nexus_factory.h").read_text()
                    self.assertIn("OTG_FS_IRQHandler", source)
                    self.assertIn("nx_usb_fs_activation_ops", source)
                    self.assertIn("NX_USB_ENDPOINT_ID_DATA_IN", public)

    def test_exact_sensed_ep0_bindings_reject_out_of_scope_options(self):
        import shutil

        fixture = gate.ROOT / "tests/integration/assemblies/stm32f1_connectivity_dwc"
        source = (fixture / "f105vc.toml").read_text(encoding="utf-8")
        for part in ("f105vc", "f107vc"):
            result = gate.resolve_ir(fixture / (part + ".toml")).to_dict()
            claims = {claim["key"] for claim in result["resource_plan"]["claims"]}
            self.assertLessEqual({"pin:PA9", "pin:PA11", "pin:PA12", "clock:USBFS48"}, claims)
            self.assertNotIn("memory:usb-can-pma", claims)

        cases = (
            (source.replace('pa9-vbus-pa11-pa12', 'absent'), "Board hardware requirement"),
            (source.replace('hse25-crystal-pll72', 'hsi8'), "requires clock profile"),
            (source.replace('vbus_sensing = true', 'vbus_sensing = false'), "VBUS sensing"),
            (source.replace('number = 0', 'number = 1').replace('transfer = "control"', 'transfer = "bulk"'),
             "include EP0"),
        )
        bulk = (fixture / "f105vc-bulk.toml").read_text(encoding="utf-8")
        ep2 = (fixture / "f105vc-ep2.toml").read_text(encoding="utf-8")
        cases += (
            (bulk.rsplit("[usb_endpoint.data_out]", 1)[0], "complete reviewed data endpoint set"),
            (bulk.replace('transfer = "bulk"', 'transfer = "interrupt"', 1),
             "complete reviewed data endpoint set"),
            (bulk.replace('transfer = "bulk"', 'transfer = "isochronous"'),
             "complete reviewed data endpoint set"),
            (bulk.replace('number = 1', 'number = 2'), "complete reviewed data endpoint set"),
            (ep2.replace('number = 2\ndirection = "in"',
                         'number = 2\ndirection = "out"').rsplit("fifo_words", 1)[0],
             "complete reviewed data endpoint set"),
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(fixture / "f105vc-board", root / "f105vc-board")
            assembly = root / "case.toml"
            for contents, cause in cases:
                with self.subTest(cause=cause):
                    assembly.write_text(contents, encoding="utf-8")
                    with self.assertRaisesRegex(gate.ConfigurationError, cause):
                        gate.resolve_ir(assembly)
