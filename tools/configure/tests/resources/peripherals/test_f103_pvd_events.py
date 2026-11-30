"""Bind the reviewed F103RB PVD vector only to interrupt events."""
from pathlib import Path
import unittest

from tools.configure.configure import resolve_ir


ROOT = Path(__file__).resolve().parents[5]
FIXTURE = ROOT / "tests/integration/assemblies/stm32f1_pvd"


class F103PvdEventsTests(unittest.TestCase):
    def test_run_events_bind_irq_one_and_poll_has_no_vector(self):
        poll, = resolve_ir(FIXTURE / "rb.toml", ROOT).controllers
        interrupt, = resolve_ir(FIXTURE / "rb-events.toml", ROOT).controllers
        self.assertEqual(poll.integration.vector_bindings, ())
        irq, = interrupt.integration.vector_bindings
        self.assertEqual((interrupt.mode, irq.irq, irq.handler, irq.number),
                         ("pvd-events", "PVD_IRQn", "PVD_IRQHandler", 1))
        resources = {claim.key for claim in interrupt.integration.resources}
        self.assertLessEqual({"exti:line:16", "pwr:control", "irq:PVD"},
                             resources)
        self.assertEqual(interrupt.options.event_capacity, 2)
        self.assertFalse(interrupt.options.irq.calls_os)
