"""Use real Git objects on both sides and retain failures in shadow comparisons."""

import hashlib
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest
from unittest import mock

from scripts.ci import verification_impact as impact
from tools.evidence.common import atomic_json, digest, load_json
from tools.evidence.identity import canonical_digest


class ImpactTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.git("init", "-q")
        self.write("components/drive/CMakeLists.txt", "add_library(drive drive.c)")
        self.write("components/drive/drive.c", "int coefficient;")
        self.write("tests/behavior/core/flag.cpp", "int value;")
        self.write("docs/development/workflow.md", "An ordinary paragraph.\n")
        self.first = self.commit()

    def git(self, *args):
        return subprocess.check_output(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.org", *args],
            cwd=self.root, text=True, env={k: v for k, v in os.environ.items()
                                         if not k.startswith("GIT_")}).strip()

    def write(self, path, body):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(body, encoding="utf8", newline="\n")

    def commit(self):
        self.git("add", ".")
        tree = self.git("write-tree")
        parent = ["-p", self.first] if hasattr(self, "first") else []
        head = self.git("commit-tree", tree, *parent, "-m", "fixture")
        self.git("update-ref", "HEAD", head)
        return head

    def select(self, base=None):
        head = self.commit()
        return impact.select(self.root, base or self.first, head, head, "push")

    def test_parent_mismatch_cannot_select_a_subset_of_hardware(self):
        self.write("boards/espressif/esp32/example.toml", 'target = "esp32"')
        head = self.commit()
        _, invalid = impact.select(self.root, self.first, head, head, "pull_request")
        self.assertTrue(invalid["changes"])
        self.assertFalse(invalid["history_verified"])
        _, valid = impact.select(self.root, self.first, head, head, "push")
        self.assertTrue(valid["history_verified"])

    def test_push_checkout_must_be_the_event_head_before_reducing_work(self):
        self.write("tests/behavior/core/flag.cpp", "int another;")
        checkout = self.commit()
        scope, selection = impact.select(self.root, self.first, self.first, checkout, "push")
        self.assertFalse(selection["history_verified"])
        self.assertTrue(scope["tooling"])
        self.assertEqual(selection["mode"], "full")

    def test_only_a_documentation_change_needs_the_prose_proof(self):
        with mock.patch.object(impact, "codeql_scope", wraps=impact.codeql_scope) as proof:
            self.write("docs/development/workflow.md", "More prose.\n")
            self.assertEqual(self.select()[1]["mode"], "prose")
            proof.assert_called_once()
            proof.reset_mock()
            self.write("components/drive/drive.c", "int changed;")
            self.assertEqual(self.select()[1]["mode"], "full")
            proof.assert_not_called()

    def test_merge_resolution_cannot_hide_a_contribution(self):
        self.write("components/drive/drive.c", "int contributed;")
        head = self.commit()
        tree = self.git("rev-parse", self.first + "^{tree}")
        merge = self.git("commit-tree", tree, "-p", self.first, "-p", head,
                         "-m", "test: resolve contribution")
        self.git("update-ref", "HEAD", merge)
        scope, selection = impact.select(self.root, self.first, head, merge, "pull_request")
        self.assertTrue(selection["history_verified"])
        self.assertTrue(scope["tooling"])
        self.assertEqual(selection["mode"], "full")
        self.assertEqual([row["path"] for row in selection["changes"]],
                         ["components/drive/drive.c"])

    def test_rename_keeps_retired_owner_and_replacement(self):
        old = "components/drive/drive.c"
        new = "components/sense/read.c"
        self.write(new, (self.root / old).read_text())
        self.write("components/sense/CMakeLists.txt", "add_library(sense read.c)")
        (self.root / old).unlink()
        scope, change = self.select()
        paths = {row["path"]: row for row in change["changes"]}
        self.assertEqual(paths[old]["old"], "components/drive")
        self.assertIsNone(paths[old]["new"])
        self.assertEqual(paths[new]["new"], "components/sense")
        self.assertTrue(scope["tooling"])
        self.assertEqual(change["mode"], "full")

    def test_missing_base_unknown_input_and_executable_docs_expand(self):
        self.write("docs/development/workflow.md", "```sh\nnx build\n```\n")
        for base in (None, "d" * 40, "0" * 40):
            scope, change = self.select(base)
            self.assertTrue(scope["code"] and scope["tooling"])
            self.assertTrue(change["fallbacks"])
        self.write("future/unknown.md", "unknown role")
        self.assertTrue(self.select()[0]["tooling"])

    def test_prose_and_private_tests_use_reviewed_policy(self):
        self.write("docs/development/workflow.md", "Another ordinary paragraph.\n")
        self.assertEqual(self.select()[1]["mode"], "prose")
        self.write("docs/development/workflow.md", "An ordinary paragraph.\n")
        self.write("tests/behavior/core/flag.cpp", "int new_value;")
        scope, change = self.select()
        self.assertTrue(scope["code"])
        self.assertFalse(scope["tooling"])
        self.assertEqual(change["mode"], "behavior-test")

    def test_shadow_accounts_for_failed_contexts_and_non_execution(self):
        full = {"module:a": "passed", "module:b": "failed"}
        missed = impact.compare(full, {"module:a": "passed"})
        self.assertEqual(missed["missed_failures"], ["module:b"])
        self.assertTrue(missed["force_full"])
        self.assertTrue(impact.compare(full, {"module:b": "passed"})["force_full"])
        self.assertTrue(impact.compare({"x": "not_executed"}, {})["force_full"])
        self.assertFalse(impact.compare(full, full)["force_full"])
        self.assertFalse(impact.compare(full, {"module:b": "failed"})["force_full"])
        for extra in ({}, {"unknown": "passed"}):
            self.assertTrue(impact.compare(full, extra)["force_full"])

    def test_shadow_missing_evidence_is_not_a_measured_failure(self):
        full = {"a": "failed", "b": "cancelled", "c": "not_executed", "d": "passed"}
        report = impact.compare(full, {"d": "passed"})
        self.assertEqual(report["missed_failures"], ["a"])
        self.assertEqual(report["incomplete"], ["b", "c"])
        self.assertTrue(report["force_full"])
        report = impact.compare(full, {"a": "passed", "d": "cancelled"})
        self.assertEqual(report["disagreements"], ["a", "d"])
        self.assertEqual(report["incomplete"], ["b", "c", "d"])
        self.assertTrue(report["force_full"])

    def test_shadow_refuses_two_mutually_consistent_but_partial_executions(self):
        expected = {"one", "two"}
        ran = {"one": "passed"}
        report = impact.compare(ran, ran, expected_full=expected, expected_affected=expected)
        self.assertTrue(report["force_full"])
        self.assertEqual(report["missing_full"], ["two"])
        self.assertEqual(report["missing_affected"], ["two"])
        report = impact.compare(ran, ran, expected_full={"one"}, expected_affected={"two"})
        self.assertEqual(report["unexpected_affected"], ["one"])
        self.assertTrue(report["force_full"])


