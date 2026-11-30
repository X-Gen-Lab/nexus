"""Task-driven CAN selection and exclusive packet SRAM ownership."""
from pathlib import Path
import shutil
import tempfile
from types import SimpleNamespace
import unittest

from tools.configure import can, configure as gate, ir, selected_contracts
from tools.configure.providers.common import mode_traits
from tools.configure.resource_graph import resource_claims


class CanPollContracts(unittest.TestCase):
    def test_fixed_polling_without_domain_facts_cannot_author_filters(self):
        traits = mode_traits("can", "classic-poll")
        self.assertFalse(traits.irq)
        self.assertFalse(traits.dma)
        provider = SimpleNamespace(CAN_INTEGRATION=None)
        can.validate_soc({"controllers": {"BUS_A": {
            "kind": "can", "modes": ["classic-poll"], "irq": []}}}, provider)
        selected = {"id": "test", "kind": "can", "mode": "classic-poll"}
        can.validate_selection(selected, provider, 4096)
        self.assertEqual(ir.mode_options(selected), ir.NoOptions())
        hardware = SimpleNamespace(MODEL=False, CLASSIC_CAN_MAILBOXES=1, PUBLIC_FORMATS={"can"})
        traits = selected_contracts._format(
            SimpleNamespace(kind="can", mode="classic-poll", options=ir.NoOptions()),
            hardware, traits)
        self.assertEqual(traits["timestamp_source"], "service_observation")
        self.assertEqual(traits["fields"]["hardware_tx_mailboxes"], 1)
        self.assertIsNone(can.resolve_domain(
            None, [selected], {}, provider, None, {}))
        with self.assertRaisesRegex(ValueError, "selected CAN controller"):
            can.resolve_domain({"split": 14, "filters": []},
                               [selected], {}, provider, None, {})

    def test_polling_cannot_author_options_which_the_c_owner_does_not_consume(self):
        self.assertIsNone(can.validate_selection(
            {"mode": "classic-poll"}, None, 4096))
        for option, value in (("bitrate", 500000), ("operation", "silent-loopback"),
                              ("event_capacity", 1), ("irq_priority", 5),
                              ("calls_os", False), ("fifo_order", False)):
            with self.subTest(option=option), self.assertRaisesRegex(ValueError, option):
                can.validate_selection({"mode": "classic-poll", option: value},
                                       None, 4096)

    def test_fixed_polling_fact_cannot_publish_irq_bindings(self):
        soc = {"controllers": {"BUS_A": {
            "kind": "can", "modes": ["classic-poll"], "irq": ["CAN_A"]}}}
        with self.assertRaisesRegex(ValueError, "polling.*IRQ"):
            can.validate_soc(soc, SimpleNamespace(CAN_INTEGRATION=None))

    def test_packet_memory_owners_conflict_without_irq_or_pin_overlap(self):
        resource = "memory:usb-can-pma"
        logical = (("can", "classic-poll", "can1-silent-loopback"),
                   ("usb", "device", "usb-fs-pa11-pa12"))
        for owners in (logical, tuple(reversed(logical))):
            with self.subTest(order=owners):
                claims, _, claim = resource_claims(SimpleNamespace())
                claim(resource, *owners[0])
                self.assertEqual(claims[resource]["owner"], owners[0][0])
                with self.assertRaisesRegex(ValueError,
                        f"Resource conflict {resource}: {owners[0][0]} .*"
                        f"versus {owners[1][0]}") as rejected:
                    claim(resource, *owners[1])
                details = rejected.exception.details
                self.assertEqual(details["code"], "resource_conflict")
                self.assertEqual(details["resource"], resource)
                self.assertEqual([row["owner"] for row in details["claims"]],
                                 [owner[0] for owner in owners])


