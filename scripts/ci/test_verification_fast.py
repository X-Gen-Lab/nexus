"""A reviewed CRC edit can narrow image work only, with the same reports on both sides."""

from contextlib import redirect_stderr
from copy import deepcopy
import io
import os
from pathlib import Path
import tempfile
from unittest import TestCase
from unittest.mock import patch

from scripts.ci import impact_graph, test_verification_impact, verification as gate
from scripts.ci import verification_commands, verification_inventory as catalog
from scripts.ci.qualification import evidence
from tools.evidence.common import atomic_json, digest, file_identity, load_json
from tools.evidence.identity import canonical_digest
from tools.testing.build_impact import frozen_assemblies


class FastTests(TestCase):
    git = test_verification_impact.ImpactTests.git
    write = test_verification_impact.ImpactTests.write
    commit = test_verification_impact.ImpactTests.commit
    crc = "components/algorithms/src/crc.c"
    selected = "cmake/package/verification/common_components/f407.toml"
    other = "tools/configure/assemblies/other.toml"
    header = '#include "nexus/algorithms/crc.h"\n'

    def setUp(self):
        # Give the synthetic compiler a fixed environment, then vary one input at a time.
        overrides = ("CFLAGS", "CXXFLAGS", "ASMFLAGS", "LDFLAGS", "CPATH", "C_INCLUDE_PATH",
                     "CPLUS_INCLUDE_PATH", "GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH",
                     "CMAKE_PREFIX_PATH", "CMAKE_PROGRAM_PATH", "CMAKE_TOOLCHAIN_FILE")
        self.enterContext(patch.dict(os.environ, dict.fromkeys(overrides, ""), GITHUB_EVENT_NAME="push"))
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.git("init", "-q")
        self.write(".gitignore", "/build/\n")
        self.write("compiler", "pinned compiler fixture")
        self.write("components/algorithms/CMakeLists.txt", "add_library(crc src/crc.c)")
        self.write(self.crc, self.header + "int old_name;\n")
        self.write("other.c", "int other;\n")
        self.write("boards/board/board.json", '{"soc_family":"m4","soc":"part"}')
        for path in (self.selected, self.other):
            self.write(path, 'schema=2\nbackend="baremetal"\nboard="board"\n')
        self.first = self.commit()
        tree, assemblies = frozen_assemblies(self.root, self.first)
        build = "components/algorithms/CMakeLists.txt"
        generator = digest(self.root / build)
        self.graph = dict(schema=1, kind="impact-graph", tree=tree, baseline=self.first,
                          policy=impact_graph._policy(), gitlinks={}, generators={generator: [build]},
                          inputs={n: digest(self.root / n)
                                  for n in (self.crc, "other.c", build, *assemblies)}, images={})
        self.path = self.root / "build/verified/graph.json"
        for name in assemblies:
            self.graph["images"]["arm:" + name] = dict(
                assembly=name, origin=assemblies[name], workload="empty", target="nexus_firmware",
                compiler=digest(self.root / "compiler"), contexts=["1" * 64],
                manifest=canonical_digest(name), generator=generator,
                dependencies={"nexus_firmware": [], "nexus_algorithms_crc": []}
                if name == self.selected else {"nexus_firmware": []},
                edges=dict(compile=[self.crc if name == self.selected else "other.c"],
                           configure=[name], toolchain=[build], link=["3" * 64]))
        self.provider = "ci:fixture:" + self.other + ":demo"
        self.graph["images"][self.provider] = dict(
            self.graph["images"]["arm:" + self.other], workload="fixture", target="demo",
            dependencies={"demo": []}, manifest=canonical_digest(self.provider))
        self.write(self.crc, self.header + "int new_name;\n")
        self.head = self.commit()
        rows = [dict(id=name, runner="test", job="build-test", reports=["a"], claims=["O02"],
                     prerequisites=["changes"]) for name in (
                         "style", "sdk", "esp-hosted", "tools", "native-debug", "native-release",
                         "native-asan", "native-tsan", "tidy", "cppcheck", "arm-1", "provider-1")]
        rows[-1].update(cases=[dict(name="fixture", preset="", directory="build/fixture",
                                    commands=[["provider", "--fixture", self.other]])])
        rows[-2].update(cases=[dict(name="side", preset="native", directory="build/side",
                                    required=["bin/host"])])
        for p in (patch.object(gate, "ROOT", self.root),
                  patch.object(gate, "obligations", side_effect=lambda root: deepcopy(rows)),
                  patch("shutil.which", return_value=str(self.root / "compiler"))):
            p.start()
            self.addCleanup(p.stop)

    def plan(self, *, graph=None, sha=None, profile="fast"):
        graph = self.graph if graph is None else graph
        atomic_json(self.path, graph)
        return gate.local_plan(profile, self.first, "39", "1", graph=self.path,
                               graph_sha256=sha or canonical_digest(graph))

    def full(self, plan):
        self.assertIn("provider-1", [r["id"] for r in plan["obligations"]])
        self.assertFalse(plan["not_applicable"])
        self.assertTrue(plan["impact"]["fallbacks"])
        arm, = [r for r in plan["obligations"] if r["id"] == "arm-empty"]
        self.assertNotIn("assemblies", arm)
        self.assertEqual(len(catalog.inventory(self.root, [arm])["arm-empty"]["instances"]), 2)

    def test_fast_narrows_only_image_work_and_keeps_all_side_targets(self):
        plan = self.plan()
        rows = {r["id"]: r for r in plan["obligations"]}
        self.assertEqual(set(rows), {"style", "tools", "sdk", "native-debug", "native-release",
                                     "native-asan", "native-tsan", "tidy", "cppcheck", "esp-hosted",
                                     "arm-1", "arm-empty"})
        self.assertEqual(set(plan["not_applicable"]), {"provider-1"})
        self.assertEqual(set(plan["impact"]["excluded"]), {"arm:" + self.other, self.provider})
        self.assertEqual(plan["impact"]["graph"], canonical_digest(self.graph))
        self.assertEqual(plan["impact"]["fallbacks"], [])
        self.assertIn("native-debug", rows["cppcheck"]["prerequisites"])
        arm = rows["arm-empty"]
        self.assertEqual(arm["assemblies"], [self.selected])
        self.assertEqual(catalog.inventory(self.root, [arm])["arm-empty"]["instances"],
                         ["arm-empty/" + self.selected])
        command, = verification_commands.commands(self.root, self.root / "out", arm, 4)
        self.assertIn("fast", command)
        decision = evidence.evaluate(self.root, self.path.parent, plan)
        self.assertEqual(decision["verdict"], "BLOCKED")
        self.assertTrue(decision["feedback_only"])
        self.assertEqual(decision["selection"], "private-crc")
        self.assertEqual(self.plan(), plan)
        for profile in ("integration", "release"):
            self.full(self.plan(profile=profile))

    def test_incomplete_changed_or_untrusted_graph_cannot_exclude_any_work(self):
        self.full(gate.local_plan("fast", self.first, "39", "1"))
        self.full(self.plan(sha="0" * 64))
        for field, value in (("policy", "0" * 64), ("tree", "0" * 40), ("baseline", self.head),
                             ("images", []), ("schema", 2), ("inputs", {})):
            with self.subTest(field=field):
                self.full(self.plan(graph={**self.graph, field: value}))
        for key in list(self.graph["images"]):
            graph = deepcopy(self.graph)
            del graph["images"][key]
            self.full(self.plan(graph=graph))
        for key, value in (("compiler", "a" * 64), ("manifest", "bad"),
                           ("contexts", []), ("contexts", ["invalid"]), ("dependencies", []),
                           ("dependencies", {"demo": ["unknown"]}), ("generator", "0" * 64)):
            graph = deepcopy(self.graph)
            graph["images"][self.provider][key] = value
            self.full(self.plan(graph=graph))
        for value in ("other.c", [None], ["unobserved.c"], [self.crc]):
            graph = deepcopy(self.graph)
            graph["images"][self.provider]["edges"]["compile"] = value
            self.full(self.plan(graph=graph))

    def test_macro_or_additional_change_dirty_work_or_other_source_keeps_every_job(self):
        self.write(self.crc, "#define FEATURE\nint variable;\n")
        self.full(self.plan())
        self.commit()
        self.full(self.plan())
        self.write(self.crc, self.header + "int new_name;\n")
        self.write("components/algorithms/src/extra.c", "int more;\n")
        self.commit()
        self.full(self.plan())
        self.write(self.crc, self.header + "int old_name;\n")
        self.commit()
        self.full(self.plan())

    def test_ambiguous_preprocessing_and_toolchain_overrides_require_full_work(self):
        for key in ("CMAKE_PREFIX_PATH", "CMAKE_PROGRAM_PATH", "CFLAGS"):
            with self.subTest(key=key), patch.dict(os.environ, {key: "override"}):
                self.full(self.plan())
        for text in ("/*\n" + self.header + "*/\n", self.header + '_Pragma("once")\n',
                     self.header + "int a\\\nb;\n"):
            with self.subTest(text=text):
                self.write(self.crc, text)
                self.commit()
                self.full(self.plan())

    def test_local_feedback_cannot_ignore_shadow_results_or_impersonate_hosted_events(self):
        local = "fast is local feedback only"
        shadow = "only valid for shadow comparison"
        plan = self.plan()
        atomic_json(self.path.parent / "plan.json", plan)
        for args, why in ((["plan", "--profile", "fast", "--full", "full.json"], shadow),
                          (["plan", "--profile", "fast", "--affected", "affected.json"], shadow),
                          (["plan", "--profile", "fast", "--event", "pull_request"], local),
                          (["plan", "--profile", "fast", "--event", "schedule"], local),
                          (["qualify", "--event", "pull_request", "--plan",
                            canonical_digest(plan)], local)):
            argv = ["verification", *args, "--base", self.first, "--output", str(self.path.parent)]
            diagnostic = io.StringIO()
            with self.subTest(args=args), patch("sys.argv", argv), redirect_stderr(diagnostic), \
                    self.assertRaises(SystemExit):
                gate.main()
            self.assertIn(why, diagnostic.getvalue())

    def test_qualify_regenerates_the_plan_and_cannot_trust_edited_or_missing_graph(self):
        plan = self.plan()
        out = self.path.parent
        atomic_json(out / "plan.json", plan)
        sha = canonical_digest(plan)
        self.assertEqual(gate.decide(out, sha), 1)
        self.assertEqual(load_json(out / "decision.json")["verdict"], "FAIL")
        self.assertEqual(gate.decide(out, sha, graph=self.path,
                                     graph_sha256=canonical_digest(self.graph)), 2)
        plan["obligations"] = [r for r in plan["obligations"] if r["id"] != "arm-1"]
        atomic_json(out / "plan.json", plan)
        self.assertEqual(gate.decide(out, canonical_digest(plan), graph=self.path,
                                     graph_sha256=canonical_digest(self.graph)), 1)

    def test_invalid_feedback_request_withdraws_previous_verdict(self):
        out = self.path.parent
        for command, name in (("qualify", "decision"), ("gate", "summary"), ("result", "result")):
            previous = out / (name + ".json")
            for options in (["--event", "pull_request"], ["--full", "full.json"]):
                atomic_json(previous, {"verdict": "PASS"})
                args = ["verification", command, "--profile", "fast", "--output", str(out), *options]
                with self.subTest(command=command, options=options), patch("sys.argv", args), \
                        redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    gate.main()
                self.assertFalse(previous.exists())

    def test_short_arm_report_must_link_the_current_crc_object(self):
        source = str(self.root / self.crc)
        folder = self.root / "build/affected-arm" / Path(self.selected).with_suffix("")
        folder.mkdir(parents=True)
        obj = folder / "crc.c.obj"
        obj.write_bytes(b"CRC-1")
        unit = dict(source=source, target="nexus_algorithms_crc", object=file_identity(obj))
        current = dict(compilations=[unit],
                       files={source: digest(self.root / self.crc)})
        compiler = file_identity(self.root / "compiler")
        profile = {"languages": {"C": {"compiler": compiler}}}
        evidence.check_crc(self.root, {"graph": current, "profile": profile})
        for changes in (dict(files={source: "d" * 64}), dict(compilations=[]),
                        dict(compilations=[dict(unit, target="unrelated")]),
                        dict(compilations=[dict(unit, object=file_identity(self.root / "other.c"))])):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                evidence.check_crc(self.root, {"graph": {**current, **changes}, "profile": profile})
        obj.write_bytes(b"CRC-2")
        with self.subTest(changed="same size"), self.assertRaises(ValueError):
            evidence.check_crc(self.root, {"graph": current, "profile": profile})
        obj.unlink()
        with self.subTest(changed="absent"), self.assertRaises(ValueError):
            evidence.check_crc(self.root, {"graph": current, "profile": profile})
        obj.write_bytes(b"CRC-1")
        compiler["sha256"] = "d" * 64
        with self.assertRaises(ValueError):
            evidence.check_crc(self.root, {"graph": current, "profile": profile})
