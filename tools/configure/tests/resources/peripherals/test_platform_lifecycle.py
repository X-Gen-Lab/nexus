"""Default bindings connect typed owners to the handwritten platform engine."""
from dataclasses import replace
import unittest

from tools.configure import configure, runtime_power
from tools.configure.generation import bindings
from tools.configure.generation.calls import DirectCall
from tools.configure.providers import controller_constructions
from tools.configure.providers.common import ConfigurationError
from tools.configure.tests.native_fixture import native_fixture


def emit_with_owner(result, **changes):
    """Alter one actual provider construction at the binding input boundary."""
    owner, = result.controllers
    construction = controller_constructions(result)[owner.id]
    return bindings.emit(result, constructions={
        owner.id: replace(construction, **changes)})[1]


class PlatformLifecycleEmissionTests(unittest.TestCase):
    def resolve(self, relative):
        assembly = configure.ROOT / relative
        return configure.resolve_ir(
            assembly, test_support=native_fixture(assembly))

    def test_default_native_and_f4_use_one_handwritten_coordinator(self):
        for relative in (
                "tests/support/native/assemblies/native-gpio.toml",
                "tools/configure/assemblies/qiming-baremetal.toml",
                "tests/integration/assemblies/multi_controller_assembly/stm32-zg.toml"):
            with self.subTest(assembly=relative):
                header, source = bindings.emit(self.resolve(relative))
                self.assertIn('"nexus/platform/lifecycle.h"', header)
                self.assertIn('"platform_lifecycle_impl.h"', source)
                self.assertEqual(source.count("nx_platform_enter_local("), 4)
                self.assertEqual(source.count("nx_platform_leave_local("), 4)
                for mode in ("false", "true", "NX_PLATFORM_STOPPING",
                             "NX_PLATFORM_SUSPENDING"):
                    self.assertEqual(source.count(
                        f"&s_nx_platform_identity, {mode});"), 2)
                self.assertIn("nx_platform_suspend(void)", header)
                self.assertIn("nx_platform_resume(void)", header)
                self.assertIn("static nx_platform_lifecycle_state_t "
                              "s_nx_platform_lifecycle;", source)
                self.assertNotIn("nx_platform_start_impl", source)
                self.assertNotIn("nx_platform_stop_impl", source)
                self.assertNotIn("s_nx_platform_initialized", source)
                self.assertNotIn("s_nx_platform_started", source)
                self.assertNotIn("diagnostic->", source)
                self.assertNotIn("for (", source)
                self.assertNotIn("while (", source)

    def test_ready_observes_the_same_c_lifecycle_as_the_fixed_plan(self):
        header, source = bindings.emit(self.resolve(
            "tests/support/native/assemblies/native-gpio.toml"))
        self.assertIn("bool nx_platform_ready(void);", header)
        self.assertIn("return nx_platform_lifecycle_ready("
                      "&s_nx_platform_lifecycle);", source)

    def test_f1_checks_the_restored_system_before_controller_resume(self):
        source = bindings.emit(self.resolve(
            "boards/stm32f103rb_nucleo/assemblies/minimal.toml"))[1]
        resume = source.split("nx_platform_resources_resume(void)", 1)[1]
        self.assertIn("return nx_stm32f1_platform_resources_resume(",
                      resume.split("}", 1)[0])

    def test_retained_failure_policy_is_static_dispatch_metadata(self):
        result = self.resolve(
            "tests/support/native/assemblies/native-gpio.toml")
        original = controller_constructions(result)[result.controllers[0].id]
        for retained in (False, True):
            with self.subTest(retained=retained):
                source = emit_with_owner(result, retain_on_failed_init=retained)
                self.assertIn("(nx_lifecycle_acquisition_t){ "
                              + original.initialize.render() + ", "
                              + str(retained).lower() + " }", source)

    def test_admission_is_a_fixed_direct_call_in_its_physical_case(self):
        result = self.resolve(
            "tests/support/native/assemblies/native-gpio.toml")
        source = emit_with_owner(result, admission=(DirectCall("nx_probe_admit"),))
        admission = source[source.index("nx_platform_admit(size_t index)"):]
        self.assertIn("case 0u:", admission)
        self.assertIn("return nx_probe_admit();", admission)
        self.assertNotIn("result.primary", admission)

    def test_permanent_effects_are_a_plan_constant(self):
        result = self.resolve(
            "tests/support/native/assemblies/native-gpio.toml")
        source = emit_with_owner(result, pre_c_effects=True)
        self.assertIn(".permanent_effects = true", source)
        self.assertNotIn("remaining_effects |=", source)

    def test_empty_native_plan_has_no_dummy_controller_storage(self):
        source = bindings.emit(self.resolve(
            "tests/support/native/assemblies/native-empty.toml"))[1]
        self.assertIn(".controller_count = 0u", source)
        self.assertIn(".ordinals = NULL", source)
        self.assertNotIn("s_nx_platform_ordinals[]", source)

    def test_rtc_suspend_preserves_autonomous_owner_in_fixed_dispatch(self):
        result = self.resolve(
            "boards/stm32f407zg_qiming_core/assemblies/rtc-adopt.toml")
        source = bindings.emit(result)[1]
        self.assertIn("nx_stm32_rtc_suspend(&s_nx_port_calendar)", source)
        self.assertIn("nx_stm32_rtc_resume(&s_nx_port_calendar)", source)
        self.assertIn(".suspend = nx_platform_suspend_controller", source)
        self.assertIn(".resume = nx_platform_resume_controller", source)

    def test_runtime_power_still_rejects_unmaintained_provider(self):
        result = self.resolve(
            "tools/configure/assemblies/qiming-baremetal.toml")
        with self.assertRaisesRegex(ConfigurationError,
                                    "no maintained lifecycle"):
            runtime_power.resolve({"mode": "fixed-run",
                                   "controllers": [result.controllers[0].id]},
                                  result)


if __name__ == "__main__":
    unittest.main()
