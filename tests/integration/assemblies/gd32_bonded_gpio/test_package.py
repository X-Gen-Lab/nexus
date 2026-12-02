"""Resolve ordinary GPIO against each exact package and the declared bank."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, experience

ROOT = Path(__file__).resolve().parents[4]
FAMILY = ROOT / "soc/gd32/gd32f4xx"
FACTS = json.loads((FAMILY / "facts/soc.json").read_text())["variants"]


def inputs(directory, part, pin, mode, *, reserved=()):
    board = {"schema_version": 1, "id": "bonded-gpio", "soc": part,
             "soc_family": "gd32f4xx", "source_revision": "datasheet-package",
             "physical_pcb_revision": None, "clocks": {},
             "bindings": [{"id": "selected", "controller": "GPIO" + pin[1],
                           "route": "pad-" + pin.lower()}],
             "reserved_resources": list(reserved), "unknowns": [], "provenance": []}
    (directory / "board.json").write_text(json.dumps(board))
    app = directory / "app.toml"
    app.write_text('schema=2\nboard_package="."\nbackend="baremetal"\nclock="irc16"\n'
                   'optimization="Os"\n[memory]\nmain_stack_bytes=2048\nlibc_heap_bytes=0\n'
                   'flash_load_limit_bytes=65536\nstatic_ram_limit_bytes=16384\n'
                   f'[gpio.selected]\nbinding="selected"\nmode="{mode}"\n')
    return app


class BondedPads(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.area = Path(area.name)

    def test_six_series_use_declared_pin_and_direction(self):
        for device in sorted({row["device"] for row in FACTS.values()}):
            part = next(k for k, row in FACTS.items() if row["device"] == device)
            for pin, mode in (("PC0", "input"), ("PE15", "output")):
                with self.subTest(part=part, pin=pin):
                    ir = configure.resolve_ir(inputs(self.area, part, pin, mode))
                    selected, = ir.controllers
                    self.assertEqual(selected.options.mask, 1 << int(pin[2:]))
                    self.assertEqual(selected.controller, "GPIO" + pin[1])
                    self.assertEqual(selected.mode, mode)

    def test_preview_agrees_with_authoring_and_preserves_the_legacy_routes(self):
        app = inputs(self.area, "GD32F470ZGT6", "PG7", "output")
        ir = configure.resolve_ir(app)
        preview = experience.board_catalogue(configure, ROOT, board_package=self.area)
        self.assertEqual(preview["routes"]["pad-pg7"]["pins"][0]["pin"], "PG7")
        self.assertIn("gpio-pd7", ir.routes)
        self.assertIn("gpio-pa4", ir.routes)

    def test_all_79_exact_package_catalogues(self):
        for part, facts in FACTS.items():
            with self.subTest(part=part):
                ir = configure.resolve_ir(inputs(self.area, part, "PC0", "input"))
                excluded = {"PA13", "PA14", "PA15", "PB2", "PB3", "PB4", "PH0",
                            "PH1", "PC13", "PC14", "PC15", "PI8"}
                if facts["device"] in {"gd32f425", "gd32f427", "gd32f470"}:
                    excluded |= {"PA9", "PB13"}
                expected = {"pad-" + pin.lower() for pin in facts["pins"] if pin not in excluded}
                actual = {name for name in ir.routes if name.startswith("pad-")}
                self.assertEqual(actual, expected)
                self.assertTrue(all(set(ir.routes[name]["modes"]) == {"input", "output"}
                                    for name in actual))

    def test_separate_pads_on_one_bank_have_independent_claims(self):
        app = inputs(self.area, "GD32F470ZGT6", "PC0", "input")
        path = self.area / "board.json"
        board = json.loads(path.read_text())
        board["bindings"].append({"id": "second", "controller": "GPIOC", "route": "pad-pc1"})
        path.write_text(json.dumps(board))
        app.write_text(app.read_text() + '\n[gpio.second]\nbinding="second"\nmode="output"\n')
        ir = configure.resolve_ir(app)
        self.assertEqual({c.key for c in ir.claims if c.key.startswith("pin:")}, {"pin:PC0", "pin:PC1"})

    def test_bga100_unbonded_pd8_and_board_ownership_are_rejected(self):
        for part, pin, reserved in (("GD32F407VGH6", "PD8", ()),
                                    ("GD32F470ZGT6", "PC0", ("PC0",))):
            with self.subTest(part=part, pin=pin), self.assertRaises(ValueError):
                configure.resolve_ir(inputs(self.area, part, pin, "input", reserved=reserved))

    def test_legacy_vbus_debug_strap_crystals_and_power_switch_pads(self):
        for pin in ("PA9", "PB13", "PA13", "PA14", "PA15", "PB2", "PB3", "PB4",
                    "PH0", "PH1", "PC13", "PC14", "PC15", "PI8"):
            with self.subTest(pin=pin), self.assertRaisesRegex(ValueError, "exact-part route"):
                configure.resolve_ir(inputs(self.area, "GD32F470IGH6", pin, "output"))
