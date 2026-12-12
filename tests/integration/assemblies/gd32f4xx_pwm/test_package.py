"""Verify fixed-base TIMER2_CH0 selection and independent time domain."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[3]


def inputs(part, destination):
    destination.mkdir(parents=True, exist_ok=True)
    directory = destination / "board"
    directory.mkdir(exist_ok=True)
    board = json.loads((FIXTURE / "board/board.json").read_text())
    board.update(soc=part, id="silicon-pwm-only")
    (directory / "board.json").write_text(json.dumps(board))
    assembly = destination / "assembly.toml"
    assembly.write_text((FIXTURE / "assembly.toml").read_text())
    return assembly


class GdFixedPwm(unittest.TestCase):
    def test_each_exact_part_selects_counter_and_gpio_alternate(self):
        variants = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]
        self.assertEqual(len(variants), 79)
        with tempfile.TemporaryDirectory() as area:
            for part in variants:
                with self.subTest(part=part):
                    r = configure.resolve_ir(inputs(part, Path(area)))
                    pwm, = r.controllers
                    self.assertEqual((pwm.kind, pwm.controller, pwm.mode),
                                     ("pwm", "TIMER2", "fixed-pwm"))
                    self.assertEqual([(p["pin"], p["af"], p["function"]) for p in pwm.pins],
                                     [("PA6", 2, "ch0")])
                    self.assertEqual(pwm.integration.clock_hz, 16000000)
                    claimed = {claim.key for claim in r.claims}
                    self.assertLessEqual({"controller:TIMER1", "controller:TIMER2", "pin:PA6"}, claimed)
                    self.assertNotIn("controller:TIMER4", claimed)
                    self.assertFalse(r.physical_qualified)

    def test_invalid_period_duty_tick_or_reserved_timer_refuse(self):
        with tempfile.TemporaryDirectory() as area:
            assembly = inputs("GD32F470ZGT6", Path(area))
            source = assembly.read_text()
            for old, new in [('period_ticks=1000', 'period_ticks=65536'),
                             ('period_ticks=1000', 'period_ticks=1'),
                             ('duty_ticks=250', 'duty_ticks=1001'),
                             ('tick_hz=1000000', 'tick_hz=400000')]:
                with self.subTest(case=new):
                    assembly.write_text(source.replace(old, new))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)
            assembly.write_text(source)
            board = Path(area) / "board/board.json"
            data = json.loads(board.read_text())
            data["reserved_resources"].append("TIMER2")
            board.write_text(json.dumps(data))
            with self.assertRaises(ValueError):
                configure.resolve_ir(assembly)

    def test_watchdog_has_a_disjoint_timer_and_spi0_cannot_drive_pa6(self):
        with tempfile.TemporaryDirectory() as area:
            assembly = inputs("GD32F470ZGT6", Path(area))
            board = Path(area) / "board/board.json"
            value = json.loads(board.read_text())
            value["bindings"].append({"id": "watch", "controller": "FWDGT",
                                      "route": "fwdgt-irc32k"})
            board.write_text(json.dumps(value))
            assembly.write_text(assembly.read_text() +
                                '\n[watchdog.guard]\nbinding="watch"\nmode="independent"\n')
            selection = configure.resolve_ir(assembly)
            self.assertEqual({(c.key, c.owner) for c in selection.claims
                              if c.key in {"controller:TIMER1", "controller:TIMER2",
                                           "controller:TIMER4"}},
                             {("controller:TIMER1", "soc-timebase"), ("controller:TIMER2", "pulse"),
                              ("controller:TIMER4", "guard")})
            spi_board = ROOT / "tests/integration/assemblies/gd32f4xx_startup/board/board.json"
            value["bindings"].extend(b for b in json.loads(spi_board.read_text())["bindings"]
                                     if b["id"] in {"spi0", "spi0-cs"})
            board.write_text(json.dumps(value))
            spi = (spi_board.parents[1] / "spi-only.toml").read_text()
            assembly.write_text(assembly.read_text()+"\n"+spi[spi.index('[spi.bus]'):])
            with self.assertRaisesRegex(ValueError, "PA6"):
                configure.resolve_ir(assembly)
