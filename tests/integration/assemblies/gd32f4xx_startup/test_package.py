"""Exercise the in-tree GD32F470 package through production assembly selection."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


FIXTURE = Path(__file__).resolve().parent


class Gd32ProductionPackage(unittest.TestCase):
    def test_selects_gpio_and_usart_without_test_support(self):
        selection = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertEqual(selection.soc_family, "gd32f4xx")
        self.assertEqual(selection.part, "GD32F470ZGT6")
        self.assertEqual(selection.provider_context.package.scope, "production")
        self.assertFalse(selection.physical_qualified)
        self.assertEqual({(item.kind, item.controller, item.mode)
                          for item in selection.controllers},
                         {("gpio", "GPIOD", "output"), ("uart", "USART0", "irq-byte-event")})

    def test_input_bias_is_selected_only_by_a_binding_that_drives_it(self):
        selection = configure.resolve_ir(FIXTURE / "input.toml")
        self.assertEqual(selection.controllers[0].options.pull, "down")
        source = (FIXTURE / "gpio-only.toml").read_text()
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "wrong.toml"
            path.write_text(source.replace('board_package="board"', 'board_package="' +
                (FIXTURE / "board").as_posix() + '"') + '\npull="down"\n')
            with self.assertRaisesRegex(ValueError, "electrical options"):
                configure.resolve_ir(path)

    def test_gpio_only_omits_console(self):
        selection = configure.resolve_ir(FIXTURE / "gpio-only.toml")
        self.assertEqual([(item.kind, item.controller) for item in selection.controllers],
                         [("gpio", "GPIOD")])

    def test_crc_only_selects_internal_fixed_polynomial(self):
        selection = configure.resolve_ir(FIXTURE / "crc-only.toml")
        self.assertEqual([(item.kind, item.controller, item.mode) for item in selection.controllers],
                         [("crc", "CRC", "crc32-words")])

    def test_polling_spi_requires_one_reviewed_active_low_chip_select(self):
        import json
        source = (FIXTURE / "spi-only.toml").read_text()
        board = json.loads((FIXTURE / "board/board.json").read_text())
        with tempfile.TemporaryDirectory() as area:
            root = Path(area)
            (root / "board").mkdir()
            path = root / "spi.toml"
            path.write_text(source)
            board_path = root / "board/board.json"
            board_path.write_text(json.dumps(board))
            selection = configure.resolve_ir(path)
            bus, = selection.controllers
            peer, = selection.devices
            self.assertEqual((bus.controller, bus.mode, peer.driver),
                             ("SPI0", "short-poll", "spi-endpoint"))
            self.assertEqual([pad["pin"] for pad in bus.pins], ["PA5", "PA6", "PA7"])
            binding = next(b for b in board["bindings"] if b["id"] == "spi0-cs")
            binding.update(controller="GPIOD", route="gpio-pd7", mask=128, initial=128)
            board_path.write_text(json.dumps(board))
            with self.assertRaisesRegex(ValueError, "reviewed chip.select"):
                configure.resolve_ir(path)

    def test_spi_component_cannot_add_a_provider_endpoint_driver(self):
        source = (FIXTURE / "spi-only.toml").read_text().replace(
            'board_package = "board"', f'board_package = "{(FIXTURE / "board").as_posix()}"')
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "sensor.toml"
            source = 'components = ["bmp280-spi"]\n' + source
            path.write_text(source)
            selection = configure.resolve_ir(path)
            self.assertEqual(selection.devices[0].driver, "spi-endpoint")
            path.write_text(source.replace('driver = "spi-endpoint"', 'driver = "bmp280"'))
            with self.assertRaisesRegex(ValueError, "no selected static group: bmp280"):
                configure.resolve_ir(path)
            with self.assertRaisesRegex(ValueError, "no selected static group: bmp280"):
                configure.configure(path, Path(area) / "generated")

    def test_poll_i2c_admits_only_the_reviewed_route_rate_and_address(self):
        selection = configure.resolve_ir(FIXTURE / "i2c-only.toml")
        bus, = selection.controllers
        peer, = selection.devices
        self.assertEqual((bus.controller, bus.mode, bus.options.max_hz),
                         ("I2C0", "poll-messages", 100000))
        self.assertEqual([(p["pin"], p["function"], p["af"]) for p in bus.pins],
                         [("PB6", "scl", 4), ("PB7", "sda", 4)])
        self.assertEqual((peer.options.address, peer.options.address_bits), (0x52, 7))
        self.assertFalse(selection.physical_qualified)
        source = (FIXTURE / "i2c-only.toml").read_text().replace(
            'board_package = "board"', f'board_package = "{FIXTURE / "board"}"')
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "wrong.toml"
            for old, new in [("100000", "400000"), ("poll-messages", "dma-messages"),
                             ("0x52", "0x03"), ("0x52", "0x252\naddress_bits = 10")]:
                with self.subTest(new=new), self.assertRaises(ValueError):
                    path.write_text(source.replace(old, new))
                    configure.resolve_ir(path)

    def test_f470_watchdog_claims_the_actual_irc_capture_timer(self):
        board = FIXTURE.parents[3] / "boards/gd32f470_liangshan"
        selection = configure.resolve_ir(board / "assemblies/watchdog.toml")
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in selection.controllers],
                         [("watchdog", "FWDGT", "independent")])
        claims = {item.key for item in selection.claims if item.owner == "supervisor"}
        self.assertEqual(claims, {"controller:FWDGT", "controller:TIMER4",
                                  "oscillator:IRC32K"})
        self.assertFalse(selection.physical_qualified)

    def test_dma_tx_selects_exact_request_and_catalogued_vector(self):
        selection = configure.resolve_ir(FIXTURE / "dma-tx.toml")
        lane, = selection.dma_topology.lanes
        self.assertEqual((lane.engine, lane.lane, lane.request, lane.physical_key),
                         ("DMA1", 7, 4, "dma:DMA1:stream7"))
        binding, = selection.provider_context.binding_policy.dma_bindings((lane,))
        self.assertEqual((binding.irq, binding.handler),
                         ("DMA1_Channel7_IRQn", "DMA1_Channel7_IRQHandler"))
        route = {"controller": "USART0", "kind": "uart",
                 "mode_dma": {"dma-tx": ["DMA1:stream7:channel3"]}}
        with self.assertRaisesRegex(ValueError, "topology|fixed provider"):
            selection.provider_context.provider.validate_dma(route, "dma-tx", None)

    def test_dma_and_spi_claim_separate_controllers_and_exclusive_pads(self):
        dma = (FIXTURE / "dma-tx.toml").read_text()
        spi = (FIXTURE / "spi-only.toml").read_text()
        gpio = (FIXTURE / "input.toml").read_text()
        uart = (FIXTURE / "assembly.toml").read_text()
        source = dma.replace('board_package="board"',
                             f'board_package="{(FIXTURE / "board").as_posix()}"')
        source += spi[spi.index("[spi.bus]"):]
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "assembly.toml"
            path.write_text(source)
            ir = configure.resolve_ir(path)
            claims = {claim.key for claim in ir.claims}
            self.assertTrue({"dma:DMA1:stream7", "pin:PA4", "controller:SPI0",
                             "controller:USART0"}.issubset(claims))
            for text, header, conflict in ((gpio, "[gpio.sense]", "pin:PA4"),
                                          (uart, "[uart.console]", "controller:USART0")):
                with self.subTest(conflict=conflict):
                    path.write_text(source + text[text.index(header):])
                    with self.assertRaisesRegex(ValueError, conflict):
                        configure.resolve_ir(path)

    def test_lin_selects_exact_wire_threshold_rate_and_receive_contract(self):
        source = (FIXTURE / "lin.toml").read_text().replace(
            'board_package="board"', 'board_package="' + (FIXTURE / "board").as_posix() + '"')
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "lin.toml"
            for bits in (10, 11):
                path.write_text(source.replace("lin_break_bits=11", f"lin_break_bits={bits}"))
                port, = [item for item in configure.resolve_ir(path).controllers
                         if item.kind == "uart"]
                self.assertEqual((port.mode, port.options.wire.lin_break_bits),
                                 ("irq-wire", bits))
            for before, after in (("lin_break_bits=11", "lin_break_bits=13"),
                                  ("baud=19200", "baud=20001"),
                                  ('protocol="lin"', 'protocol="smartcard"'),
                                  ('format="events"', 'format="bytes"'),
                                  ('mode="irq-wire"', 'mode="irq-byte-event"')):
                with self.subTest(change=after):
                    path.write_text(source.replace(before, after))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(path)

    def test_rejects_unreviewed_uart_duplex_dma(self):
        source = (FIXTURE / "assembly.toml").read_text()
        with tempfile.TemporaryDirectory() as area:
            path = Path(area) / "wrong.toml"
            path.write_text(source.replace('board_package="board"',
                'board_package="' + (FIXTURE / "board").as_posix() + '"').replace(
                    'mode="irq-byte-event"', 'mode="dma-duplex"'))
            with self.assertRaisesRegex(ValueError, "[Mm]ode|does not support"):
                configure.resolve_ir(path)


if __name__ == "__main__":
    unittest.main()
