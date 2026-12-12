"""Configure the exact GD32F470 data-area Flash profile."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class F470FlashSelection(unittest.TestCase):
    def test_fmc_owner_has_one_exact_physical_geometry_and_write_face(self):
        selected = configure.resolve_ir(ASSEMBLY)
        face, = selected.controllers
        self.assertEqual((face.controller, face.kind, face.mode),
                         ("FMC", "flash", "poll-word"))
        self.assertEqual(selected.physical_part.flash["size"], 1048576)
        self.assertEqual(selected.image_size, 786432)
        self.assertEqual(face.route_supply_mv, 3300)
        generated = bindings.emit(selected)[1]
        self.assertIn("nx_gd_fmc_data_ops", generated)
        self.assertNotIn("nx_gd_fmc_inspect_ops", generated)

    def test_non_reference_part_voltage_clock_and_maintenance_reject(self):
        board = json.loads((ASSEMBLY.parent / "board/board.json").read_bytes())
        source = ASSEMBLY.read_text().replace('board_package = "board"',
                                              'board_package = "."')
        for change, value in (("part", "GD32F470ZIT6"), ("voltage", 2400),
                              ("clock", "unknown"), ("maintenance", True)):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as path:
                directory = Path(path)
                facts = json.loads(json.dumps(board))
                text = source
                if change == "part":
                    facts["soc"] = value
                elif change == "voltage":
                    facts["bindings"][0]["supply_mv"] = value
                elif change == "clock":
                    text = text.replace('clock = "irc16"', f'clock = "{value}"')
                else:
                    text = text.replace("maintenance = false", "maintenance = true")
                (directory / "board.json").write_text(json.dumps(facts))
                assembly = directory / "assembly.toml"
                assembly.write_text(text)
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)


if __name__ == "__main__":
    unittest.main()
