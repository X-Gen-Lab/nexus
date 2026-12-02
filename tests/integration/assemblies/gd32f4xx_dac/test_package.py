"""Direct DAC assembly authority, channel/pad ownership and exact variants."""
from pathlib import Path
import json
import tempfile
import unittest

from tools.configure import configure


FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[3]


class DirectDacPackageTests(unittest.TestCase):
    def resolve(self, *, part=None, route=None, channels=None, changes=(), reserved=()):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        if part:
            board["soc"] = part
        if route:
            board["bindings"][0]["route"] = route
        board["reserved_resources"] += list(reserved)
        source = (FIXTURE / "assembly.toml").read_text()
        if channels:
            source = source.replace("channels=[1,2]", "channels=" + json.dumps(channels))
            source = source.replace("idle_codes=[0,0]", "idle_codes=" + json.dumps([0] * len(channels)))
        for original, changed in changes:
            source = source.replace(original, changed)
        with tempfile.TemporaryDirectory(prefix="gd32-direct-dac-") as area:
            root = Path(area)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "assembly.toml"
            assembly.write_text(source)
            return configure.resolve_ir(assembly, ROOT)

    def test_direct_dual_output_holds_both_authorized_pads(self):
        selected = self.resolve()
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in selected.controllers], [("dac", "DAC0", "direct")])
        pins = {claim.key for claim in selected.claims if claim.owner == "analog"}
        self.assertEqual(pins, {"pin:PA4", "pin:PA5", "controller:DAC0"})
        self.assertFalse(selected.physical_qualified)

    def test_all_seventy_nine_exact_variants_admit_the_reviewed_direct_profile(self):
        soc = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())
        self.assertEqual(len(soc["variants"]), 79)
        for part in soc["variants"]:
            with self.subTest(part=part):
                selected = self.resolve(part=part)
                self.assertEqual(selected.part, part)
                self.assertEqual(selected.controllers[0].options.channels, (1, 2))
                self.assertFalse(selected.physical_qualified)

    def test_single_pad_authority_never_grants_the_other_output(self):
        for channel, pad in [(1, "PA4"), (2, "PA5")]:
            with self.subTest(channel=channel):
                selected = self.resolve(route="dac-" + pad.lower(), channels=[channel])
                pins = {claim.key for claim in selected.claims if claim.owner == "analog"}
                self.assertEqual(pins, {"pin:" + pad, "controller:DAC0"})
                with self.assertRaises(ValueError):
                    self.resolve(route="dac-" + pad.lower(), channels=[1, 2])

    def test_other_pad_reservation_is_not_a_single_channel_conflict(self):
        self.resolve(route="dac-pa4", channels=[1], reserved=["PA5"])
        self.resolve(route="dac-pa5", channels=[2], reserved=["PA4"])

    def test_selected_pads_and_controller_cannot_be_double_owned(self):
        for resource in ["PA4", "PA5", "controller:DAC0"]:
            with self.subTest(resource=resource), self.assertRaises(ValueError):
                self.resolve(reserved=[resource])

    def test_wave_trigger_and_dma_modes_do_not_fall_back_to_cpu_direct(self):
        for mode in ["triggered", "noise", "triangle", "trigger-dma", "trigger-dma-circular"]:
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                self.resolve(changes=[('mode="direct"', 'mode="' + mode + '"')])
        with self.assertRaises(ValueError):
            self.resolve(changes=[('trigger="none"', 'trigger="software"')])

    def test_raw_formats_channels_and_idle_codes_are_validated(self):
        for original, changed in [('format="u12-right"', 'format="u14"'),
                                  ('idle_codes=[0,0]', 'idle_codes=[0,4096]'),
                                  ('channels=[1,2]', 'channels=[1,1]')]:
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                self.resolve(changes=[(original, changed)])
        with self.assertRaises(ValueError):
            self.resolve(changes=[('format="u12-right"', 'format="u8"'),
                                  ('idle_codes=[0,0]', 'idle_codes=[0,256]')])

    def test_other_family_and_unknown_ordering_code_remain_rejected(self):
        for part in ["GD32F403ZGT6", "GD32F470ZGT5"]:
            with self.subTest(part=part), self.assertRaises(ValueError):
                self.resolve(part=part)


if __name__ == "__main__":
    unittest.main()
