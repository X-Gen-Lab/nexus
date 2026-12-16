"""Reject nominally green target reports that did not settle the matrix."""

from pathlib import Path
import tempfile
import unittest

from scripts.ci import verification_reports as reports
from tools.evidence.common import digest


class ArmReports(unittest.TestCase):
    def test_detail_expands_each_target_and_negative_probe(self):
        from scripts.ci import verification, verification_inventory
        rows = [item for item in verification.obligations(verification.ROOT)
                if item["id"] in ("arch", "os-security", "threadx")]
        catalog = verification_inventory.inventory(verification.ROOT, rows, detailed=True)
        actual = [name for group in catalog.values() for name in group["instances"]]
        for row in rows:
            for report in row["reports"]:
                self.assertTrue(any(f"report/{report}/positive/" in name for name in actual))
        self.assertIn("report/stm32-memory/report.json/negative/budget_tamper", actual)
        self.assertIn("report/os-mpu/mpu-matrix.json/negative/missing-idle-provider", actual)

    def test_no_worker_can_pass_empty_or_failed_variants(self):
        for kind, scope in reports.ARM_SCOPES.items():
            raw = dict(status="passed", physical_status="not_executed", scope=scope,
                       kind=scope, variants=[], rows=[], profiles=[],
                       commands=[dict(argv=[], returncode=1)])
            with self.subTest(kind=kind), self.assertRaises(ValueError):
                reports.check_arm(kind + "/report.json", raw)

    def test_threadx_contract_reconciles_declared_rejection_and_commands(self):
        from scripts.ci.qualification import arm

        relative = "os-threadx/report.json"
        identities = arm.instances(relative)
        self.assertIn("report/os-threadx/report.json/negative/qiming-external-missing", identities)
        data = dict(kind=reports.ARM_SCOPES["os-threadx"], status="passed",
                    physical_status="not_executed", source_inputs_stable=True,
                    variants=[], expected_rejections=[], commands=[])
        from scripts.ci import os_threadx
        for variant in os_threadx.matrix():
            name = variant["name"]
            if variant["rejection"]:
                data["expected_rejections"].append(dict(
                    **variant, physical_status="not_executed", qualifies_positive_link=False,
                    status="expected_rejection_observed"))
                labels = ["configure", "expected-rejection"]
            else:
                data["variants"].append(dict(**variant, physical_status="not_executed",
                                             status="arm_link_passed"))
                labels = ["configure", "build", "symbols", "tick-entry"]
                if variant["port"] == "cortex_m3":
                    labels.extend(["stack-entry", "context-restore"])
            for label in labels:
                i = len(data["commands"])
                command = dict(returncode=int(label == "expected-rejection"),
                               argv=["cmake", "--build", name + "/build"], cwd="/tmp")
                for stream in ("stdout", "stderr"):
                    path = f"/out/{i:03}-{name}-{label}.{stream}"
                    command[stream] = dict(bytes=4, sha256="1" * 64, path=path)
                data["commands"].append(command)
        reports.check_arm(relative, data)
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            for command in data["commands"]:
                for stream in ("stdout", "stderr"):
                    log = folder / Path(command[stream]["path"]).name
                    log.write_bytes(b"raw")
                    command[stream] = arm.arch_compile.digest(log)
            with self.assertRaises(ValueError):
                reports.check_arm(relative, data, directory=folder)
        for item, field, value in (
                (data, "variants", data["variants"][:-1]),
                (data, "expected_rejections", []),
                (data["expected_rejections"][0], "qualifies_positive_link", True),
                (data["variants"][0], "name", data["variants"][1]["name"]),
                (data["variants"][1], "status", "skipped"),
                (data["variants"][1], "mask", "unknown"),
                (data["commands"][0], "returncode", 1),
                (data["commands"][0], "returncode", False),
                (data["commands"][0], "argv", []),
                (data["commands"][1], "argv", ["cmake", "--build", "other/build"]),
                (next(c for c in data["commands"] if c["returncode"]), "argv", ["cmake"]),
                (data, "commands", data["commands"][:-1]),
                (data, "commands", data["commands"] + data["commands"][:1]),
                (next(c for c in data["commands"] if c["returncode"]), "returncode", 0)):
            with self.subTest(field=field):
                saved = item[field]
                item[field] = value
                with self.assertRaises(ValueError):
                    reports.check_arm(relative, data)
                item[field] = saved

    def test_cache_probe_requires_its_own_intact_object_and_dependencies(self):
        from scripts.ci.qualification.arm import arch_compile
        data = dict(scope=reports.ARM_SCOPES["cache-control"], physical_status="not_executed",
                    status="passed", profiles=[], commands=[])
        names = ["cortex-m7-" + option + "-reviewed" for option in ("O0", "Os", "O2")]
        names += [cpu + "-O2-absent" for cpu in arch_compile.PROFILES]
        labels = ["gcc-version", "nm-version", "objdump-version", "readelf-version"]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()

            def record(name):
                path = folder / name
                path.write_bytes(b"raw")
                return arch_compile.digest(path)

            def check():
                reports.check_arm("cache-control/report.json", data, directory=folder)

            for name in names:
                data["profiles"].append(dict(name=name, status="passed", object=record(name + ".o"),
                                             dependencies=record(name + ".d")))
                labels.extend(name + "-" + step for step in ("compile", "undefined", "exports", "disassembly"))
            for i, label in enumerate(labels):
                data["commands"].append(dict(argv=["compiler"], cwd=tmp, returncode=0,
                                             stdout=record(f"{i:03}-{label}.stdout"),
                                             stderr=record(f"{i:03}-{label}.stderr")))
            check()
            row, other = data["profiles"][:2]
            saved = row.pop("dependencies")
            with self.assertRaises(ValueError):
                check()
            row["dependencies"] = saved
            obj = row["object"]
            row["object"] = other["object"]
            with self.assertRaises(ValueError):
                check()
            row["object"] = obj
            Path(obj["path"]).write_bytes(b"bad")
            with self.assertRaises(ValueError):
                check()
            Path(obj["path"]).unlink()
            with self.assertRaises(ValueError):
                check()

    def test_transcripts_are_not_accepted_from_another_run(self):
        from scripts.ci.qualification.arm import check_commands
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            row = dict(returncode=0, argv=["compiler", "-c"], cwd=path)
            for stream in ("stdout", "stderr"):
                log = folder / ("000-compile." + stream)
                log.write_bytes(b"raw")
                row[stream] = dict(bytes=3, sha256=digest(log), path=str(log))
            check_commands([row], {"compile": 0}, folder)
            log.write_bytes(b"bad")
            with self.assertRaises(ValueError):
                check_commands([row], {"compile": 0}, folder)

    def test_silent_compiler_keeps_both_empty_transcripts(self):
        import sys
        from scripts.ci.qualification.arm import arch_compile, check_commands
        with tempfile.TemporaryDirectory() as path:
            recorder = arch_compile.Recorder(Path(path))
            recorder.execute([sys.executable, "-B", "-c", "pass"], "compile")
            check_commands(recorder.commands, {"compile": 0}, recorder.output)
