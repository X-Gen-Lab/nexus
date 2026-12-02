"""Fixed 168 MHz GD32F407 software slice and its declared topology."""
from pathlib import Path
import unittest

from tools.configure import configure

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class Gd32F407RunClock(unittest.TestCase):
    def test_exact_oscillator_pll_bus_and_timebase(self):
        resolved = configure.resolve_ir(ASSEMBLY)
        self.assertEqual(resolved.part, "GD32F407ZGT6")
        self.assertFalse(resolved.controllers)
        clock = resolved.clock
        self.assertEqual(resolved.image_size, 524288)
        self.assertEqual((clock["core_hz"], clock["apb1_hz"], clock["apb2_hz"]),
                         (168_000_000, 42_000_000, 84_000_000))
        self.assertEqual((clock["apb1_timer_hz"], clock["apb2_timer_hz"],
                          clock["pll48_hz"]), (84_000_000, 168_000_000, 48_000_000))


if __name__ == "__main__":
    unittest.main()
