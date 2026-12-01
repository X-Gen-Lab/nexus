"""Limit Connectivity Flash assembly to the reviewed programming profile."""
import json
from pathlib import Path
import tempfile
import tomllib
import unittest

from tools.configure import configure
from tools.configure.generation import bindings


FIXTURES = configure.ROOT / "tests/integration/assemblies/stm32f1_flash"


class ConnectivityFlashConfiguration(unittest.TestCase):
    def resolve(self, part, mode, *, supply_mv=3300, maintenance=False):
        source = (FIXTURES / f"{part}.toml").read_text(encoding="utf-8")
        package = tomllib.loads(source)["board_package"]
        board = json.loads(
            (FIXTURES / package / "board.json").read_text(encoding="utf-8"))
        flash, = (spec for spec in board["bindings"] if spec["id"] == "flash0")
        if supply_mv is None:
            flash.pop("supply_mv", None)
        else:
            flash["supply_mv"] = supply_mv
        config = source.replace(f'board_package = "{package}"',
                                'board_package = "."')
        config = config.replace('mode = "read-only"', f'mode = "{mode}"')
        if maintenance:
            config += "\nmaintenance = true\n"
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            (work / "board.json").write_text(json.dumps(board), encoding="utf-8")
            assembly = work / "flash.toml"
            assembly.write_text(config, encoding="utf-8")
            return configure.resolve_ir(assembly)

    def test_program_mode_keeps_physical_geometry_and_explicit_supply(self):
        for part in ("f105vc", "f107vc"):
            with self.subTest(part=part):
                result = self.resolve(part, "program-halfword")
                flash, = result.controllers
                self.assertEqual((flash.kind, flash.controller, flash.mode),
                                 ("flash", "FLASH", "program-halfword"))
                self.assertEqual(flash.route_supply_mv, 3300)
                self.assertFalse(flash.options.maintenance)
                self.assertFalse(result.physical_qualified)
                source = bindings.emit(result)[1]
                self.assertIn(".erase_bytes = 2048u", source)
                self.assertIn(".program_unit = 2", source)
                self.assertIn("&nx_stm32f1_flash_ops", source)
                self.assertIn("nx_stm32f1_flash_prepare(", source)
                self.assertNotIn("nx_stm32f1_flash_maintenance_ops", source)
                original = configure.resolve_ir(FIXTURES / f"{part}.toml")
                self.assertIn("&nx_stm32f1_flash_read_only_ops",
                              bindings.emit(original)[1])

    def test_program_mode_rejects_unreviewed_operations_and_supply(self):
        for part in ("f105vc", "f107vc"):
            for options, message in (
                    ({"mode": "poll-halfword"}, "poll-halfword"),
                    ({"mode": "program-halfword", "maintenance": True},
                     "maintenance"),
                    ({"mode": "program-halfword", "supply_mv": None},
                     "Board route supply"),
                    ({"mode": "program-halfword", "supply_mv": 1999},
                     "Board route supply")):
                with self.subTest(part=part, options=options):
                    with self.assertRaisesRegex(ValueError, message):
                        self.resolve(part, **options)
