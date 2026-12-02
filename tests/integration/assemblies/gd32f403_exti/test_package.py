"""Verify AFIO interrupt admission against each exact GD32F403 package."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, experience
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FACTS = json.loads((ROOT / "soc/gd32/gd32f403/facts/soc.json").read_text())["variants"]


class ExtiAssembly(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.area = Path(area.name)

    def select(self, part, signals):
        board = json.loads((HERE / "board/board.json").read_text())
        board["soc"] = part
        board["bindings"] = [{"id": name, "controller": "EXTI" + pin[2:],
                              "route": "exti-" + pin.lower()} for name, pin, _ in signals]
        (self.area / "board.json").write_text(json.dumps(board))
        text = (HERE / "assembly.toml").read_text().split("[exti.", 1)[0]
        text = text.replace('board_package = "board"', 'board_package = "."')
        for name, _, priority in signals:
            text += (f'\n[exti.{name}]\nbinding="{name}"\nmode="edge-event"\nedge="both"\n'
                     f'pull="up"\nevent_capacity=3\nirq.priority={priority}\n')
        path = self.area / "assembly.toml"
        path.write_text(text)
        return configure.resolve_ir(path)

    def test_all_25_packages_route_each_reviewed_input_and_share_vector_23(self):
        self.assertEqual(len(FACTS), 25)
        excluded = set("PA13 PA14 PA15 PB2 PB3 PB4 PC13 PC14 PC15".split())
        for part, row in FACTS.items():
            with self.subTest(part=part):
                ir = self.select(part, [("first", "PB6", 5), ("second", "PA9", 5)])
                sources = {key[5:] for key in ir.routes if key.startswith("exti-")}
                expected = {pin.lower() for pin in row["pins"] if pin not in excluded}
                self.assertEqual(sources, expected)
                self.assertEqual(sources, {key[4:] for key in ir.routes if key.startswith("pad-")})
                for source in sources:
                    route = ir.routes["exti-" + source]
                    self.assertEqual(route["controller"], "EXTI" + source[2:])
                    self.assertEqual(route["variants"], (part,))
                emitted = bindings.emit(ir)[1]
                self.assertEqual(emitted.count("void EXTI5_9_IRQHandler(void) {"), 1)
                self.assertIn("2u, 576u", emitted)
                self.assertFalse(ir.physical_qualified)

    def test_swj_backup_boot_and_package_oscillator_pads_stay_reserved(self):
        for part, pin in (("GD32F403ZET6", "PB2"), ("GD32F403ZET6", "PA14"),
                          ("GD32F403ZET6", "PC14"), ("GD32F403RCT6", "PD0"),
                          ("GD32F403CCT6", "PD1"), ("GD32F403CET6", "PC9")):
            with self.subTest(part=part, pin=pin), self.assertRaisesRegex(ValueError, "exact-part route"):
                self.select(part, [("line", pin, 4)])

    def test_different_banks_on_the_same_line_and_different_group_priorities_conflict(self):
        for pins in ((("a", "PB6", 4), ("b", "PA6", 4)),
                     (("a", "PB6", 4), ("b", "PC9", 5))):
            with self.subTest(pins=pins), self.assertRaises(ValueError):
                bindings.emit(self.select("GD32F403ZET6", pins))

    def test_individual_and_upper_vectors_agree_with_the_package_preview(self):
        result = self.select("GD32F403ZET6", [("low", "PC0", 3), ("high", "PC12", 5)])
        source = bindings.emit(result)[1]
        for handler in ("EXTI0_IRQHandler", "EXTI10_15_IRQHandler"):
            self.assertEqual(source.count("void " + handler + "(void) {"), 1)
        preview = experience.board_catalogue(configure, ROOT, board_package=HERE / "board")
        self.assertEqual(preview["routes"]["exti-pb6"]["controller"], "EXTI6")
