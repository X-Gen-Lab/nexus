"""Round-trip the selected outputs and compare actual old and new target closures."""

from pathlib import Path
import tarfile
import tempfile
import unittest

from scripts.ci import assembly_evidence as evidence


class BundleTests(unittest.TestCase):
    def test_shadow_compares_qualified_cases_independently_of_worker_placement(self):
        from scripts.ci import assembly_chunks as chunks, verification
        from tools.evidence.common import atomic_json, digest

        source = "drivers/drive.c"
        change = dict(path=source, old="drivers", new="drivers",
                      before=["100644", "blob", "1" * 40], after=["100644", "blob", "2" * 40])
        first, second = [chunks.Case(name, "", "build/" + name, [["compile", name]], ("output",))
                         for name in ("drive", "aux")]

        def snapshot(directory, base, checkout, groups, *, mismatch=False, history=True,
                     extra=None, profile="arm"):
            reports = "assembly-results/observed.json"
            rows = [dict(row, revision="checkout", reports=[reports])
                    for row in chunks.contracts(groups)]
            origin = dict(checkout=checkout, base=base, run_id=checkout, attempt="1")
            plan = dict(source=origin, impact=dict(changes=[change], history_verified=history),
                        obligations=rows,
                        not_applicable={})
            atomic_json(directory / "plan.json", plan)
            receipts = []
            for i, row in enumerate(rows, 1):
                path = directory / ("assemblies-" + row["id"]) / reports
                images = {}
                for case in row["cases"]:
                    name = case["name"]
                    unit = dict(target=name, inputs=[f"drivers/{name}.c"])
                    contexts = {name: unit}
                    if extra == name:
                        contexts["shared"] = dict(target="bus", inputs=["drivers/bus.c"])
                    images[name] = dict(contexts=contexts, profile=profile,
                                        assembly=name, dependencies={name: []})
                atomic_json(path, dict(schema=1, source=checkout, chunk=row["id"], images=images,
                                       assembly="0" * 64 if mismatch else row["assembly"]))
                receipts.append(verification.result(row, origin, verification.digest(plan),
                                                    str(i), f"{i:064x}", {reports: digest(path)}))
            atomic_json(directory / "summary.json", verification.aggregate(plan, receipts))

        with tempfile.TemporaryDirectory() as tmp:
            before, after = Path(tmp) / "before", Path(tmp) / "after"
            snapshot(before, "1" * 40, "2" * 40, {"all": [first, second]})
            snapshot(after, "2" * 40, "3" * 40, {"left": [second], "right": [first]})
            self.assertEqual(evidence.shadow(before, after).get("images"), ["drive"])
            for case in ("drive", "aux"):
                with self.subTest(case=case):
                    snapshot(after, "2" * 40, "3" * 40, {"all": [first, second]}, extra=case)
                    report = evidence.shadow(before, after)
                    self.assertTrue(report["full"])
                    self.assertEqual(report["comparison"], "missed")
                    self.assertEqual(report["missed_contexts"],
                                     [{"image": case, "context": "shared"}])
            for flaw in (dict(history=False), dict(history=None), dict(profile="other")):
                with self.subTest(flaw=flaw):
                    snapshot(after, "2" * 40, "3" * 40, {"all": [first, second]}, **flaw)
                    report = evidence.shadow(before, after)
                    self.assertTrue(report["full"])
                    self.assertEqual(report["comparison"], "unavailable")
                    self.assertNotIn("missed_contexts", report)
            snapshot(after, "2" * 40, "3" * 40, {"all": [first, second]}, mismatch=True)
            self.assertTrue(evidence.shadow(before, after)["full"])
            altered = chunks.Case("drive", "", "build/drive", [["other"]], ("output",))
            snapshot(after, "2" * 40, "3" * 40, {"all": [altered, second]})
            self.assertTrue(evidence.shadow(before, after)["full"])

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
            def image(identity, target, source):
                unit = dict(target=target, inputs=[source])
                return dict(contexts={identity: unit}, profile="arm", assembly="f4",
                            dependencies={target: []})

            return {"schema": 1, "images": {
                "image": image("old", "drive", file),
                "other": image("aux", "spi", "drivers/spi.c"),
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

    def test_shadow_counts_changed_contexts_per_image_in_both_directions(self):
        source = "drivers/drive.c"
        change = dict(path=source, old="drivers", new="drivers",
                      before=["100644", "blob", "1" * 40], after=["100644", "blob", "2" * 40])

        def image(identity):
            contexts = {"base": dict(target="spi", inputs=["drivers/spi.c"]),
                        identity: dict(target="drive", inputs=[source])}
            return dict(contexts=contexts, profile="arm", assembly="f4",
                        dependencies={"drive": ["spi"]})

        before = dict(schema=1, images={"one": image("old"), "two": image("old")})
        after = dict(schema=1, images={"one": image("new"), "two": image("new")})
        for key in ("profile", "assembly", "dependencies"):
            incomplete = image("old")
            del incomplete[key]
            graph = dict(schema=1, images={"one": incomplete})
            with self.subTest(missing=key):
                self.assertEqual(evidence.affected([change], graph, graph)["comparison"],
                                 "unavailable")
        reported = evidence.affected([change], before, after)
        self.assertFalse(reported["full"])
        self.assertEqual(reported["comparison"], "covered")
        self.assertEqual(reported["changed_contexts"], 4)
        self.assertEqual(reported["missed_contexts"], [])
        before["images"]["two"]["contexts"]["lost"] = dict(target="other", inputs=["other.c"])
        missed = evidence.affected([change], before, after)
        self.assertTrue(missed["full"])
        self.assertEqual(missed["missed_contexts"], [{"image": "two", "context": "lost"}])
        shared = evidence.affected([change, dict(change, path="public.h")], before, after)
        self.assertTrue(shared["full"])
        self.assertEqual(shared["comparison"], "full")
        self.assertNotIn("missed_contexts", shared)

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
