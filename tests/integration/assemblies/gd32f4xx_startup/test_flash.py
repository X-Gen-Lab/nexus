"""Main-array selection and sector geometry for each retained density."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings, factory

ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / "boards/gd32f470_liangshan"


def inputs(part, destination):
    """Use a software-only assembly with the internal FMC as its sole device."""
    destination.mkdir(parents=True, exist_ok=True)
    board_dir = destination / "board"
    board_dir.mkdir(exist_ok=True)
    board = {
        "schema_version": 1, "id": "flash-software-reference",
        "soc": part, "soc_family": "gd32f4xx",
        "source_revision": "GD32F4xx User Manual Rev3.5, Chapter 2",
        "physical_pcb_revision": None,
        "clocks": {},
        "bindings": [{"id": "physical_flash", "controller": "FMC", "route": "fmc-read"}],
        "reserved_resources": [], "backend_support": ["baremetal"],
        "unknowns": ["Physical execution not assessed"], "provenance": [],
    }
    (board_dir / "board.json").write_text(json.dumps(board))
    assembly = destination / "assembly.toml"
    source = (BOARD / "assemblies/flash-read.toml").read_text()
    assembly.write_text(source.replace('board = "gd32f470_liangshan"', 'board_package = "board"'))
    return assembly


class GdF4FlashSelection(unittest.TestCase):
    def test_exact_density_uses_the_reviewed_sector_sequence(self):
        with tempfile.TemporaryDirectory() as area:
            for code, mib_eighths in (("E", 4), ("G", 8), ("I", 16), ("K", 24)):
                with self.subTest(code=code):
                    result = configure.resolve_ir(inputs(f"GD32F450Z{code}T6", Path(area)))
                    face, = result.controllers
                    self.assertEqual((face.controller, face.kind, face.mode), ("FMC", "flash", "read-only"))
                    bank = [16384] * 4 + [65536] + [131072] * (3 if code == "E" else 7)
                    sectors = bank + (bank if code in ("I", "K") else []) + ([262144] * 4 if code == "K" else [])
                    self.assertEqual(result.flash["size"], mib_eighths * 131072)
                    self.assertEqual([s["erase_bytes"] for s in result.flash["erase_spans"]
                                      for _ in range(s["count"])], sectors)

    def test_page_erase_series_keep_their_4kib_minimum_unit(self):
        with tempfile.TemporaryDirectory() as area:
            for series in ("425", "427", "470"):
                with self.subTest(series=series):
                    result = configure.resolve_ir(inputs(f"GD32F{series}ZGT6", Path(area)))
                    self.assertEqual([(s["erase_bytes"], s["count"]) for s in result.flash["erase_spans"]],
                                     [(4096, 256)])

    def test_explicit_inspection_shares_owner_and_ordinary_flash_omits_it(self):
        with tempfile.TemporaryDirectory() as area:
            for series in ("405", "407", "425", "427", "450", "470"):
                with self.subTest(series=series):
                    app = inputs(f"GD32F{series}ZGT6", Path(area))
                    basic = configure.resolve_ir(app)
                    self.assertNotIn("nx_gd_fmc_inspect_ops", bindings.emit(basic)[1])
                    with app.open("a") as stream:
                        stream.write("maintenance = true\n")
                    inspect = configure.resolve_ir(app)
                    self.assertIn("nx_gd_fmc_inspect_ops", bindings.emit(inspect)[1])
                    self.assertIn("return &s_nx_flash_maintenance_physical", factory.emit(inspect)[1])
