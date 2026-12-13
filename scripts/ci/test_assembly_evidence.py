"""Round-trip the selected outputs and compare actual old and new target closures."""

from pathlib import Path
import tarfile
import tempfile
import unittest

from scripts.ci import assembly_evidence as evidence


class BundleTests(unittest.TestCase):
    def test_round_trip_and_only_explicit_roots(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            case = root / "case"
            directory = case / ".cmake/api/v1/reply"
            directory.mkdir(parents=True)
            data = directory / ("target-" + "c" * 108 + ".json")
            data.write_bytes(b"context")
            (root / "unrelated").write_bytes(b"do not include")
            output = root / "archive.tgz"
            summary = evidence.pack(root, [case], output)
            self.assertEqual(summary["count"], 1)
            with tarfile.open(output) as tar:
                self.assertEqual(tar.getnames(), [data.relative_to(root).as_posix()])
                self.assertEqual(tar.extractfile(tar.getnames()[0]).read(), b"context")
            with self.assertRaises(ValueError):
                evidence.pack(root, [case], output)
            copy = root / "copy.tgz"
            evidence.pack(root, [case], copy)
            self.assertEqual(output.read_bytes(), copy.read_bytes())

    def test_duplicate_and_outside_inputs_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "build"
            case = root / "case"
            case.mkdir(parents=True)
            (case / "result").write_bytes(b"content")
            for selected in ([case, case], [root.parent], [root / "missing"], []):
                with self.subTest(selected=selected), self.assertRaises(ValueError):
                    evidence.pack(root, selected, root / "bundle.tgz")
                self.assertFalse((root / "bundle.tgz").exists())

    def test_observed_contexts_never_exclude_an_old_owner(self):
        def graph(file):
            return {"schema": 1, "images": {
                "image": {"contexts": {"old": {"target": "drive", "inputs": [file]}}},
                "other": {"contexts": {"aux": {"target": "spi", "inputs": ["drivers/spi.c"]}}},
            }}
        before = graph("drivers/drive.c")
        after = graph("drivers/brake.c")
        for file in ("drivers/drive.c", "drivers/brake.c"):
            row = dict(path=file, old="drivers", new="drivers",
                       before=["100644", "blob", "1" * 40], after=["100644", "blob", "2" * 40])
            report = evidence.affected([row], before, after)
            self.assertEqual(report["images"], ["image"])
            self.assertEqual(report["targets"], ["drive"])
            self.assertEqual(report["contexts"], ["old"])
            self.assertTrue(report["shadow"])
            for opaque in (None, {}, {"schema": 2}, {"schema": 1, "images": {}}):
                self.assertTrue(evidence.affected([row], opaque, after)["full"])
            for unknown in ({"old": None}, {"path": "unknown.c"}, {"path": "public.h"},
                            {"path": "tools/gen.py"}, {"path": "core/src/time.c"}):
                self.assertTrue(evidence.affected([{**row, **unknown}], before, after)["full"])

    def test_published_job_keeps_failed_attempts_and_a_verified_bundle(self):
        import yaml
        workflow = Path(__file__).resolve().parents[2] / ".github/workflows/build-matrix.yml"
        jobs = yaml.load(workflow.read_bytes(), Loader=yaml.BaseLoader)["jobs"]
        steps = jobs["assemblies"]["steps"]
        pack, = [s for s in steps if s.get("id") == "bundle"]
        self.assertIn("assembly_evidence.py", pack["run"])
        upload, = [s for s in steps if s.get("id") == "evidence"]
        self.assertIn("assembly-evidence.tgz", upload["with"]["path"])
        self.assertIn("steps.bundle.outcome", upload["with"]["path"])
        self.assertIn("matrix.paths", upload["with"]["path"])
        self.assertEqual(upload["if"], "always()")

    def test_shadow_cli_defaults_to_full_without_both_checked_execution_sets(self):
        from tools.evidence.common import atomic_json
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            previous = path / "before"
            current = path / "after"
            atomic_json(current / "plan.json", {"source": {"base": "1" * 40, "checkout": "2" * 40},
                                               "impact": {"changes": []}})
            for other in (previous, current):
                report = evidence.shadow(other, current)
                self.assertTrue(report["full"])
                self.assertTrue(report["shadow"])
                self.assertIn("reason", report)
