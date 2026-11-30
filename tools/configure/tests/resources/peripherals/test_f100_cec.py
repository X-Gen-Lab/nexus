"""The exact F100 CEC assembly owns the route, IRQ, and public port."""
import json
from pathlib import Path
import re
import tempfile
import unittest

from tools.configure import configure


FIXTURE = configure.ROOT / "tests/integration/assemblies/stm32f1_cec/f100rb-cec.toml"


class F100CecConfigurationTests(unittest.TestCase):
    def test_factory_connects_one_static_cec_owner_to_the_platform(self):
        result = configure.resolve_ir(FIXTURE)
        owner, = result.controllers
        self.assertEqual((owner.kind, owner.controller, owner.mode),
                         ("cec", "CEC", "irq-frames"))
        self.assertEqual([pin["pin"] for pin in owner.pins], ["PB8"])
        self.assertEqual(owner.options.logical_address, 4)
        self.assertEqual(owner.options.irq.priority, 5)
        self.assertFalse(owner.options.irq.calls_os)
        self.assertEqual(tuple(row.handler for row in owner.integration.vector_bindings),
                         ("CEC_IRQHandler",))
        self.assertLessEqual({"pin:PB8", "controller:CEC", "irq:CEC",
                              "register:AFIO_MAPR2/CEC_REMAP"},
                             {claim.key for claim in result.claims})
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "bundle"
            configure.configure(FIXTURE, output)
            public = (output / "nexus_factory_strong.h").read_text()
            source = (output / "bindings.c").read_text()
            self.assertIn("nx_factory_cec_ref", public)
            self.assertIn("NX_CEC_REF_HDMI", public)
            self.assertIn("nx_stm32f1_cec_ops", source)
            self.assertEqual(len(re.findall(r"void CEC_IRQHandler\(void\)\s*\{",
                                            source)), 1)
            self.assertRegex(source, r"nx_stm32f1_cec_\w*(?:close|stop)\w*\(")

    def test_address_and_resource_owner_rejections_are_explicit(self):
        source = FIXTURE.read_text().replace(
            'board_package = "board"',
            'board_package = ' + json.dumps(str(FIXTURE.parent / "board")))
        candidates = {
            "broadcast address": source.replace("logical_address = 4",
                                                 "logical_address = 15"),
            "OS callback IRQ": source.replace("calls_os = false", "calls_os = true"),
            "duplicate CEC owner": source + source[source.index("\n[cec.hdmi]"):].replace(
                "[cec.hdmi]", "[cec.second]"),
        }
        with tempfile.TemporaryDirectory() as directory:
            assembly = Path(directory) / "cec.toml"
            for name, candidate in candidates.items():
                with self.subTest(name=name):
                    assembly.write_text(candidate)
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)


if __name__ == "__main__":
    unittest.main()
