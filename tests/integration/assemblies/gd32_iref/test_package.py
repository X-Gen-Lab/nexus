"""External current-reference access follows the exact vendor pin tables."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class GdCurrentReference(unittest.TestCase):
    def select(self, part, mode="microamp-step", reserved=None):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board["soc"] = part
        if part.startswith("GD32F403"):
            board["soc_family"] = "gd32f403"
        board["reserved_resources"] += reserved or []
        with tempfile.TemporaryDirectory() as area:
            root = Path(area)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            path = root / "low.toml"
            source = (FIXTURE / "low.toml").read_text().replace("microamp-step", mode)
            if part.startswith("GD32F403"):
                source = source.replace("irc16", "irc8")
            path.write_text(source)
            return configure.resolve_ir(path)

    def test_exact_source_and_sink_range_routes(self):
        for name in ("low", "high"):
            resolved = configure.resolve_ir(FIXTURE / (name + ".toml"))
            self.assertFalse(resolved.physical_qualified)
            self.assertEqual(resolved.controllers[0].controller, "IREF")

    def test_all_qualified_family_orderings_offer_the_reviewed_pb0_route(self):
        root = FIXTURE.parents[3]
        parts = json.loads((root / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]
        self.assertEqual(len(parts), 79)
        for index, part in enumerate(parts):
            mode = ("microamp-step", "eight-microamp-step")[index % 2]
            with self.subTest(part=part, mode=mode):
                resolved = self.select(part, mode)
                self.assertEqual(resolved.part, part)
                self.assertEqual(resolved.controllers[0].mode, mode)
                self.assertFalse(resolved.physical_qualified)

    def test_pin_and_absent_f403_and_mode_reject(self):
        for part, mode, reserved in (("GD32F403ZET6", "microamp-step", []),
                                     ("GD32F407ZGT6", "microamp-step", ["PB0"]),
                                     ("GD32F407ZGT6", "nanocurrent", [])):
            with self.subTest(part=part, mode=mode, reserved=reserved):
                with self.assertRaises(ValueError):
                    self.select(part, mode, reserved)
