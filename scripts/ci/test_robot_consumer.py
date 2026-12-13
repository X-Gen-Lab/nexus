"""Check the external robot workspace's failure and evidence boundaries."""
import io
import json
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import threading
import unittest
from unittest.mock import patch

from scripts.ci import robot_consumer as robot


class RobotConsumerTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def test_failure_does_not_cancel_or_relabel_the_other_node(self):
        barrier = threading.Barrier(2, timeout=12)

        def build(name, directory, log):
            barrier.wait()
            log.run([sys.executable, "-I", "-c",
                     "import sys; print(sys.argv[1]); sys.exit(int(sys.argv[2]))",
                     name, "7" if name == "chassis" else "0"], directory)
            return {"result": name}

        evidence = self.root / "evidence"
        evidence.mkdir()
        nodes = robot.run_nodes(self.root, evidence, ("power", "chassis"), 2, build)
        self.assertEqual([x["status"] for x in nodes], ["passed", "failed"])
        self.assertEqual(nodes[0]["result"], "power")
        self.assertNotIn("result", nodes[1])
        for item, status in zip(nodes, (0, 7)):
            path = evidence / item["name"]
            self.assertEqual(json.loads((path / "result.json").read_bytes()), item)
            command, = item["commands"]
            receipt = evidence / command["receipt"]
            result = json.loads(receipt.read_bytes())
            self.assertEqual(result["exit_code"], status)
            self.assertEqual(Path(result["cwd"]), self.root / item["name"])
            self.assertEqual(receipt.with_name("stdout.txt").read_text().strip(), item["name"])
            self.assertTrue(result["withdrawal_complete"])
        self.assertNotEqual(nodes[0]["commands"], nodes[1]["commands"])

    def test_failed_configuration_keeps_the_selected_product_inputs(self):
        evidence = self.root / "evidence"
        evidence.mkdir()

        def configure(name, directory, log):
            return robot.verify_node(name, directory, log, self.root / "nx",
                                     self.root / "sdk", "2" * 40)

        with patch.object(robot.Commands, "run", side_effect=ValueError("setup failed")):
            node, = robot.run_nodes(self.root, evidence, ["power-native"], 1, configure)
        self.assertEqual(node["status"], "failed")
        self.assertEqual(node["error"], "setup failed")
        for name in ("power.c", "node.c", "node.h", "scenario.c", "assembly.toml"):
            source = self.root / "power-native/source" / name
            self.assertEqual(node["inputs"][name], robot.file_identity(source)["sha256"])

    def test_prior_results_are_never_reused(self):
        output = self.root / "prior"
        output.mkdir()
        old = output / "verification.json"
        old.write_text("prior")
        with self.assertRaises(FileExistsError):
            robot.workspace(output)
        self.assertEqual(old.read_text(), "prior")

    def test_archive_members_cannot_override_or_redirect_an_export(self):
        for variant in ("duplicate", "link", "parent", "second-root"):
            with self.subTest(variant=variant):
                archive = self.root / (variant + ".tar.gz")
                with tarfile.open(archive, "w:gz") as stream:
                    for name in ("nexus-source-sdk-1.0.0/a",
                                 {"duplicate": "nexus-source-sdk-1.0.0/a",
                                  "link": "nexus-source-sdk-1.0.0/b",
                                  "parent": "nexus-source-sdk-1.0.0/../escape",
                                  "second-root": "other/b"}[variant]):
                        info = tarfile.TarInfo(name)
                        if variant == "link" and name.endswith("/b"):
                            info.type = tarfile.SYMTYPE
                            info.linkname = "a"
                        info.size = 0
                        stream.addfile(info, io.BytesIO())
                dest = self.root / variant
                with self.assertRaisesRegex(ValueError, "archive member"):
                    robot.unpack_sdk(archive, dest)
                self.assertFalse((self.root / "escape").exists())

    def test_include_injection_and_package_search_paths_are_not_inherited(self):
        names = ("PYTHONPATH", "PYTHONHOME", "CPATH", "CPLUS_INCLUDE_PATH",
                 "GIT_DIR", "GIT_INDEX_FILE", "C_INCLUDE_PATH", "CMAKE_PREFIX_PATH", "CMAKE_TOOLCHAIN_FILE",
                 "Nexus_ROOT", "Nexus_DIR", "CFLAGS", "CXXFLAGS", "LDFLAGS")
        with patch.dict(os.environ, {key: "checkout" for key in names}):
            env = robot.consumer_environment()
        self.assertTrue(set(names).isdisjoint(env))
        self.assertEqual(env["PIP_NO_INDEX"], "1")
        self.assertEqual(env["NEXUS_BUILD_JOBS"], "1")

    def test_failed_command_has_an_independent_aggregate_and_no_false_success(self):
        with patch.object(robot, "install", side_effect=ValueError("bad input")):
            wheel = self.root / "nexus.whl"
            archive = self.root / "sdk.tar.gz"
            wheel.write_bytes(b"wrong wheel")
            archive.write_bytes(b"wrong archive")
            output = self.root / "external"
            status = robot.main(["--sdk-archive", str(archive), "--wheel", str(wheel),
                                 "--expected-revision", "1" * 40, "--output", str(output)])
        self.assertEqual(status, 1)
        report = json.loads((output / "evidence/verification.json").read_bytes())
        self.assertEqual((report["status"], report["error"]), ("failed", "bad input"))
        self.assertEqual(report["nodes"], [])

    def test_gpio_is_the_only_added_feature_in_the_real_image_graph(self):
        uart = {"nexus_io_uart": ["io/src/api/uart.c"]}
        pair = {**uart, "nexus_io_gpio": ["io/src/api/gpio.c"],
                "provider": ["soc/family/drivers/gpio/init.c"]}
        self.assertEqual(len(robot.gpio_delta(uart, pair)), 2)
        with self.assertRaisesRegex(ValueError, "GPIO"):
            robot.gpio_delta(uart, {**pair, "other": ["io/src/api/spi.c"]})
        with self.assertRaisesRegex(ValueError, "GPIO"):
            robot.gpio_delta(uart, {"nexus_io_gpio": ["io/src/api/gpio.c"]})

    def test_actual_dependency_graph_excludes_unselected_sources(self):
        graph = {"targets": {"app": {}}, "compilations": [
            {"source": "/sdk/io/src/api/uart.c"}], "link_inputs": []}
        robot.check_closure(graph)
        graph["compilations"].append({"source": "/sdk/components/protocols/network/src/port.c"})
        with self.assertRaisesRegex(ValueError, "unselected"):
            robot.check_closure(graph)
        graph["compilations"].pop()
        graph["link_inputs"].append({"path": "/build/libnexus_lvgl.a"})
        with self.assertRaisesRegex(ValueError, "unselected"):
            robot.check_closure(graph)

    def test_workspace_label_cannot_reject_a_selected_uart_unit(self):
        sdk = Path("/external/network/relocated SDK/share/nexus/src")
        graph = {"targets": {"app": {}}, "compilations": [
            {"source": str(sdk / "io/src/api/uart.c")}], "link_inputs": []}
        robot.check_closure(graph, sdk)
        graph["compilations"].append({"source": str(sdk / "components/network/port.c")})
        with self.assertRaisesRegex(ValueError, "unselected"):
            robot.check_closure(graph, sdk)

    def test_retained_binary_is_bound_to_bytes_and_original_label(self):
        path = self.root / "node.elf"
        path.write_bytes(b"image")
        record = {**robot.file_identity(path), "path": "/original/bin/node.elf"}
        robot.check_file(path, record, record["path"])
        with self.assertRaises(ValueError):
            robot.check_file(path, record, "/other/bin/node.elf")
        path.write_bytes(b"other")
        with self.assertRaises(ValueError):
            robot.check_file(path, record, record["path"])

    def test_case_output_alone_cannot_prove_native_execution(self):
        executable = "/original/bin/power"
        command = [executable, *robot.COMMANDS["power"]]
        robot.check_native("power", executable, command, robot.OBSERVATIONS)
        for argv, lines in ((["other"], robot.OBSERVATIONS), (command, robot.OBSERVATIONS[:-1])):
            with self.subTest(argv=argv), self.assertRaises(ValueError):
                robot.check_native("power", executable, argv, lines)

    def test_relocated_headers_are_limited_to_the_selected_unit(self):
        sdk = self.root / "relocated SDK"
        header = sdk / "tests/support/native/include"
        row = dict(file="scenario.c", command='cc -I"' + header.as_posix() + '"')
        folder = robot.PurePosixPath(sdk.as_posix())
        robot.application_includes(row, folder / "build", folder / "source", folder)
        with self.assertRaisesRegex(ValueError, "include"):
            robot.application_includes({**row, "file": "node.c"}, folder / "build",
                                       folder / "source", folder)


if __name__ == "__main__":
    unittest.main()
