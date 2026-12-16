"""Test SDK change admission and the committed, relocated consumer handoff."""

import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import tomllib
import unittest
from unittest.mock import patch

from scripts.ci import sdk_consumers
from tools.maintenance.consumer_profiles import consumer_plan


def load_packaging_tool(name):
    """Load the checkout even when the CMake wheel owns the cmake package."""
    path = sdk_consumers.ROOT / "cmake/package" / (name + ".py")
    spec = importlib.util.spec_from_file_location(name, path)
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    return tool


class SDKChangeTests(unittest.TestCase):
    def test_base_products_require_each_compiled_language_after_relocation(self):
        from scripts.ci.verification_reports import sdk_products
        from tools.evidence.common import file_identity
        from tools.maintenance import consumer_profiles

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            build = root / "native build"

            def product(name):
                path = build / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("{}" if name.endswith(".json") else name)
                return file_identity(path)

            inputs = {"resolved": product("nexus/generated/resolved.json"),
                      "compile_commands": product("compile_commands.json")}
            images = {lang: {"elf": product("bin/installed_" + lang)}
                      for lang in ("c", "cpp")}
            image = {"images": images, "inputs": inputs}
            entry = {"base_image": image}
            report = {"profile": {"packages": ["stm32f4"]}, "consumers": [entry]}
            rows = [{"name": "native", "scope": "native_executed"}]
            with patch.object(consumer_profiles, "consumer_plan",
                              return_value=consumer_plan()[:1]):
                sdk_products(root, report, rows)
                for wrong in ({}, {"base_image": {**image, "images": {"c": images["c"]}}},
                              {"base_image": {**image, "images": {
                                  "c": images["cpp"], "cpp": images["c"]}}},
                              {"base_image": {**image, "inputs": {
                                  **inputs, "compile_commands": inputs["resolved"]}}}):
                    with self.subTest(wrong=wrong), self.assertRaises(ValueError):
                        sdk_products(root, dict(report, consumers=[wrong]), rows)
                (build / "bin/installed_cpp").write_text("replacement")
                with self.assertRaises(ValueError):
                    sdk_products(root, report, rows)

    def test_private_edit_skips_but_shared_lock_and_unknown_expand(self):
        private = "soc/other/other_family/drivers/uart/uart.c"
        device = "components/devices/tmp117/src/tmp117.c"
        self.assertEqual(sdk_consumers.sdk_changes([private]), [])
        self.assertEqual(sdk_consumers.sdk_changes([private, device]), [device])
        for name in ("dependencies/toolchains.lock.json", "future/new.build",
                     "core/include/nexus/core.h", "soc/family/package.json"):
            self.assertIn(name, sdk_consumers.sdk_changes([private, name]))

    def test_installed_checkers_expand_a_device_change_to_the_full_sdk(self):
        package = load_packaging_tool("package_source_sdk")
        required = {"tools/nexus_tooling/__init__.py",
                    "tools/nexus_tooling/vendor_source.py",
                    "tools/nexus_tooling/vendor_import_identity.py"}
        self.assertTrue(required.issubset(package.default_source_files()))
        self.assertFalse(any(name.startswith("scripts/ci/") for name in package.default_source_files()))
        self.assert_shared_inputs(required)

    def test_build_environment_changes_require_the_full_sdk(self):
        setup = ".github/actions/setup-build/"
        self.assertEqual(sdk_consumers.sdk_changes([setup + "README.md"]), [])
        shared = {setup + name for name in ("action.yml", ".python-version", "future.lock")}
        self.assert_shared_inputs(shared)

    def assert_shared_inputs(self, inputs):
        verify_consumers = load_packaging_tool("verify_consumers")
        device = "components/devices/tmp117/src/tmp117.c"
        test_only = "scripts/ci/test_verify_vendor_source.py"
        self.assertEqual(sdk_consumers.sdk_changes([test_only]), [])
        full = consumer_plan(sdk_consumers.FULL_CONSUMER_PACKAGES)
        for name in sorted(inputs):
            with self.subTest(shared_input=name):
                self.assertEqual(sdk_consumers.sdk_changes([name]), [name])
                changed = sdk_consumers.sdk_changes([device, name, test_only])
                self.assertEqual(changed, sorted([name, device]))
                plan, _ = verify_consumers.consumers_for_changes(full, changed)
                self.assertEqual(plan, full)

    def test_private_behavior_tests_do_not_requalify_the_sdk(self):
        root = Path(__file__).resolve().parents[2]
        behavior = ("tests/behavior/core/atomic_native_test.cpp",
                    "tests/behavior/core/tests.cmake",
                    "tests/behavior/CMakeLists.txt")
        for name in behavior:
            with self.subTest(path=name):
                self.assertTrue((root / name).is_file())
                self.assertEqual(sdk_consumers.sdk_changes([name]), [])
        shared = ("tests/cmake/GooglePlan.cmake",
                  "core/include/nexus/core/status.h",
                  "tests/support/native/include/nexus/io/native/model.h",
                  "cmake/package/verification/io_evolution/native-time-pair.toml",
                  "tests/integration/assemblies/f407_pwm_adc/main.c")
        for name in shared:
            with self.subTest(path=name):
                self.assertTrue((root / name).is_file())
                self.assertEqual(sdk_consumers.sdk_changes([*behavior, name]), [name])
        for name in ("future/new.build", "tests/behavior/future.generator"):
            with self.subTest(path=name):
                self.assertEqual(sdk_consumers.sdk_changes([*behavior, name]), [name])

    def test_f103rb_service_admitted_only_with_its_package(self):
        f4 = consumer_plan()
        dual = consumer_plan(("stm32f1", "stm32f4"))
        f1 = consumer_plan(("stm32f1",), host_support=False)
        self.assertEqual(len(f1), 1)
        kind, profile = f1[0]
        self.assertEqual(kind, "services")
        self.assertEqual(profile.name, "f103rb family")
        self.assertEqual(profile.assembly, "f103rb-baremetal.toml")
        self.assertTrue(profile.arm)
        self.assertEqual(dual, f4 + f1)

    def test_full_sdk_exercises_each_exported_eeprom_family_and_native(self):
        from tools.maintenance.consumer_profiles import FULL_CONSUMER_PACKAGES

        def selected(packages, host):
            return [(profile.package, profile.part)
                    for kind, profile in consumer_plan(packages, host_support=host)
                    if kind == "at24c02"]

        expected = [("stm32f1", "STM32F103RBT6"), ("stm32f4", "STM32F407ZGT6"),
                    ("gd32f403", "GD32F403ZET6"), ("gd32f4xx", "GD32F470ZGT6")]
        self.assertEqual(selected(FULL_CONSUMER_PACKAGES, False), expected)
        self.assertEqual(selected(FULL_CONSUMER_PACKAGES, True),
                         expected + [("native", "NATIVE_MODEL")])
        for package, part in expected[2:]:
            with self.subTest(package=package):
                self.assertEqual(selected((package,), False), [(package, part)])

    def test_fresh_sdk_is_moved_and_revision_checked_before_consumption(self):
        with tempfile.TemporaryDirectory() as parent:
            root = Path(parent) / "checkout"
            root.mkdir()
            subprocess.run(["git", "init", "-q"], cwd=root, check=True)
            subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test@example.invalid",
                            "commit", "--allow-empty", "-qm", "SDK input"], cwd=root, check=True)
            head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root,
                                           text=True).strip()
            fixtures = Path(__file__).resolve().parents[2]
            for name in ("cmake/package/verification", "tests/integration"):
                for source in (fixtures / name).rglob("*.toml"):
                    target = root / source.relative_to(fixtures)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source, target)
            fake_head = [head]
            mismatch = {}
            actions = []

            def run(command, **options):
                actions.append(command)
                if "cmake/package/package_source_sdk.py" in command:
                    path = Path(command[command.index("--output") + 1]) / "share/nexus/src"
                    path.mkdir(parents=True)
                    profile = {
                        "packages": sorted(command[index + 1] for index, flag in enumerate(command)
                                           if flag == "--package") or ["stm32f4"],
                        "components": [command[index + 1] for index, flag in enumerate(command)
                                       if flag == "--component"],
                        "host_support": "--host-support" in command,
                        "backend": command[command.index("--backend") + 1],
                        **mismatch}
                    (path / ".nexus-source-sdk.json").write_text(json.dumps(
                        {"source_revision": fake_head[0], "publishable": True,
                         "source_dirty": False, "profile": profile}))
                if "cmake/package/verify_consumers.py" in command:
                    moved = Path(command[command.index("--prefix") + 1])
                    self.assertTrue((moved / "share/nexus/src/.nexus-source-sdk.json").is_file())
                    self.assertFalse(moved.with_name("export").exists())

            device = ["components/devices/tmp117/src/tmp117.c"]
            sdk_consumers.verify_checkout(root, head, device, Path(parent) / "report", run=run)
            self.assertIn("--changed-path", actions[-1])
            self.assertIn(device[0], actions[-1])
            self.assertFalse(any("--component" in call for call in actions[:2]))
            self.assertFalse(any("stm32f1" in call for call in actions))
            actions.clear()
            sdk_consumers.verify_checkout(root, head, None, Path(parent) / "full", run=run)
            extra = [call for call in actions if "--family" in call]
            self.assertEqual([call[call.index("--family") + 1] for call in extra],
                             ["stm32f1", "gd32f403", "gd32f4xx"])
            for call in extra:
                self.assertEqual(call[call.index("--backend") + 1], "baremetal")
            publisher, = [call for call in actions if "cmake/package/package_source_sdk.py" in call]
            self.assertEqual([publisher[index + 1] for index, flag in enumerate(publisher)
                              if flag == "--package"], ["stm32f1", "stm32f4", "gd32f403", "gd32f4xx"])
            self.assertIn("--archive", actions[-1])
            required = {"mcuboot", "mqtt", "network", "network-loaned-rx",
                        "st-usb-device", "st-usb-host", "tls"}
            consumers = (Path(__file__).resolve().parents[2] /
                         "cmake/package/verification/common_components")
            for scenario in ("common_components", "smart_components"):
                for assembly in ("native.toml", "f407.toml"):
                    path = consumers.parent / scenario / assembly
                    required.update(tomllib.loads(path.read_text())["components"])
            path = consumers.parent / "mcuboot_swap/assembly.toml"
            required.update(tomllib.loads(path.read_text())["components"])
            for call in (call for call in actions[:-1] if "--family" not in call):
                components = {call[index + 1] for index, item in enumerate(call)
                              if item == "--component"}
                self.assertEqual(components, required)
            # Read this checkout's authored selection, not this test module's
            # source root or every supplier retained in the catalogue.
            for assembly in ("native.toml", "f407.toml"):
                path = (root / "cmake/package/verification/smart_components" /
                        assembly)
                path.write_text(path.read_text().replace(
                    '"lsm6dsox"', '"cia402"'))
            actions.clear()
            sdk_consumers.verify_checkout(root, head, None,
                                         Path(parent) / "changed", run=run)
            for call in (call for call in actions[:-1] if "--family" not in call):
                components = {call[index + 1] for index, item in enumerate(call)
                              if item == "--component"}
                self.assertEqual(components,
                                 required - {"lsm6dsox"} | {"cia402"})
            for mismatch in ({"packages": ["stm32f1", "stm32f4"]},
                             {"host_support": False}, {"components": []},
                             {"backend": "baremetal"}):
                actions.clear()
                with self.subTest(mismatch=mismatch), self.assertRaisesRegex(ValueError, "profile"):
                    sdk_consumers.verify_checkout(root, head, None, Path(parent) / "bad", run=run)
                self.assertFalse(any("cmake/package/verify_consumers.py" in call for call in actions))
            mismatch.clear()
            actions.clear()
            fake_head[0] = "c" * 40
            with self.assertRaisesRegex(ValueError, "revision"):
                sdk_consumers.verify_checkout(root, head, device, Path(parent) / "bad", run=run)
            self.assertFalse(any("cmake/package/verify_consumers.py" in call for call in actions))

    def test_repository_ci_uses_exact_change_identity_and_fresh_export(self):
        import yaml
        root = Path(__file__).resolve().parents[2]
        jobs = yaml.safe_load((root / ".github/workflows/enterprise-tools.yml").read_text())["jobs"]
        steps = jobs["sdk-consumers"]["steps"]
        self.assertIn("github.event.pull_request.head.sha", steps[0]["with"]["ref"])
        commands = "\n".join(step.get("run", "") for step in steps)
        self.assertIn("scripts/ci/sdk_consumers.py", commands)
        self.assertIn("--plan", commands)
        self.assertIn("--output build/quality/sdk-consumers", commands)
        export, = [s for s in steps if "--output build/quality/sdk-consumers" in s.get("run", "")]
        self.assertEqual(export.get("env", {}).get("NEXUS_BUILD_JOBS"), "4")
        evidence, = [step for step in steps if step.get("id") == "evidence"]
        upload = evidence["with"]["path"].splitlines()
        self.assertIn("build/quality/robot/evidence/**", upload)
        self.assertEqual(jobs["sdk-consumers"]["env"]["NEXUS_SDK_ALL"], "true")
        self.assertIn("scripts/ci/robot_consumer.py", commands)
        self.assertEqual(sdk_consumers.sdk_changes(["scripts/ci/robot_consumer.py"]),
                         ["scripts/ci/robot_consumer.py"])
        self.assertIn("build/quality/sdk-consumers/nexus-source-sdk-*.tar.gz", upload)
        self.assertIn("build/quality/sdk-consumers/* build/bin/*", upload)
