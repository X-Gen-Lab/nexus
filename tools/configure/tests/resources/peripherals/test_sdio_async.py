"""One SDIO owner statically selects its finite IRQ or DMA execution face."""
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from tools.configure import configure
from tools.configure.generation import bindings, factory
from tools.configure.providers import for_selection
from tools.configure.tests.resources.peripherals import test_f407_block_configuration as fixtures
from tools.configure.tests.native_fixture import native_fixture
from tools.configure.tests.f4_fixture import copy_shared_exports


class SdioAsyncConfigurationTests(unittest.TestCase):
    def resolve(self, mode, *, extra="", protocol=None):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        directory = Path(temporary.name)
        path = fixtures.F407BlockConfigurationTests().fixture(directory)
        path.write_text(path.read_text().replace('mode="sdio-poll"',
                                                 f'mode="{mode}"') + extra)
        if protocol is not None:
            path.write_text(path.read_text().replace(
                "bus_width=4", f'protocol="{protocol}"\nbus_width=4'))
        return configure.resolve_ir(path, test_support=native_fixture(path))

    def test_irq_has_fixed_vector_and_existing_block_identity(self):
        result = self.resolve("sdio-irq", extra='[block.sd0.irq]\npriority=6\n')
        item, = result.controllers
        self.assertEqual(6, item.options.irq.priority)
        self.assertEqual(result.required_io_domains, ("block", "block_async"))
        self.assertFalse(item.dma)
        self.assertIn("irq:SDIO", {value.key for value in result.claims})
        emitted = bindings.emit(result)[1]
        self.assertIn("NX_STM32_SDIO_IRQ", emitted)
        self.assertIn("nx_stm32_sdio_irq(&s_nx_port_sd0)", emitted)
        self.assertIn("nx_stm32_sdio_async_ops", emitted)
        header, source = factory.emit(result)
        self.assertIn("nx_factory_block_async(nx_block_id_t id)", header)
        self.assertIn("return &s_nx_block_async_sd0", source)

    def test_dma_has_one_serial_bidirectional_stream_and_reachable_regions(self):
        result = self.resolve("sdio-dma", extra='[block.sd0.irq]\npriority=6\n')
        item, = result.controllers
        self.assertTrue(item.dma)
        claims = {value.key for value in result.claims}
        self.assertIn("dma:DMA2:stream3", claims)
        self.assertIn("irq:DMA2_Stream3", claims)
        emitted = bindings.emit(result)[1]
        self.assertIn("NX_STM32_SDIO_DMA", emitted)
        self.assertIn("nx_stm32_sdio_dma_irq(&s_nx_port_sd0)", emitted)
        self.assertIn(".dma_regions = s_nx_dma_regions_sd0", emitted)
        producer = for_selection(result)
        built = producer.constructor(item, result, None, None, result.devices)
        regions = next(declaration for declaration in built.static_declarations
                       if declaration.type_name == "nx_dma_memory_region_t")
        origins = {dict(record.fields)["begin"] for record in regions.initializer.values}
        self.assertEqual(origins, {0x20000000, 0x08000000})

    def test_dma_lookup_exists_only_when_the_provider_declares_the_face(self):
        assemblies = Path(__file__).resolve().parents[5] / "tests/integration/assemblies"
        for family, fixture, modes, asynchronous in (
            ("stm32f1", "stm32f1_sdio",
             ("ze-4bit-rx-dma", "ze-4bit-tx-dma",
              "ze-4bit-rx-dma-irq", "ze-4bit-tx-dma-irq"), False),
            ("gd32f4xx", "gd32f470_sdio_memory", ("dma-rx", "dma-tx"), True),
        ):
            for mode in modes:
                with self.subTest(family=family, mode=mode):
                    result = configure.resolve_ir(assemblies / fixture / (mode + ".toml"))
                    item, = result.controllers
                    self.assertEqual(family, result.soc_family)
                    self.assertEqual(asynchronous, "block_async" in result.required_io_domains)
                    face = "s_nx_block_async_" + item.id.replace("-", "_")
                    _, construction = bindings.emit(result)
                    _, lookup = factory.emit(result)
                    self.assertEqual(asynchronous, f" {face} = " in construction)
                    self.assertEqual(asynchronous, f"return &{face};" in lookup)

    def test_one_owner_construction_serves_both_bindings_and_factory(self):
        result = self.resolve("sdio-dma", extra='[block.sd0.irq]\npriority=6\n')
        provider = type(for_selection(result))
        original = provider.constructor
        seen = []

        def observe(instance, item, *args):
            seen.append(item.id)
            return original(instance, item, *args)

        with tempfile.TemporaryDirectory() as output:
            with patch.object(provider, "constructor", observe):
                configure.generate(result, Path(output))
            self.assertEqual(["sd0"], seen)
            generated = (Path(output) / "bindings.c").read_text()
            self.assertIn("nx_block_async_port_t s_nx_block_async_sd0 =", generated)
            self.assertIn("return &s_nx_block_async_sd0;", generated)

    def test_async_binding_uses_the_selected_role_and_exact_typed_object(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = configure.ROOT
            package = "soc/gd32/gd32f4xx"
            for directory in (package, "vendors/gigadevice/gd32f4xx"):
                shutil.copytree(source / directory, root / directory)
            copy_shared_exports(source / package, root / package)
            for name in ("dependencies/platform-compatibility.json", "components/catalog.json"):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source / name, root / name)
            assembly = source / "tests/integration/assemblies/gd32f470_sdio_memory/dma-rx.toml"
            binding = root / package / "drivers/sdio/binding.json"
            data = json.loads(binding.read_text())
            recipe, = (item["static_recipe"] for item in data["bindings"]
                       if "sdio-rx-dma-poll" in item.get("modes", ()))
            declarations = recipe["declarations"]
            face, = (item for item in declarations if item["role"] == "block_async")
            original = configure.dependency_identity

            def dependency(_, path, expected):
                # Only the CMSIS gitlink lives outside this isolated fact root.
                return original(source, path, expected)

            def emit(selected=assembly):
                binding.write_text(json.dumps(data))
                with patch.object(configure, "dependency_identity", dependency):
                    result = configure.resolve_ir(selected, root)
                return bindings.emit(result)[1], factory.emit(result)[1]

            face["symbol"] = "reviewed_transport"
            with self.subTest(case="renamed"):
                objects, lookup = emit()
                self.assertIn("nx_block_async_port_t reviewed_transport =", objects)
                self.assertIn("return &reviewed_transport;", lookup)
            with self.subTest(case="different role with the former name"):
                face.update(role="private_transport", symbol="s_nx_block_async_media")
                _, lookup = emit()
                self.assertNotIn("return &s_nx_block_async_media;", lookup)
            face.update(role="block_async", symbol="reviewed_transport")
            for change in ({"type": "nx_block_port_t"}, {"pointer": True}, {"const": False}):
                with self.subTest(change=change), patch.dict(face, change):
                    with self.assertRaisesRegex(ValueError, "block_async"):
                        emit()
            with self.subTest(case="SDIO function"):
                function = source / "tests/integration/assemblies/gd32f470_sdio_functions/read.toml"
                for item in data["bindings"]:
                    for declaration in item["static_recipe"]["declarations"]:
                        if declaration.get("role") == "sdio_io":
                            declaration["symbol"] = "reviewed_function"
                objects, lookup = emit(function)
                self.assertIn("nx_sdio_io_port_t reviewed_function =", objects)
                self.assertIn("return &reviewed_function;", lookup)
            declarations.append(dict(face, symbol="another_transport"))
            with self.assertRaisesRegex(ValueError, "roles must be unique"):
                emit()

    def test_async_requires_explicit_irq_priority(self):
        for mode in ("sdio-irq", "sdio-dma"):
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                self.resolve(mode)

    def test_selected_dma_lane_controls_readonly_config_and_thin_irq(self):
        result = self.resolve("sdio-dma", extra='[block.sd0.irq]\npriority=6\n')
        producer = for_selection(result)
        selected, = result.controllers
        self.assertEqual(("DMA2:stream3:channel4",), selected.dma)
        built = producer.constructor(selected, result, None, None, result.devices)
        route = next(node for node in built.static_declarations
                     if node.type_name == "nx_stm32_dma_route_t")
        self.assertTrue(route.const)
        fields = dict(route.initializer.fields)
        self.assertEqual((3, 4), (fields["lane"], fields["channel"]))
        self.assertEqual("DMA2_Stream3", fields["stream"].name)
        self.assertEqual("DMA2_Stream3_IRQn", fields["irq"].name)
        config = next(node for node in built.static_declarations
                      if node.type_name == "nx_stm32_sdio_config_t")
        self.assertTrue(config.const)
        self.assertEqual(route.name, dict(config.initializer.fields)["dma"].name)
        handlers = {node.name for node in built.irq_connections}
        self.assertIn("DMA2_Stream3_IRQHandler", handlers)
        self.assertNotIn("DMA2_Stream6_IRQHandler", handlers)
        # Lane6 is a separate real-C compiled contract, not an admitted catalog
        # route. The old test changed only item.dma and left integration stale;
        # nexus_stm32_sdio_stream6_test owns the actual alternate-lane behavior.
        polling = self.resolve("sdio-poll")
        self.assertEqual(polling.required_io_domains, ("block",))
        self.assertIn(".dma = NULL", bindings.emit(polling)[1])
        self.assertIn("#define NEXUS_STM32_SDIO_DMA_LANE 0u",
                      for_selection(polling).configuration_header(polling))
        self.assertIn("#define NEXUS_STM32_SDIO_DMA_LANE 3u",
                      producer.configuration_header(result))

    def test_mmc_protocol_is_explicit_and_never_an_sd_fallback(self):
        result = self.resolve("sdio-irq", protocol="mmc",
                              extra='[block.sd0.irq]\npriority=6\n')
        item, = result.controllers
        self.assertEqual("mmc", item.options.protocol)
        self.assertIn(".protocol = NX_STM32_SDIO_MMC",
                      bindings.emit(result)[1])
        with self.assertRaises(ValueError):
            self.resolve("sdio-poll", protocol="automatic")

    def test_sdio_functions_share_the_host_and_have_their_own_typed_face(self):
        result = self.resolve("sdio-irq", protocol="sdio",
                              extra='[block.sd0.irq]\npriority=6\n')
        item, = result.controllers
        self.assertEqual("sdio", item.options.protocol)
        self.assertEqual(result.required_io_domains, ("block", "sdio_io"))
        emitted = bindings.emit(result)[1]
        self.assertIn("NX_STM32_SDIO_IO", emitted)
        self.assertIn(".io = &s_nx_sdio_functions_sd0", emitted)
        self.assertIn(".ops = &nx_stm32_sdio_io_ops, .context = &s_nx_port_sd0", emitted)
        self.assertNotIn("nx_sdio_io_enable(", emitted)
        header, source = factory.emit(result)
        self.assertIn("nx_factory_sdio_io(nx_block_id_t id)", header)
        self.assertIn("return &s_nx_sdio_io_sd0", source)


if __name__ == "__main__":
    unittest.main()
