"""Exact MB784 hardware options share one MAC and preserve PLL2 rates."""
from pathlib import Path
import unittest

from tools.configure.configure import resolve_ir


ROOT = Path(__file__).resolve().parents[5]
FIXTURE = ROOT / "tests/integration/assemblies/stm32f1_eth_mii"


class F107RmiiMcoTests(unittest.TestCase):
    def test_board_owns_pa8_without_replacing_the_base_pll_or_mac(self):
        external = resolve_ir(FIXTURE / "f107vc-rmii.toml", ROOT)
        mco = resolve_ir(FIXTURE / "f107vc-rmii-mco.toml", ROOT)
        self.assertEqual(external.clock_profile, mco.clock_profile)
        self.assertEqual((mco.clock["core_hz"], mco.clock["pll48_hz"]),
                         (72000000, 48000000))
        self.assertEqual(external.controllers[0].route, mco.controllers[0].route)
        self.assertEqual(mco.controllers[0].mode, "raw-rmii")
        selected, = mco.hardware.selected
        self.assertEqual((selected.option, selected.value),
                         ("phy_wiring", "mb784-rmii-mco"))
        pin, = (claim for claim in mco.claims if claim.key == "pin:PA8")
        self.assertEqual((pin.mode, pin.owner), ("reserved", "rmii-mco"))
