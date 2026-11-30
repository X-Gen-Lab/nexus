"""Fixed direct SYSCLK and route-fixed pads for portable finite I2S."""
import unittest

from tools.configure.pinmux import FixedRoutePinMuxPolicy
from tools.configure.policies.capture_audio import CaptureAudioPolicy


class FixedSystemClockI2sTests(unittest.TestCase):
    def setUp(self):
        self.policy = CaptureAudioPolicy.from_validated({
            "mechanism": "i2s-system-clock-v1",
            "controllers": ["I2S2"],
            "source": "hsi",
            "nominal_hz": 8000000,
            "sample_rate_hz": [8000, 96000],
            "prescaler": [4, 511],
            "format": {"standard": "philips", "sample_bits": 16,
                       "slot_bits": 16, "cpol_high": False},
        }, pinmux=FixedRoutePinMuxPolicy())
        self.route = {"kind": "audio", "controller": "I2S2",
                      "pins": [{"function": role} for role in ("ws", "ck", "sd")]}
        self.selected = {"mode": "master-tx", "standard": "philips",
                         "sample_bits": 16, "slot_bits": 16,
                         "mclk": False, "cpol_high": False, "irq_priority": 5,
                         "sample_rate_hz": 16000, "max_error_ppm": 23438}
        self.clock = {"source": "hsi", "core_hz": 8000000, "input_hz": 8000000}

    def test_exact_rate_and_odd_divisor(self):
        self.policy.validate(self.selected, self.route)
        plan = self.policy.resolve_fields(self.selected, self.route, self.clock,
                                          {"parameters": None})
        self.assertEqual((plan["rate_numerator"], plan["rate_denominator"],
                          plan["divider"], plan["odd"]), (15625, 1, 8, False))
        selected = dict(self.selected, sample_rate_hz=11025, max_error_ppm=20000)
        plan = self.policy.resolve_fields(selected, self.route, self.clock, {})
        self.assertEqual((plan["rate_numerator"], plan["rate_denominator"],
                          plan["divider"], plan["odd"]), (250000, 23, 11, True))

    def test_rejects_unreviewed_wire_source_and_too_tight_nominal_error(self):
        for invalid in (dict(self.selected, mclk=True),
                        dict(self.selected, pll_n=192),
                        dict(self.selected, mode="slave-tx"),
                        dict(self.selected, standard="pcm-long")):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                self.policy.validate(invalid, self.route)
        with self.assertRaisesRegex(ValueError, "direct SYSCLK"):
            self.policy.resolve_fields(self.selected, self.route,
                dict(self.clock, core_hz=4000000), {"parameters": None})
        with self.assertRaisesRegex(ValueError, "ppm"):
            self.policy.resolve_fields(dict(self.selected, max_error_ppm=23437),
                                       self.route, self.clock, {})


class FixedSystemClockI2sAssemblyTests(unittest.TestCase):
    def test_staged_master_receive_selects_one_exact_lane_and_service_bound(self):
        from pathlib import Path
        import tempfile

        from tools.configure import configure, selected_contracts

        fixture = configure.ROOT / "tests/integration/assemblies/stm32f1_i2s2"
        source = (fixture / "f103ze-i2s2-rx.toml").read_text().replace(
            'board_package = "board"', f'board_package = "{fixture / "board"}"')
        source = source.replace('mode = "master-rx"', 'mode = "master-rx-blocks"')
        source = source.replace("[factory]",
            "max_sample_rate_hz = 8500\nmax_service_gap_us = 750\n\n[factory]")
        with tempfile.TemporaryDirectory() as directory:
            profile = Path(directory) / "blocks.toml"
            profile.write_text(source)
            ir = configure.resolve_ir(profile)
            audio, = ir.controllers
            self.assertEqual(audio.mode, "master-rx-blocks")
            self.assertEqual(audio.dma, ("DMA1:channel4",))
            self.assertEqual((audio.options.rate_numerator,
                              audio.options.rate_denominator,
                              audio.options.max_sample_rate_hz,
                              audio.options.max_service_gap_us),
                             (15625, 2, 8500, 750))
            claims = {claim.key for claim in ir.claims if claim.owner == "sound"}
            self.assertTrue({"controller:SPI2", "dma:DMA1:channel4", "pin:PB15"}
                            .issubset(claims))
            cap, = selected_contracts.for_configuration(ir)
            self.assertIn("BLOCK_STREAM", cap.features)
            self.assertIn("RX_DMA", cap.features)
            self.assertFalse(cap.physical_qualified)
            for before, after in (
                    ("max_service_gap_us = 750", "max_service_gap_us = 2000"),
                    ("max_sample_rate_hz = 8500", "max_sample_rate_hz = 7812"),
                    ("max_service_gap_us = 750\n", ""),
                    ("max_sample_rate_hz = 8500\n", "")):
                with self.subTest(after=after):
                    profile.write_text(source.replace(before, after))
                    with self.assertRaisesRegex(configure.ConfigurationError,
                                                "service|sample rate"):
                        configure.resolve_ir(profile)

    def test_exact_controller_and_dma_lanes_are_exclusive(self):
        from pathlib import Path
        import json
        import shutil
        import tempfile

        from tools.configure.configure import resolve_ir

        root = Path(__file__).resolve().parents[5]
        fixture = root / "tests/integration/assemblies/stm32f1_i2s2"
        for resource in ("controller:SPI2", "dma:DMA1:channel5"):
            with self.subTest(resource=resource), tempfile.TemporaryDirectory() as temporary:
                copy = Path(temporary) / fixture.name
                shutil.copytree(fixture, copy)
                board_path = copy / "board/board.json"
                board = json.loads(board_path.read_bytes())
                board["reserved_resources"].append(resource)
                board_path.write_text(json.dumps(board), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "Resource conflict " + resource):
                    resolve_ir(copy / "f103ze-i2s2.toml", root)

    def test_master_receive_uses_the_fixed_padded_format_and_dma4(self):
        from pathlib import Path
        import shutil
        import tempfile

        from tools.configure.configure import resolve_ir

        root = Path(__file__).resolve().parents[5]
        fixture = root / "tests/integration/assemblies/stm32f1_i2s2"
        receive = fixture / "f103ze-i2s2-rx.toml"
        ir = resolve_ir(receive, root)
        audio = next(item for item in ir.controllers if item.kind == "audio")
        self.assertEqual(audio.mode, "master-rx")
        self.assertEqual((audio.options.rate_numerator,
                          audio.options.rate_denominator,
                          audio.options.divider, audio.options.odd),
                         (15625, 2, 8, False))
        self.assertEqual(audio.dma, ("DMA1:channel4",))
        with tempfile.TemporaryDirectory() as temporary:
            copy = Path(temporary) / fixture.name
            shutil.copytree(fixture, copy)
            path = copy / receive.name
            path.write_text(receive.read_text().replace("slot_bits = 32", "slot_bits = 16"),
                            encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "reviewed slot_bits"):
                resolve_ir(path, root)
