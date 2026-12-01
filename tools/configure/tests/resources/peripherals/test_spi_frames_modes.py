"""Exact SPI role, pads and frame options reach the real static C owner."""
from dataclasses import FrozenInstanceError
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, io_traits
from tools.configure.generation import bindings, factory
from tools.configure import selected_contracts


class SpiFramesModes(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def resolve(self, controller="SPI1", role="master", lines="two-line",
                fields="", *, part="STM32F407VET6", child="", maximum=500000,
                word_bits=16, latency=2):
        pads = {"SPI1": ("pa5", "pa6", "pa7", "pa4"),
                "SPI2": ("pb13", "pb14", "pb15", "pb12"),
                "SPI3": ("pc10", "pc11", "pc12", "pa15")}[controller]
        sck, miso, mosi, nss = pads
        data = ((miso, mosi) if lines == "two-line" else
                ((miso if role == "master" else mosi),)
                if lines == "receive-only" else
                ((mosi if role == "master" else miso),))
        route = (controller.lower() + "-frames-" + lines + "-" +
                 "-".join((sck, *data, nss)))
        board = configure.load(configure.ROOT /
            "tests/integration/assemblies/multi_controller_assembly/stm32-ve-board/board.json")
        board.update(id="spi-frames-software-fixture", soc=part,
                     bindings=[dict(id="wire", controller=controller, route=route)])
        (self.root / "board.json").write_text(json.dumps(board))
        contents = ('schema=2\nboard_package="."\nbackend="baremetal"\n'
                    'clock="hse8-pll168"\noptimization="Os"\n'
                    '[memory]\nmain_stack_bytes=2048\nlibc_heap_bytes=0\n'
                    'flash_load_limit_bytes=65536\nstatic_ram_limit_bytes=16384\n'
                    '[spi.serial]\nbinding="wire"\nmode="irq-frames"\n'
                    f'max_hz={maximum}\n[spi.serial.irq]\npriority=5\ncalls_os=false\n'
                    '[spi.serial.frames]\nrole="' + role + '"\nlines="' +
                    lines + f'"\nword_bits={word_bits}\nirq_latency_us={latency}\n' + fields +
                    '\n' + child)
        assembly = self.root / "frames.toml"
        assembly.write_text(contents)
        return configure.resolve_ir(assembly)

    def test_all_three_instances_both_roles_and_line_sets_have_exact_factories(self):
        for controller in ("SPI1", "SPI2", "SPI3"):
            for part in ("STM32F407VET6", "STM32F407ZGT6"):
                for role in ("master", "slave"):
                    for lines in ("two-line", "receive-only", "one-wire"):
                        with self.subTest(controller=controller, part=part,
                                          role=role, lines=lines):
                            result = self.resolve(controller, role, lines, part=part)
                            item, = result.controllers
                            self.assertEqual(item.options.frames.role, role)
                            self.assertEqual(len(item.pins), 4 if lines == "two-line" else 3)
                            with self.assertRaises(FrozenInstanceError):
                                item.options.frames.role = "slave"
                            generated = bindings.emit(result)[1]
                            self.assertIn("nx_stm32_spi_frames_prepare", generated)
                            self.assertIn("nx_stm32_spi_frames_admit", generated)
                            self.assertIn(controller + "_IRQHandler", generated)
                            self.assertIn("NX_SPI_FRAMES_" + role.upper(), generated)
                            header = factory.emit(result)[0]
                            self.assertIn("nx_factory_spi_frames", header)
                            self.assertNotIn("NX_SPI_ID_SERIAL", header)
                            self.assertIn("NX_SPI_FRAMES_ID_SERIAL", header)
                            traits = selected_contracts.describe(item)
                            self.assertEqual(traits.max_transfer_units, "UINT16_MAX")
                            self.assertEqual(traits.unit, "words")
                            self.assertEqual(traits.unit_bytes, 2)
                            self.assertEqual(io_traits.describe(item).fields["word_bits"], 16)

    def test_ti_crc_options_reach_the_actual_driver(self):
        result = self.resolve(fields='format="ti"\ncrc_polynomial=4129')
        generated = bindings.emit(result)[1]
        self.assertIn("NX_SPI_FRAMES_TI", generated)
        self.assertIn(".crc_polynomial = 4129u", generated)
        self.assertIn(".irq_latency_us = 2u", generated)

    def test_traits_use_the_nominal_frame_factory_id(self):
        result = self.resolve()
        header, source = io_traits.emit_controllers(result.controllers)
        self.assertIn("nx_factory_spi_frames_traits", "\n".join(header))
        self.assertIn("NX_SPI_FRAMES_ID_SERIAL", "\n".join(source))
        self.assertNotIn("NX_SPI_ID_SERIAL", "\n".join(source))

    def test_slow_slave_clocks_have_no_master_divide_by_256_floor(self):
        for controller in ("SPI1", "SPI2", "SPI3"):
            result = self.resolve(controller, "slave", maximum=1000)
            self.assertEqual(result.controllers[0].options.max_hz, 1000)
        with self.assertRaises(ValueError):
            self.resolve(maximum=1000)

    def test_receive_tail_budget_includes_timer_rounding(self):
        with self.assertRaises(ValueError):
            self.resolve(lines="receive-only", maximum=1000000,
                         word_bits=8, latency=6)

    def test_invalid_polynomial_and_unknown_options_reject(self):
        for fields in ('crc_polynomial=2', 'irq_latency_ticks=10',
                       'format="ti"\nlsb_first=true',
                       'format="ti"\nmode=3'):
            with self.subTest(fields=fields), self.assertRaises(ValueError):
                self.resolve(fields=fields)

    def test_an_endpoint_cannot_bypass_the_frame_owner(self):
        with self.assertRaises(ValueError):
            self.resolve(child='[spi_device.sensor]\ncontroller="serial"\n'
                         'driver="spi-endpoint"\nmode=0\nmax_hz=500000\n')

    def test_f103_target_resolves_only_its_reviewed_slave_profile(self):
        fixtures = configure.ROOT / "tests/integration/assemblies/stm32f1_spi_frames"
        for width in (8, 16):
            with self.subTest(width=width):
                result = configure.resolve_ir(fixtures / f"f103rb-spi2-target-{width}.toml")
                controller, = result.controllers
                self.assertEqual(controller.options.frames.word_bits, width)
                self.assertEqual(controller.options.frames.role, "slave")
                self.assertEqual(controller.options.max_hz, 100000)
                claims = {claim.key for claim in result.resource_plan.claims
                          if claim.owner == "spi2"}
                self.assertEqual(claims, {"controller:SPI2", "irq:SPI2", "pin:PB12",
                                          "pin:PB13", "pin:PB14", "pin:PB15"})
                source = bindings.emit(result)[1]
                self.assertEqual(source.count("nx_stm32f1_spi_frames_irq("), 1)
                self.assertIn("SPI2_IRQHandler(void)", source)
                self.assertNotIn("DMA1_Channel", source)

        source = (fixtures / "f103rb-spi2-target-8.toml").read_text().replace(
            'board_package = "board"', f'board_package = "{fixtures / "board"}"')
        rejects = (
            ('role = "slave"', 'role = "master"', "role=slave"),
            ('lines = "two-line"', 'lines = "one-wire"', "lines=two-line"),
            ('format = "motorola"', 'format = "ti"', "format=motorola"),
            ('word_bits = 8', 'word_bits = 8\ncrc_polynomial = 7', "hardware CRC"),
            ('max_hz = 100000', 'max_hz = 120000', "Binding max_hz"),
            ('max_hz = 100000\n', '', "Binding max_hz"),
        )
        assembly = self.root / "f103-target.toml"
        for original, changed, diagnostic in rejects:
            with self.subTest(diagnostic=diagnostic, changed=changed):
                assembly.write_text(source.replace(original, changed).replace(
                    "irq_latency_us = 25", "irq_latency_us = 1"))
                with self.assertRaisesRegex(ValueError, diagnostic):
                    configure.resolve_ir(assembly)

    def test_f103_one_wire_master_claims_only_its_three_pads(self):
        fixtures = configure.ROOT / "tests/integration/assemblies/stm32f1_spi_frames"
        board = configure.load(fixtures / "board/board.json")
        board["bindings"] = [dict(id="spi2-master", controller="SPI2",
                                  route="spi2-frames-one-wire-pb13-pb15-pb12")]
        (self.root / "board.json").write_text(json.dumps(board))
        source = (fixtures / "f103rb-spi2-target-16.toml").read_text()
        source = (source.replace('board_package = "board"', 'board_package = "."')
                  .replace('binding = "spi2-target"', 'binding = "spi2-master"')
                  .replace('role = "slave"', 'role = "master"')
                  .replace('lines = "two-line"', 'lines = "one-wire"'))
        assembly = self.root / "f103-master.toml"
        assembly.write_text(source)
        result = configure.resolve_ir(assembly)
        controller, = result.controllers
        self.assertEqual(controller.options.frames.role, "master")
        self.assertEqual(controller.options.frames.lines, "one-wire")
        claims = {claim.key for claim in result.resource_plan.claims
                  if claim.owner == "spi2"}
        self.assertEqual(claims, {"controller:SPI2", "controller:I2C2",
                                  "irq:SPI2", "pin:PB12",
                                  "pin:PB13", "pin:PB15"})
        generated = bindings.emit(result)[1]
        self.assertIn("NX_SPI_FRAMES_MASTER", generated)
        self.assertIn("NX_SPI_FRAMES_ONE_WIRE", generated)
        self.assertNotIn("DMA1_Channel", generated)

        for original, invalid in (('role = "master"', 'role = "slave"'),
                                  ('lines = "one-wire"', 'lines = "receive-only"')):
            with self.subTest(invalid=invalid):
                assembly.write_text(source.replace(original, invalid))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)

    def test_f103_crc_master_reserves_erratum_lanes_without_dma_execution(self):
        fixtures = configure.ROOT / "tests/integration/assemblies/stm32f1_spi_frames"
        board = configure.load(fixtures / "board/board.json")
        board["bindings"] = [dict(id="spi2-master-crc", controller="SPI2",
                                  route="spi2-frames-crc8-pb13-pb14-pb15-pb12")]
        board_path = self.root / "board.json"
        board_path.write_text(json.dumps(board))
        source = (fixtures / "f103rb-spi2-target-8.toml").read_text()
        source = (source.replace('board_package = "board"', 'board_package = "."')
                  .replace('binding = "spi2-target"', 'binding = "spi2-master-crc"')
                  .replace('role = "slave"', 'role = "master"')
                  + "\ncrc_polynomial = 7\n")
        assembly = self.root / "f103-master-crc.toml"
        assembly.write_text(source)

        result = configure.resolve_ir(assembly)
        controller, = result.controllers
        self.assertEqual(controller.options.frames.crc_polynomial, 7)
        self.assertEqual(controller.dma, ())
        claims = {claim.key for claim in result.resource_plan.claims
                  if claim.owner == "spi2"}
        self.assertTrue({"dma:DMA1:channel4", "dma:DMA1:channel5",
                         "controller:I2C2", "pin:PB14"}.issubset(claims), claims)
        generated = bindings.emit(result)[1]
        self.assertIn(".crc_polynomial = 7u", generated)
        self.assertIn("NX_SPI_FRAMES_MASTER", generated)
        self.assertIn("NX_SPI_FRAMES_TWO_LINE", generated)
        self.assertNotIn("DMA1_Channel", generated)

        for lane in ("dma:DMA1:channel4", "dma:DMA1:channel5"):
            with self.subTest(lane=lane):
                reserved = {**board, "reserved_resources":
                            [*board["reserved_resources"], lane]}
                board_path.write_text(json.dumps(reserved))
                with self.assertRaisesRegex(ValueError, "Resource conflict " + lane):
                    configure.resolve_ir(assembly)
        board_path.write_text(json.dumps(board))
        for before, after in (("crc_polynomial = 7", "crc_polynomial = 0"),
                              ("crc_polynomial = 7", "crc_polynomial = 9"),
                              ("word_bits = 8", "word_bits = 16")):
            with self.subTest(after=after):
                assembly.write_text(source.replace(before, after))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)


if __name__ == "__main__":
    unittest.main()
