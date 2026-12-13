"""Physical ownership failures preserve the same two-claim diagnostic at every pass."""
from types import SimpleNamespace
import unittest

from tools.configure import configure, dma_topology, resource_graph
from tools.configure.generation.shared_irq import IrqClaims


class ConflictTests(unittest.TestCase):
    def test_dma_selector_aliases_retain_both_requests(self):
        provider = SimpleNamespace(validate_dma_resource=lambda value:
                                   (1, 1, int(value.rsplit("channel", 1)[1])))
        with self.assertRaisesRegex(configure.ConfigurationError, "lane") as caught:
            dma_topology.resolve_selected([
                {"id": "first", "controller": "ADC1", "dma": ["DMA1:stream1:channel5"]},
                {"id": "second", "controller": "SPI1", "dma": ["DMA1:stream1:channel6"]}],
                provider)
        error = caught.exception.diagnostic()
        self.assertEqual(error["code"], "resource_conflict")
        self.assertEqual(error["resource"], "dma:DMA1:stream1")
        self.assertEqual([(x["owner"], x["controller"], x["source"])
                          for x in error["claims"]],
                         [("first", "ADC1", "DMA1:stream1:channel5"),
                          ("second", "SPI1", "DMA1:stream1:channel6")])

    def test_irq_mismatch_explains_owners_and_priorities(self):
        records, _, claim = resource_graph.resource_claims(None)
        irqs = IrqClaims(records, claim)
        irqs.claim("irq:EXTI0", "button", "edge", "route-a",
                   kind="exti", priority=3, calls_os=False, shared=True)
        with self.assertRaisesRegex(configure.ConfigurationError, "priorities") as caught:
            irqs.claim("irq:EXTI0", "wake", "edge", "route-b",
                       kind="exti", priority=5, calls_os=False)
        details = caught.exception.details
        self.assertEqual(details["code"], "resource_conflict")
        self.assertEqual(details["resource"], "irq:EXTI0")
        self.assertEqual([(row["owner"], row["source"], row["priority"])
                          for row in details["claims"]],
                         [("button", "route-a", 3), ("wake", "route-b", 5)])

    def test_dma_storage_overlap_reports_each_half_open_byte_interval(self):
        region = {"id": "sram", "origin": 0x20000000, "size": 0x1000,
                  "engines": ["DMA1"], "security": "single", "alignment": 4}
        first = {"id": "one", "address": 0x20000000, "size": 16,
                 "payload_address": 0x20000100, "payload_bytes": 32,
                 "engine": "DMA1", "security": "single", "next": "two"}
        second = dict(first, id="two", address=0x20000110, payload_address=0x20000200, next=None)
        with self.assertRaisesRegex(configure.ConfigurationError, "overlap") as caught:
            dma_topology.resolve_descriptors([first, second], [region])
        details = caught.exception.details
        self.assertEqual(details["code"], "resource_conflict")
        self.assertEqual(details["unit"], "bytes")
        self.assertEqual([(x["owner"], x["source"], x["begin"], x["end"])
                          for x in details["claims"]],
                         [("one", "payload_address", 0x20000100, 0x20000120),
                          ("two", "address", 0x20000110, 0x20000120)])

    def test_dma_memory_regions_have_distinct_hardware_sources(self):
        left = {"id": "one", "origin": 0x20000000, "size": 0x1000,
                "engines": ["DMA1"], "security": "single", "alignment": 4}
        right = dict(left, id="two", origin=0x20000080)
        with self.assertRaisesRegex(configure.ConfigurationError, "Overlapping") as caught:
            dma_topology.resolve_descriptors([], [left, right])
        details = caught.exception.details
        self.assertEqual(details["code"], "resource_conflict")
        self.assertEqual(details["unit"], "bytes")
        self.assertEqual([x["owner"] for x in details["claims"]], ["one", "two"])

    def test_physical_ledger_keeps_original_dma_selectors_on_conflict(self):
        provider = SimpleNamespace(validate_dma_resource=lambda value: (1, 1, 5))
        _, rows, claim = resource_graph.resource_claims(provider)
        claim("dma:DMA1:stream1:channel5", "first", "receive", "rx")
        with self.assertRaisesRegex(configure.ConfigurationError, "Resource conflict") as caught:
            claim("dma:DMA1:stream1:channel6", "second", "send", "tx")
        self.assertEqual(caught.exception.details["resource"], "dma:DMA1:stream1")
        self.assertEqual([(x["source"], x["selector"]) for x in caught.exception.details["claims"]],
                         [("rx", "dma:DMA1:stream1:channel5"), ("tx", "dma:DMA1:stream1:channel6")])
        self.assertNotIn("selector", rows[0])
