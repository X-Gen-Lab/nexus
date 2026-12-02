"""Exact MMC4.2 route uses the same SDIO host and a distinct protocol face."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

FIXTURE = Path(__file__).resolve().parent


class F470Mmc(unittest.TestCase):
    def test_exact_profile_uses_existing_host_without_dma(self):
        result = configure.resolve_ir(FIXTURE / "assembly.toml")
        item, = result.controllers
        self.assertFalse(result.physical_qualified)
        self.assertEqual(result.part, "GD32F470ZGT6")
        self.assertEqual((item.kind, item.controller, item.mode),
                         ("block", "SDIO", "sdio-mmc-poll"))
        self.assertEqual((item.options.protocol, item.options.bus_width,
                          item.options.max_blocks, item.options.speed),
                         ("mmc", 1, 1, "default"))
        source = bindings.emit(result)[1]
        self.assertIn("nx_gd32_sdio_mmc_ops", source)
        self.assertIn("nx_gd32_sdio_prepare", source)
        self.assertNotIn("nx_gd32_sdio_dma", source)
        self.assertNotIn("SDIO_IRQHandler", source)

    def test_rejects_implicit_or_wrong_protocol_and_out_of_profile_options(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        assembly = (FIXTURE / "assembly.toml").read_text()
        changes = (
            ("protocol=\"mmc\"\n", ""),
            ("protocol=\"mmc\"", "protocol=\"sd-memory\""),
            ("protocol=\"mmc\"", "protocol=\"sdio\""),
            ("bus_width=1", "bus_width=4"),
            ("max_blocks=1", "max_blocks=2"),
            ("speed=\"default\"", "speed=\"high-speed\""),
        )
        for old, new in changes:
            with self.subTest(change=new):
                self.reject(assembly.replace(old, new), board)
        self.reject(assembly, board | {"soc": "GD32F470ZET6"})

    def test_existing_sd_or_function_mode_cannot_impersonate_mmc(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board["bindings"][0]["route"] = "sdio-pc8-pc12-pd2"
        text = (FIXTURE / "assembly.toml").read_text()
        for mode in ("sdio-poll", "sdio-cmd52-poll", "sdio-rx-dma-poll"):
            with self.subTest(mode=mode):
                self.reject(text.replace("sdio-mmc-poll", mode), board)

    def reject(self, text, board):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            path = root / "assembly.toml"
            path.write_text(text)
            with self.assertRaises(configure.ConfigurationError):
                configure.resolve_ir(path)