class CanSingleAssembly(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        fixture = gate.ROOT / "tests/integration/assemblies/stm32f1_can"
        shutil.copytree(fixture / "board", self.work / "board")
        self.default = (fixture / "rb.toml").read_text(encoding="utf-8")
        self.assembly = self.work / "rb.toml"
        self.output = self.work / "generated"
        self.filters = (
            '\n[can_domain]\nsplit=14\nfilters=[\n'
            '{controller="loop",bank=0,id=291,mask=2047,format="standard",'
            'fifo=0,remote=false,match_remote=true,tag=901},\n'
            '{controller="loop",bank=7,id=292,mask=2047,format="standard",'
            'fifo=0,remote=false,match_remote=false,tag=903},\n'
            '{controller="loop",bank=13,id=536870911,mask=536870656,'
            'format="extended",fifo=1,remote=true,match_remote=true,tag=902},\n]\n'
        )

    def test_f103_can1_emits_single_owner_banks_and_both_fifo_routes(self):
        self.assembly.write_text(self.default + self.filters, encoding="utf-8")
        result = gate.resolve_ir(self.assembly)
        self.assertEqual(result.can_controllers, ("CAN1",))
        self.assertEqual(result.can_domain.split, 14)
        self.assertEqual(
            [(row.bank, row.controller_index, row.fifo, row.match_index, row.tag)
             for row in result.can_domain.filters],
            [(0, 0, 0, 0, 901), (7, 0, 0, 13, 903), (13, 0, 1, 0, 902)],
        )
        claims = {row.key for row in result.claims}
        self.assertLessEqual({"memory:usb-can-pma", "can:filter-domain",
                              "can:filter-bank:0", "can:filter-bank:7",
                              "can:filter-bank:13"}, claims)
        self.assertFalse(any(row.key.startswith("irq:") and row.owner == "loop"
                             for row in result.claims))

        gate.configure(self.assembly, self.output)
        binding = (self.output / "bindings.c").read_text(encoding="utf-8")
        self.assertIn(".bank = 13", binding)
        self.assertIn(".format = NX_CAN_EXTENDED", binding)
        self.assertIn(".tag = 902u", binding)
        self.assertIn(".fifo = 1", binding)
        self.assertIn("&nx_stm32f1_can_ops, &s_nx_port_loop", binding)
        self.assertIn("nx_stm32f1_can_prepare(&s_nx_port_loop, &s_nx_can_domain)",
                      binding)

    def test_bad_f103_filter_plan_withdraws_previous_bundle(self):
        self.assembly.write_text(self.default, encoding="utf-8")
        self.assertIsNone(gate.resolve_ir(self.assembly).can_domain)
        gate.configure(self.assembly, self.output)
        self.assertNotIn("s_nx_can_domain", (self.output / "bindings.c").read_text())
        for before, after, error in (
                ("bank=13", "bank=14", "CAN filter bank"),
                ("bank=13", "bank=7", "CAN filter bank"),
                ("split=14", "split=13", "CAN single-owner filter split"),
                ("fifo=1", "fifo=2", "CAN filter FIFO"),
                ("tag=902", "tag=901", "CAN filter tag"),
                ('controller="loop",bank=13', 'controller="can2",bank=13',
                 "CAN filter references an unselected controller")):
            with self.subTest(invalid=after):
                self.assembly.write_text(self.default + self.filters.replace(before, after),
                                         encoding="utf-8")
                with self.assertRaisesRegex(gate.ConfigurationError, error):
                    gate.configure(self.assembly, self.output)
                self.assertFalse(self.output.exists())


class CanExternalAssembly(unittest.TestCase):
    def test_only_explicit_external_topology_and_clock_can_enable_normal_mode(self):
        fixtures = gate.ROOT / "tests/integration/assemblies"
        normal = fixtures / "stm32f1_can_normal"
        source = (normal / "rb.toml").read_text(encoding="utf-8")
        expected = [
            (source.replace('sn65hvd230dr-3v3-rs-pc2', 'none'),
             "Board hardware requirement for can_transceiver"),
            (source.replace('hse8-mco-pll72', 'hsi8'),
             "requires clock profile hse8-mco-pll72"),
        ]
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            assembly = work / "assembly.toml"
            shutil.copytree(normal / "board", work / "board")
            for contents, diagnostic in expected:
                assembly.write_text(contents, encoding="utf-8")
                with self.subTest(diagnostic=diagnostic):
                    with self.assertRaisesRegex(gate.ConfigurationError, diagnostic):
                        gate.resolve_ir(assembly)
            assembly.write_text(source, encoding="utf-8")
            compiled = gate.resolve_ir(assembly).to_dict()
            resources = {item["key"] for item in compiled["resource_plan"]["claims"]}
            self.assertLessEqual(
                {"pin:PA11", "pin:PA12", "pin:PC2", "memory:usb-can-pma"}, resources)

            wrong_board = fixtures / "stm32f1_can/board/board.json"
            shutil.copyfile(wrong_board, work / "board/board.json")
            assembly.write_text(
                source.replace('[hardware]\ncan_transceiver = "sn65hvd230dr-3v3-rs-pc2"\n',
                               '').replace('hse8-mco-pll72', 'hsi8'),
                encoding="utf-8")
            with self.assertRaisesRegex(gate.ConfigurationError, "Unknown Board binding"):
                gate.resolve_ir(assembly)


class CanConnectivityAssembly(unittest.TestCase):
    def test_connectivity_keeps_unique_irqs_and_refuses_external_mode(self):
        fixture = gate.ROOT / "tests/integration/assemblies/stm32f1_can_connectivity"
        for name in ("f105vc", "f107vc"):
            with self.subTest(part=name):
                assembly = fixture / (name + ".toml")
                result = gate.resolve_ir(assembly).to_dict()
                self.assertEqual(result["can_controllers"], ["CAN1", "CAN2"])
                self.assertEqual(result["can_domain"]["split"], 14)
                filters = result["can_domain"]["filters"]
                self.assertEqual([(row["bank"], row["fifo"]) for row in filters],
                                 [(0, 0), (14, 1)])
                claims = {item["key"] for item in result["resource_plan"]["claims"]}
                self.assertIn("can:filter-domain", claims)
                self.assertNotIn("memory:usb-can-pma", claims)
                self.assertNotIn("pin:PA11", claims)

        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            shutil.copytree(fixture / "f105vc-board", work / "f105vc-board")
            assembly = work / "f105vc.toml"
            assembly.write_text(
                (fixture / "f105vc.toml").read_text(encoding="utf-8").replace(
                    'operation="silent-loopback"', 'operation="normal"'),
                encoding="utf-8")
            with self.assertRaisesRegex(gate.ConfigurationError,
                                        "outside the reviewed provider modes"):
                gate.resolve_ir(assembly)
