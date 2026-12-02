"""Bind physical interrupt lines and generated dispatch groups for exact GD32 parts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, experience
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FACTS = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]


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

    def test_individual_and_shared_vectors_across_the_six_profiles(self):
        for device in sorted({row["device"] for row in FACTS.values()}):
            part = next(name for name, row in FACTS.items() if row["device"] == device)
            with self.subTest(part=part):
                result = self.select(part, [("low", "PC0", 3), ("a", "PB6", 5),
                                            ("b", "PC9", 5), ("high", "PC12", 6)])
                source = bindings.emit(result)[1]
                for fn in ("EXTI0_IRQHandler", "EXTI5_9_IRQHandler", "EXTI10_15_IRQHandler"):
                    self.assertEqual(source.count("void " + fn + "(void) {"), 1)
                self.assertIn("2u, 576u", source)
                self.assertIn("1u, 4096u", source)
                self.assertEqual({s.options.pull for s in result.controllers}, {"up"})

    def test_different_priorities_and_same_line_different_banks_cannot_share(self):
        for pins in ((("a", "PB6", 4), ("b", "PC9", 5)),
                     (("a", "PB6", 4), ("b", "PC6", 4))):
            with self.subTest(pins=pins), self.assertRaises(ValueError):
                result = self.select("GD32F470ZGT6", pins)
                bindings.emit(result)

    def test_same_package_exclusions_apply_to_interrupt_routes(self):
        for part, pin in (("GD32F407VGH6", "PD8"), ("GD32F470ZGT6", "PA14"),
                          ("GD32F470ZGT6", "PC14"), ("GD32F427ZKT6", "PB13")):
            with self.subTest(pin=pin), self.assertRaisesRegex(ValueError, "exact-part route"):
                self.select(part, [("line", pin, 3)])

    def test_every_order_code_has_exactly_the_reviewed_interrupt_pad_set(self):
        for part in FACTS:
            with self.subTest(part=part):
                ir = self.select(part, [("line", "PC0", 3)])
                pads = {key.removeprefix("pad-") for key in ir.routes if key.startswith("pad-")}
                sources = {key.removeprefix("exti-") for key in ir.routes if key.startswith("exti-")}
                self.assertEqual(sources, pads)
                for source in sources:
                    route = ir.routes["exti-" + source]
                    self.assertEqual(route["controller"], "EXTI" + source[2:])
                    self.assertEqual(route["variants"], (part,))

    def test_preview_and_real_assembly_bind_the_same_gpio_pads(self):
        result = configure.resolve_ir(HERE / "assembly.toml")
        preview = experience.board_catalogue(configure, ROOT, board_package=HERE / "board")
        self.assertEqual(preview["routes"]["exti-pb6"]["controller"], "EXTI6")
        self.assertEqual([s.controller for s in result.controllers], ["EXTI6", "EXTI9"])