class GraphTests(unittest.TestCase):
    git = ImpactTests.git
    write = ImpactTests.write
    commit = ImpactTests.commit
    drive = "components/drive/drive.c"
    other = "components/drive/other.c"
    assembly = "tools/configure/assemblies/device.toml"
    policy = "dependencies/toolchains.lock.json"
    target = "nexus_firmware"

    def setUp(self):
        from scripts.ci import assembly_chunks as chunks
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.git("init", "-q")
        self.write(".gitignore", "/build/\n")
        self.write(self.policy, "{}")
        self.write("vendors/device/source.lock.json", '{"version":1}')
        self.write("boards/board/board.json", '{"soc_family":"m4","soc":"part"}')
        self.write("soc/test/m4/package.json", '{"family":"m4"}')
        self.write(self.assembly, 'schema=2\nbackend="baremetal"\nboard="board"\n')
        self.write("components/drive/CMakeLists.txt", "add_library(drive drive.c)")
        self.write(self.drive, "int speed;")
        self.write(self.other, "int current;")
        self.write("startup.s", "nop")
        self.write("components/drive/unseen.c", "int unseen;")
        self.write("tools/measurement/workload.c", "int main(void) {return 0;}")
        self.first = self.commit()
        self.tree = self.git("rev-parse", "HEAD^{tree}")
        self.arm = self.root / "build/affected-arm"
        self.ci = self.root / "build/ci"
        case = chunks.Case("consumer", "", "build/controller-routes/consumer",
                           [["scripts/ci/provider_assemblies.py", "--fixture", self.assembly]],
                           ("report.json",))
        selection = mock.patch.object(chunks, "select", return_value=[("provider", (), case)])
        selection.start()
        self.addCleanup(selection.stop)
        self.workload(case)
        self.firmware()

    def manifest(self, path, sources):
        def file(name):
            return dict(path="/repo/" + name, sha256=digest(self.root / name))

        profile = dict(source_root="/repo", assembly=file(self.assembly)["path"],
                       languages={"C": {"compiler": {"sha256": "a" * 64}}},
                       toolchain={"lock": file(self.policy)})
        units, files = [], {}
        startup = self.target + "_nexus_startup"
        for name in [*sources, "startup.s"]:
            source = file(name)["path"]
            files[source] = file(name)["sha256"]
            fields = dict(source=source, inputs=[source], directory="/repo/build",
                          language="C", command="cc -DNEXUS_WORKLOAD_empty=1 " + source)
            context = canonical_digest(dict(profile=canonical_digest(profile), unit=fields,
                                            inputs=[files[source]]))
            units.append(dict(**fields, context_sha256=context,
                              target=startup if name == "startup.s" else self.target,
                              ninja={"command_hash": "c92cabe9"}))
        graph = dict(compilations=units, targets={self.target: {"dependencies": [startup]},
                                                 startup: {"dependencies": []}},
                     files=files, link_inputs=[{"path": "/repo/build/input.o", "sha256": "c" * 64}],
                     link_command="cc input.o")
        generator = path.parent.parent / "generated/generator-identity.json"
        atomic_json(generator, {"files": [{"path": self.policy, "sha256": digest(self.root / self.policy)}]})
        record = dict(schema_version=1, kind="artifact_manifest", physical_status="not_executed",
                      target=self.target, profile=profile, graph=graph, assembly=file(self.assembly),
                      artifacts={"elf": {"sha256": "b" * 64}}, layout={"sha256": "c" * 64},
                      configuration_inputs=[dict(file=file(self.assembly), label=self.assembly)],
                      configuration_sha256="d" * 64, image_sha256="e" * 64,
                      generator={"sha256": digest(generator)}, source_dependencies=[])
        record["manifest_sha256"] = canonical_digest(record)
        atomic_json(path, record)
        return record

    def firmware(self):
        folder = self.arm / Path(self.assembly).with_suffix("")
        self.manifest(folder / "bin/nexus_firmware.manifest.json",
                      [self.drive, "tools/measurement/workload.c"])
        self.deps = folder / "nexus-target-inputs.json"
        inputs = sorted([self.assembly, self.drive, self.policy, "tools/measurement/workload.c",
                         "startup.s"])
        atomic_json(self.deps, dict(schema=1, inputs=inputs, tree=self.tree, assembly=self.assembly,
                                    sha256=hashlib.sha256("\0".join(inputs).encode()).hexdigest()))

    def workload(self, case):
        from scripts.ci import assembly_chunks, assembly_evidence
        from pathlib import PurePosixPath
        row, = assembly_chunks.contracts({"arm-1": [case]})
        row["reports"] = ["assembly-results/report.json", "assembly-results/observed.json"]
        source = dict(checkout=self.first, tree=self.tree, run_id="123", attempt="1")
        atomic_json(self.ci / "plan.json", dict(schema=1, kind="verification-plan", source=source,
                                               obligations=[row]))
        chunk = self.ci / "assemblies-arm-1"
        self.report = chunk / "assembly-results/report.json"
        atomic_json(self.report, dict(chunk=row["id"], source=self.first, digest=row["assembly"],
                                      run_id="123", attempt="1", plan=row["cases"],
                                      results=[dict(name=case.name, status="PASS", exits=[0])]))
        name = "controller-routes/consumer/000-assemblies-device/bin/nexus_firmware.manifest.json"
        product = chunk / name
        record = self.manifest(product, [self.other])
        archive = chunk / "assembly-evidence.tgz"
        with tarfile.open(archive, "w:gz") as stream:
            stream.add(product, arcname=name)
        graph = assembly_evidence.project(record, PurePosixPath("/repo"))
        atomic_json(chunk / "assembly-results/observed.json", dict(
            schema=1, chunk=row["id"], source=self.first, assembly=row["assembly"],
            images={name: graph}, archive=dict(sha256=digest(archive), count=1,
                                              bytes=archive.stat().st_size)))

    def graph(self):
        from scripts.ci import impact_graph
        return impact_graph.build(self.root, self.first, self.arm, self.ci)

    def plan(self, graph, **results):
        from scripts.ci import impact_graph
        return impact_graph.shadow(self.root, graph, self.first, self.commit(),
                                   canonical_digest(graph), **results)

    def test_separate_consumers_with_identical_configuration_and_distinct_sources(self):
        graph = self.graph()
        self.assertEqual(2, len(graph["images"]))
        self.write(self.drive, "int speed = 20;")
        plan = self.plan(graph)
        self.assertTrue(plan["shadow"])
        self.assertFalse(plan["qualification"])
        self.assertFalse(plan["force_full"])
        self.assertEqual(["arm:" + self.assembly], list(plan["selected"]))
        self.assertEqual(set(plan["excluded"]), graph["images"].keys() - plan["selected"].keys())
        self.assertEqual(plan["comparison"], "not_executed")
        self.assertIn("native", plan["retain_full"])
        self.assertIn("sdk", plan["retain_full"])
        self.write(self.other, "int current = 10;")
        self.assertEqual(set(self.plan(graph)["selected"]), set(graph["images"]))

    def test_invalid_hash_nonlocal_unobserved_and_rule_changes_cannot_narrow(self):
        from scripts.ci import impact_graph
        graph = self.graph()
        self.write(self.drive, "int speed = 20;")
        report = impact_graph.shadow(self.root, graph, self.first, self.commit(), "0" * 64)
        self.assertTrue(report["force_full"])
        self.assertFalse(report["excluded"])
        for path in ("components/drive/new.c", "components/drive/CMakeLists.txt",
                     "components/drive/unseen.c",
                     self.policy, "core/include/request.h", "tools/configure/generator.py",
                     "memory.ld", "scripts/ci/verification_impact.py"):
            file = self.root / path
            old = file.read_bytes() if file.exists() else None
            self.write(path, "unknown")
            with self.subTest(path=path):
                result = self.plan(graph)
                self.assertTrue(result["force_full"])
                self.assertFalse(result["excluded"])
            if old is None:
                file.unlink()
            else:
                file.write_bytes(old)
        (self.root / self.drive).unlink()
        self.assertTrue(self.plan(graph)["force_full"])

    def test_shadow_full_observation_can_disprove_and_never_certify_the_prediction(self):
        graph = self.graph()
        self.write(self.drive, "int speed = 20;")
        full = {key: "passed" for key in graph["images"]}
        affected = {"arm:" + self.assembly: "passed"}
        comparison = self.plan(graph, full=full, affected=affected)
        self.assertFalse(comparison["force_full"])
        self.assertFalse(comparison["qualification"])
        self.assertTrue(self.plan(graph, full=affected, affected=affected)["force_full"])
        extra, = full.keys() - affected.keys()
        full[extra] = "failed"
        failure = self.plan(graph, full=full, affected=affected)
        self.assertTrue(failure["force_full"])
        self.assertEqual(failure["comparison"]["missed_failures"], [extra])
        self.assertFalse(failure["excluded"])
        self.assertEqual(set(failure["selected"]), set(full))

    def test_new_preprocessor_and_ambiguous_source_inputs_expand_private_predictions(self):
        graph = self.graph()
        for source in ('#include "new.h"\nint speed;\n', '#define ROUTE 23\n',
                       'int speed;\0', '#if NEW_PART\nint speed;\n#endif\n'):
            self.write(self.drive, source)
            with self.subTest(source=source):
                plan = self.plan(graph)
                self.assertTrue(plan["force_full"])
                self.assertEqual(set(plan["selected"]), set(graph["images"]))
                self.assertTrue(plan["fallbacks"])

    def test_shadow_requires_private_source_bytes_from_the_exact_base_tree(self):
        graph = self.graph()
        self.write(self.drive, "int speed = 20;")
        graph["inputs"][self.drive] = "c" * 64
        report = self.plan(graph)
        self.assertTrue(report["force_full"])
        self.assertFalse(report["excluded"])

    def test_impact_graph_exposes_per_image_link_and_board_inputs(self):
        graph = self.graph()
        for image in graph["images"].values():
            self.assertEqual("boards/board/board.json", image["origin"]["board"])
            self.assertEqual("baremetal", image["origin"]["backend"])
            self.assertEqual("part", image["origin"]["part"])
            self.assertIn("c" * 64, image["edges"]["link"])

    def test_manifest_receipts_require_one_tree_and_verified_coverage(self):
        for path, field, value in ((self.deps, "tree", "1" * 40), (self.report, "source", "2" * 40),
                                   (self.report, "results", []), (self.deps, "inputs", [])):
            old = load_json(path)
            atomic_json(path, {**old, field: value})
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.graph()
            atomic_json(path, old)
        self.deps.unlink()
        with self.assertRaises(ValueError):
            self.graph()

    def test_missing_manifest_edge_cannot_hide_a_compiler_observation(self):
        receipt = load_json(self.deps)
        receipt["inputs"] = sorted([*receipt["inputs"], self.other])
        receipt["sha256"] = hashlib.sha256("\0".join(receipt["inputs"]).encode()).hexdigest()
        atomic_json(self.deps, receipt)
        with self.assertRaisesRegex(ValueError, "observed dependencies"):
            self.graph()

    def test_dirty_ci_plan_is_not_a_frozen_baseline(self):
        path = self.ci / "plan.json"
        plan = load_json(path)
        plan["source"]["dirty"] = True
        atomic_json(path, plan)
        with self.assertRaisesRegex(ValueError, "baseline"):
            self.graph()

    def test_vendor_archive_is_bound_to_the_frozen_lock_instead_of_a_gitlink(self):
        path = self.deps.parent / "bin/nexus_firmware.manifest.json"
        record = load_json(path)
        lock = "vendors/device/source.lock.json"
        for identity in (digest(self.root / lock), "0" * 64):
            record.pop("manifest_sha256")
            record["source_dependencies"] = [dict(kind="vendor-source-import",
                                                 path="vendors/device", lock_sha256=identity)]
            record["manifest_sha256"] = canonical_digest(record)
            atomic_json(path, record)
            if identity == "0" * 64:
                with self.assertRaisesRegex(ValueError, "differs from baseline"):
                    self.graph()
            else:
                self.assertEqual(self.graph()["inputs"][lock], identity)


if __name__ == "__main__":
    unittest.main()
