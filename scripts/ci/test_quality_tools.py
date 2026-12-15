import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import quality_tools


@unittest.skipUnless(os.name == "posix", "analyzer process fixtures require POSIX; CI analysis runs on Linux")
class RequiredAnalysisTests(unittest.TestCase):
    def setUp(self):
        self.workspace = tempfile.TemporaryDirectory()
        self.addCleanup(self.workspace.cleanup)
        self.root = Path(self.workspace.name)
        self.build = self.root / "build"
        self.build.mkdir()
        self.source = self.root / "components" / "sample.c"
        self.source.parent.mkdir()
        self.source.write_text("int sample(void) { return 1; }\n")
        self.report = self.root / "reports" / "analysis.txt"
        self.database([self.source])

    def database(self, paths):
        (self.build / "compile_commands.json").write_text(json.dumps([
            {"file": str(p), "directory": str(self.root), "arguments": ["cc", "-c", str(p)]}
            for p in paths]))

    def tool(self, code, version=0):
        path = self.root / "analyzer"
        path.write_text(f"#!{sys.executable}\nimport sys\nprint('model analyzer executed')\nsys.exit({version} if '--version' in sys.argv else {code})\n")
        path.chmod(0o700)
        return str(path)

    def test_schedule_preserves_distinct_contexts_and_every_member(self):
        entries = [{"directory": str(self.root), "file": str(self.source),
                    "arguments": ["cc", "-DVALUE=" + str(index // 2),
                                  "-c", str(self.source), "-o", f"{index}.o"]}
                   for index in range(12)]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0),
                                           self.report, parallel=2), 0)
        schedule = self.report.with_suffix(".schedule.json")
        self.assertTrue(schedule.is_file(), "No per-context execution schedule")
        record = json.loads(schedule.read_text())
        self.assertEqual(record["status"], "passed")
        self.assertEqual(len(record["shards"]), 4)
        self.assertEqual([row["compilation_indexes"] for row in record["contexts"]],
                         [[i, i + 1] for i in range(0, 12, 2)])
        self.assertCountEqual(record["completed"], range(6))
        from scripts.ci import scheduling
        for first in (False, 1, "0"):
            with self.subTest(completed=first), self.assertRaises(ValueError):
                scheduling.validate_schedule({**record, "completed": [first, 1, 2, 3, 4, 5]})

    def test_failed_retry_cannot_leave_a_prior_passed_schedule(self):
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0),
                                           self.report), 0)
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(2),
                                           self.report), 1)
        record = json.loads(self.report.with_suffix(".schedule.json").read_text())
        from scripts.ci import scheduling
        with self.assertRaises(ValueError):
            scheduling.validate_schedule(record)

    def test_replaced_context_database_cannot_report_success(self):
        tool = self.root / "unexpected-rewrite"
        tool.write_text(
            f"#!{sys.executable}\nimport pathlib,sys\n"
            "if '--version' in sys.argv: sys.exit(0)\n"
            "path = pathlib.Path(sys.argv[sys.argv.index('-p')+1])\n"
            "(path/'compile_commands.json').write_text('[]')\n")
        tool.chmod(0o700)
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, str(tool),
                                           self.report), 1)
        self.assertIn("context database", self.report.read_text())

    def test_context_receipts_cannot_be_reassigned_even_with_an_equal_count(self):
        extra = self.source.with_name("other.c")
        extra.write_text("int other(void) { return 0; }\n")
        self.database([self.source, extra])
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0),
                                           self.report), 0)
        from scripts.ci import scheduling
        record = json.loads(self.report.with_suffix(".schedule.json").read_text())
        left, right = record["results"]
        left["receipt"], right["receipt"] = right["receipt"], left["receipt"]
        with self.assertRaisesRegex(ValueError, "receipt"):
            scheduling.validate_schedule(record)

    def test_history_changes_execution_order_not_contexts_or_transcripts(self):
        sources = [self.source.with_name(f"model{i}.c") for i in range(8)]
        for source in sources:
            source.write_text("int model(void) { return 0; }\n")
        self.database(sources)
        from scripts.ci import scheduling
        from tools.evidence.identity import canonical_digest
        costs = {canonical_digest(["$ROOT/components/" + p.name])[:20]: i + 1
                 for i, p in enumerate(sources)}
        calls = self.root / "order.txt"
        program = self.root / "ordered"
        program.write_text(
            f"#!{sys.executable}\nimport pathlib,sys\n"
            "if '--version' in sys.argv: sys.exit(0)\n"
            f"with open({str(calls)!r}, 'a') as f: "
            "f.write(pathlib.Path(sys.argv[1]).name+'\\n')\n")
        program.chmod(0o700)
        with patch.object(scheduling, "history", return_value=(costs, 1)):
            self.assertEqual(quality_tools.run("tidy", self.root, self.build, str(program),
                                               self.report), 0)
        record = json.loads(self.report.with_suffix(".schedule.json").read_text())
        order = scheduling.dispatch(record["shards"])
        self.assertEqual(order[:4], [7, 6, 5, 4])
        self.assertEqual([s["estimated_ms"] for s in record["shards"]], [9] * 4)
        self.assertEqual(calls.read_text().splitlines(), [sources[i].name for i in order])
        rows = [json.loads(line.removeprefix("Invocation: "))[1]
                for line in self.report.read_text().splitlines() if line.startswith("Invocation: ")]
        self.assertEqual(rows, list(map(str, sources)))
        self.assertEqual(record["completed"], list(range(8)))

    def test_success_requires_nonempty_scope(self):
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0), self.report), 0)
        self.assertIn("Exit code: 0", self.report.read_text())

    def test_equivalent_output_entries_have_one_analysis_context(self):
        entries = [
            {"file": str(self.source), "directory": str(self.root),
             "arguments": ["cc", "-DFEATURE=1", "-c", str(self.source),
                           "-o", "first.o", "-MMD", "-MF", "first.d", "-MT", "first.o"]},
            {"file": str(self.source), "directory": str(self.root),
             "command": shlex.join(["cc", "-DFEATURE=1", "-c", str(self.source),
                                    "-o", "second.o", "-MD", "-MFsecond.d", "-MQsecond.o"])},
        ]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        tool = self.root / "counting-analyzer"
        count = self.root / "invocations.jsonl"
        tool.write_text(
            f"#!{sys.executable}\nimport json,sys\n"
            "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
            f"with open({str(count)!r}, 'a') as stream: stream.write(json.dumps(sys.argv) + '\\n')\n")
        tool.chmod(0o700)
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, str(tool), self.report), 0)
        self.assertEqual(len(count.read_text().splitlines()), 1)
        self.assertIn('Unique analysis contexts: 1', self.report.read_text())
        self.assertIn('"compilation_indexes": [0, 1]', self.report.read_text())
        self.assertEqual(json.loads((self.build / "compile_commands.json").read_text()), entries)

    def test_context_identity_preserves_every_semantic_argument_and_order(self):
        base = {"file": str(self.source), "directory": str(self.root),
                "arguments": ["cc", "-c", str(self.source)]}
        flags = (['-D', 'FEATURE=1'], ['-U', 'FEATURE'], ['-mcpu=cortex-m4'],
                 ['-mfloat-abi=soft'], ['-std=c99'], ['-x', 'c++'], ['-I', 'first'],
                 ['-isystem', 'system'], ['-include', 'forced.h'], ['--sysroot=/sdk'],
                 ['-target', 'arm-none-eabi'], ['-pthread'], ['-O2'],
                 ['-Xclang', '-unknown-option'])
        entries = [base, *[{**base, "arguments": ["cc", *part, "-c", str(self.source)]}
                           for part in flags]]
        entries.extend([{**base, "arguments": ["cc", '-I', 'first', '-I', 'second', '-c', str(self.source)]},
                        {**base, "arguments": ["cc", '-I', 'second', '-I', 'first', '-c', str(self.source)]},
                        {**base, "arguments": ["clang", '-c', str(self.source)]},
                        {**base, "directory": str(self.build)}])
        contexts = quality_tools.analysis_contexts(entries)
        self.assertEqual(len(contexts), len(entries))

    def test_context_option_values_are_not_treated_as_output_flags(self):
        base = {"file": str(self.source), "directory": str(self.root)}
        entries = [{**base, "arguments": ['cc', '-D', value, '-c', str(self.source), '-o', 'out.o']}
                   for value in ('-oone', '-otwo', '-MFone', '-MFtwo')]
        self.assertEqual(len(quality_tools.analysis_contexts(entries)), 4)

    def test_unknown_option_grammar_is_retained_without_deduplication(self):
        base = {'file': str(self.source), 'directory': str(self.root)}
        entries = [{**base, 'arguments': ['cc', '-unknown-mode', '-o', output,
                                         '-c', str(self.source)]}
                   for output in ('first.o', 'second.o')]
        self.assertEqual(len(quality_tools.analysis_contexts(entries)), 2)
        for entry in entries:
            self.assertEqual(quality_tools.analysis_arguments(entry), entry['arguments'])

    def test_compiler_and_known_launcher_prefixes_are_never_output_options(self):
        base = {'file': str(self.source), 'directory': str(self.root)}
        for launcher in ([], ['ccache'], ['sccache'], ['distcc']):
            with self.subTest(launcher=launcher):
                entries = [{**base, 'arguments': [*launcher, compiler, '-c',
                                                 str(self.source), '-o', 'out.o']}
                           for compiler in ('-MFfirst-gcc', '-MFsecond-gcc')]
                self.assertEqual(len(quality_tools.analysis_contexts(entries)), 2)
                for entry in entries:
                    self.assertEqual(quality_tools.analysis_arguments(entry),
                                     [*entry['arguments'][:len(launcher) + 1], str(self.source)])

    def test_unknown_compiler_or_launcher_keeps_the_complete_argv(self):
        base = {'file': str(self.source), 'directory': str(self.root)}
        for prefix in (['unknown-compiler'], ['env', 'cc'],
                       ['ccache', 'unknown-compiler']):
            with self.subTest(prefix=prefix):
                entries = [{**base, 'arguments': [*prefix, '-c', str(self.source),
                                                 '-o', output]}
                           for output in ('first.o', 'second.o')]
                self.assertEqual(len(quality_tools.analysis_contexts(entries)), 2)
                for entry in entries:
                    self.assertEqual(quality_tools.analysis_arguments(entry), entry['arguments'])

    def test_precompiled_header_operands_remain_distinct_contexts(self):
        base = {'file': str(self.source), 'directory': str(self.root)}
        for option in ('-include-pch', '-include-pth'):
            with self.subTest(option=option):
                entries = [{**base, 'arguments': ['clang', option, header,
                                                 '-c', str(self.source), '-o', 'out.o']}
                           for header in ('-MFfirst.pch', '-MFsecond.pch')]
                self.assertEqual(len(quality_tools.analysis_contexts(entries)), 2)
                for entry in entries:
                    self.assertIn(entry['arguments'][2], quality_tools.analysis_arguments(entry))

    def test_unknown_include_family_options_do_not_guess_operand_grammar(self):
        base = {'file': str(self.source), 'directory': str(self.root)}
        for option in ('-include-new-mode', '-isystem-new-mode'):
            with self.subTest(option=option):
                entries = [{**base, 'arguments': ['clang', option, '-MF' + value,
                                                 '-c', str(self.source), '-o', 'out.o']}
                           for value in ('first', 'second')]
                self.assertEqual(len(quality_tools.analysis_contexts(entries)), 2)
                for entry in entries:
                    self.assertEqual(quality_tools.analysis_arguments(entry), entry['arguments'])

    def test_query_preserves_output_like_option_operands(self):
        argv = ['cc', '-I', '-oheaders', '-isystem', '-MFheaders',
                '-D', '-oMACRO', '-include', str(self.source),
                '-c', str(self.source), '-o', 'discard.o']
        entry = {'file': str(self.source), 'directory': str(self.root),
                 'arguments': argv}
        _, query = quality_tools.compiler_query(entry)
        self.assertEqual(query, ['cc', *argv[1:9], '-x', 'c', '-E', '-dM', '-'])

    def test_query_uses_language_at_translation_unit_not_trailing_language(self):
        entry = {'file': str(self.source), 'directory': str(self.root),
                 'arguments': ['cc', '-x', 'c++', '-c', str(self.source), '-x', 'c']}
        _, query = quality_tools.compiler_query(entry)
        self.assertEqual(query, ['cc', '-x', 'c++', '-E', '-dM', '-'])

    def test_query_language_none_restores_translation_unit_extension(self):
        entry = {'file': str(self.source), 'directory': str(self.root),
                 'arguments': ['cc', '-x', 'c++', '-x', 'none', '-c', str(self.source)]}
        _, query = quality_tools.compiler_query(entry)
        self.assertEqual(query, ['cc', '-x', 'c', '-E', '-dM', '-'])

    def test_invalid_execution_budgets_fail_before_analyzer_launch(self):
        tool = self.tool(0)
        for budget in (0, -1, '2.0'):
            with self.subTest(parallel=budget):
                self.assertEqual(quality_tools.run('tidy', self.root, self.build, tool,
                                     self.report, parallel=budget), 1)
        for budget in (0, -1, float('inf'), float('nan')):
            with self.subTest(timeout=budget):
                self.assertEqual(quality_tools.run('tidy', self.root, self.build, tool,
                                     self.report, timeout=budget), 1)

    def test_parallel_execution_is_bounded_and_reports_are_deterministic(self):
        for budget in (2, 4):
            with self.subTest(parallel=budget):
                # Two waves require every admitted worker to rendezvous before
                # any can finish. A smaller pool cannot satisfy that barrier.
                directory = self.source.parent / ("parallel-" + str(budget))
                directory.mkdir()
                sources = [directory / f"sample{index}.c"
                           for index in range(2 * budget)]
                for source in sources:
                    source.write_text('int sample(void) { return 1; }\n')
                self.database(sources)
                tool = directory / 'concurrent-analyzer'
                activity = directory / 'activity.jsonl'
                tool.write_text(
                    f'#!{sys.executable}\nimport json,pathlib,sys,time\n'
                    "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
                    f"with open({str(activity)!r}, 'a') as stream: "
                    "stream.write(json.dumps(['start', time.monotonic()])+'\\n')\n"
                    "source = pathlib.Path(sys.argv[1]); "
                    "index = int(source.stem.removeprefix('sample'))\n"
                    f"first = (index // {budget}) * {budget}\n"
                    "source.with_name('ready' + str(index)).touch()\n"
                    f"wave = [source.with_name('ready' + str(value)) "
                    f"for value in range(first, first + {budget})]\n"
                    "deadline = time.monotonic() + 5\n"
                    "while not all(path.exists() for path in wave):\n"
                    " if time.monotonic() >= deadline: sys.exit(9)\n"
                    " time.sleep(0.005)\n"
                    "print(sys.argv[1])\n"
                    f"with open({str(activity)!r}, 'a') as stream: "
                    "stream.write(json.dumps(['end', time.monotonic()])+'\\n')\n")
                tool.chmod(0o700)
                self.assertEqual(quality_tools.run(
                    'tidy', self.root, self.build, str(tool), self.report,
                    parallel=budget), 0, self.report.read_text())
                active = maximum = 0
                events = [json.loads(line) for line in
                          activity.read_text().splitlines()]
                self.assertEqual(len(events), 2 * len(sources))
                for event, _ in sorted(events, key=lambda item: item[1]):
                    active += 1 if event == 'start' else -1
                    maximum = max(maximum, active)
                    self.assertGreaterEqual(active, 0)
                    self.assertLessEqual(active, budget)
                self.assertEqual(active, 0)
                self.assertEqual(maximum, budget)
                report = self.report.read_text()
                invocation_sources = [json.loads(line[len('Invocation: '):])[1]
                                      for line in report.splitlines()
                                      if line.startswith('Invocation: ')
                                      and '--version' not in line]
                self.assertEqual(invocation_sources, list(map(str, sources)))
                self.assertEqual(report.count('Exit code: 0'), len(sources))

    def test_parallel_timeout_keeps_failure_and_other_context_results(self):
        other = self.source.with_name('other.c')
        other.write_text('int other;\n')
        self.database([self.source, other])
        tool = self.root / 'timeout-analyzer'
        tool.write_text(
            f'#!{sys.executable}\nimport sys,time\n'
            "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
            f"if sys.argv[1] == {str(self.source)!r}: time.sleep(30)\n"
            "print('other-context-result')\n")
        tool.chmod(0o700)
        self.assertEqual(quality_tools.run('tidy', self.root, self.build, str(tool), self.report,
                             parallel=2, timeout=0.2), 1)
        report = self.report.read_text()
        self.assertIn('Exit code: 124', report)
        self.assertIn('other-context-result', report)

    def test_sigterm_cancels_active_trees_without_launching_queued_commands(self):
        import signal
        import time
        sources = [self.source.with_name(f'cancel{index}.c') for index in range(4)]
        for source in sources:
            source.write_text('int cancellation_fixture;\n')
        self.database(sources)
        tool = self.root / 'cancel-analyzer'
        tool.write_text(
            f'#!{sys.executable}\nimport pathlib,subprocess,sys,time,os\n'
            "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
            "source = pathlib.Path(sys.argv[1])\n"
            "parent = source.with_suffix('.parent.pid'); child = source.with_suffix('.child.pid')\n"
            "parent.write_text(str(os.getpid()))\n"
            "code = 'import os,pathlib,time; pathlib.Path(' + repr(str(child)) + ').write_text(str(os.getpid())); time.sleep(30)'\n"
            "subprocess.Popen([sys.executable, '-c', code])\n"
            "while not child.exists(): time.sleep(0.005)\n"
            "source.with_suffix('.ready').touch()\ntime.sleep(30)\n")
        tool.chmod(0o700)
        command = [sys.executable, str(Path(quality_tools.__file__).resolve()),
                   'tidy', '--root', str(self.root), '--build-dir', str(self.build),
                   '--tool', str(tool), '--report', str(self.report), '--parallel', '2']
        launched = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        identities = []
        try:
            deadline = time.monotonic() + 5
            while (len(list(self.source.parent.glob('cancel*.ready'))) < 2
                   and launched.poll() is None and time.monotonic() < deadline):
                time.sleep(0.01)
            self.assertEqual(len(list(self.source.parent.glob('cancel*.ready'))), 2)
            if Path('/proc/self/stat').is_file():
                identities = [quality_tools.process._linux_process(int(path.read_text()))
                              for path in self.source.parent.glob('cancel*.pid')]
            launched.send_signal(signal.SIGTERM)
            out, err = launched.communicate(timeout=8)
            self.assertEqual(launched.returncode, 130, out + err)
            receipts = list(self.report.parent.glob('analysis.contexts/run-*/*/analysis.command.json'))
            records = [json.loads(path.read_text()) for path in receipts]
            self.assertEqual(len(records), 4)
            self.assertTrue(all(record['outcome'] == 'cancelled' for record in records))
            self.assertTrue(all(record['withdrawal_complete'] for record in records))
            self.assertEqual(sum(record['child_returncode'] is not None for record in records), 2)
            self.assertEqual(len(list(self.source.parent.glob('cancel*.ready'))), 2)
        finally:
            if launched.poll() is None:
                launched.kill()
                launched.communicate(timeout=5)
            for identity in identities:
                if identity is not None:
                    current = quality_tools.process._linux_process(identity['pid'])
                    if current is not None and current['start_time'] == identity['start_time'] and current['state'] not in ('Z', 'X'):
                        os.kill(identity['pid'], signal.SIGKILL)

    def test_diagnostic_exit_fails(self):
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.tool(2), self.report), 1)
        self.assertIn("Exit code: 2", self.report.read_text())

    def test_crashed_tool_fails(self):
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(70), self.report), 1)

    def test_tool_version_failure_cannot_pass(self):
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0, 1), self.report), 1)

    def test_missing_tool_fails_and_retains_reason(self):
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, str(self.root / "missing"), self.report), 1)
        self.assertIn("Analysis execution failed", self.report.read_text())

    def test_zero_owned_scope_fails(self):
        external = self.root / "ext" / "vendor.c"
        external.parent.mkdir()
        external.write_text("int vendor;\n")
        self.database([external])
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.tool(0), self.report), 1)
        self.assertIn("zero owned translation units", self.report.read_text())

    def test_external_vendor_commands_excluded(self):
        self.database([self.source, Path("/tmp/foreign.c"), self.root / "vendors" / "sdk.c"])
        self.assertEqual(len(quality_tools.commands(self.root, self.build)), 1)

    def test_core_is_owned_and_external_product_is_not(self):
        runtime = self.root / "core" / "bootstrap.c"
        runtime.parent.mkdir()
        runtime.write_text("int bootstrap(void) { return 0; }\n")
        product = self.root / "products" / "private.c"
        product.parent.mkdir()
        product.write_text("int product_private;\n")
        self.database([self.source, runtime, product])
        self.assertEqual([entry['file'] for entry in quality_tools.commands(self.root, self.build)],
                         [str(self.source), str(runtime)])

    def robot_database(self, *, omit=None, power="power.c"):
        product = self.root / "tests/integration/robot"
        product.mkdir(parents=True, exist_ok=True)
        native = ("node.c", "run.c", "uart_only.c", "chassis.c")
        for name in (*native, "power.c", "scenario.c"):
            (product / name).write_text("int consumer;\n")
        (product / "native.toml").touch()
        (product / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.21)\nproject(consumer C)\n"
            "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n"
            f"add_library(power OBJECT node.c scenario.c {power})\n"
            "target_compile_definitions(power PRIVATE POWER_PROFILE=1)\n")
        self.database([self.source, *(product / p for p in native if p != omit)])
        return product

    def test_consumer_contexts_reach_both_analyzers(self):
        product = self.robot_database()
        for kind in ("tidy", "cppcheck"):
            with self.subTest(kind=kind):
                self.assertEqual(quality_tools.run(
                    kind, self.root, self.build, self.tool(0), self.report,
                    parallel=2), 0, self.report.read_text())
                calls = [json.loads(line.removeprefix("Invocation: "))
                         for line in self.report.read_text().splitlines()
                         if line.startswith("Invocation: ")]
                self.assertEqual(len(calls), 8)
                databases = [(Path(cmd[cmd.index("-p") + 1]) / "compile_commands.json"
                              if kind == "tidy" else Path(cmd[1].split("=", 1)[1]))
                             for cmd in calls]
                actual = [json.loads(path.read_text())[0] for path in databases]
                self.assertCountEqual([Path(row["file"]) for row in actual],
                                      [self.source, product / "node.c", *product.glob("*.c")])
                node = [row for row in actual if Path(row["file"]).name == "node.c"]
                self.assertCountEqual(["-DPOWER_PROFILE=1" in quality_tools.compilation_arguments(r)
                                       for r in node], [False, True])
                if kind == "tidy":
                    header_filter = next(a.split("=", 1)[1] for a in calls[0]
                                         if a.startswith("--header-filter="))
                    self.assertRegex(str(product / "node.h"), header_filter)
                    self.assertNotRegex(str(product.parent / "other/test.h"), header_filter)
                record = json.loads(self.report.with_suffix(".schedule.json").read_text())
                quality_tools.validate_consumers(self.root, record)
                row = next(r for r in record["contexts"] if r["source"].endswith("/run.c"))
                row["source"] = "tests/integration/robot/uart_only.c"
                with self.assertRaisesRegex(ValueError, "consumer"):
                    quality_tools.validate_consumers(self.root, record)

    def qualification_fixture(self, kind, *, omit_production=False):
        from scripts.ci.qualification.evidence import read_reports
        from tools.evidence.common import atomic_json, digest
        from tools.evidence.identity import canonical_digest

        self.robot_database()
        native = self.build / "native-debug"
        native.mkdir(exist_ok=True)
        database = native / "compile_commands.json"
        entries = json.loads((self.build / database.name).read_bytes())
        atomic_json(database, entries[1:] if omit_production else entries)
        name = "clang-tidy" if kind == "tidy" else kind
        tool = Path(self.tool(0)).rename(self.root / ("clang-tidy-14" if kind == "tidy" else kind))
        path = self.build / "quality" / (name + ".txt")
        self.assertEqual(quality_tools.run(kind, self.root, native, str(tool), path,
                                           parallel=2), 0, path.read_text())
        schedule = path.with_suffix(".schedule.json")
        record = json.loads(schedule.read_bytes())
        if omit_production:
            # All remaining inner commands are genuine successes. A count and a
            # matching database hash alone cannot expose the missing unit.
            atomic_json(database, entries)
            record["database_sha256"] = digest(database)
            record["plan_sha256"] = canonical_digest({
                k: v for k, v in record.items()
                if k not in ("status", "results", "completed", "plan_sha256")
            })

        def admit():
            atomic_json(schedule, record)
            row = {"id": kind, "reports": [schedule.relative_to(self.build).as_posix()]}
            return read_reports(self.build, row, {}, root=self.root)

        return record, admit

    def test_analyzer_qualification_rebuilds_full_membership_from_both_databases(self):
        for kind in ("tidy", "cppcheck"):
            with self.subTest(kind=kind):
                _, admit = self.qualification_fixture(kind, omit_production=True)
                with self.assertRaisesRegex(ValueError, "analysis plan"):
                    admit()

    def test_analyzer_qualification_rejects_replayed_contexts_and_unclaimed_attempts(self):
        record, admit = self.qualification_fixture("tidy")
        self.assertTrue(admit())
        paths = [Path(r["receipt"]["path"]) for r in record["results"]]
        attempts = [json.loads(path.read_bytes()) for path in paths]
        start = min(r["started_ns"] for r in attempts)
        end = max(r["finished_ns"] for r in attempts)
        directory = self.build / "quality"
        quality_tools.validate_execution(self.root, record, directory, window=(start, end))
        for window in ((start + 1, end), (start, end - 1)):
            with self.subTest(window=window), self.assertRaisesRegex(ValueError, "window"):
                quality_tools.validate_execution(self.root, record, directory, window=window)
        extra = paths[0].parents[1] / "retry"
        extra.mkdir()
        shutil.copyfile(paths[0], extra / "receipt.json")
        with self.assertRaisesRegex(ValueError, "attempts"):
            admit()

    def test_analyzer_qualification_checks_actual_receipts_and_context_databases(self):
        from tools.evidence.common import atomic_json, file_identity

        for kind in ("tidy", "cppcheck"):
            record, admit = self.qualification_fixture(kind)
            self.assertTrue(admit())
            result = record["results"][0]
            receipt = Path(result["receipt"]["path"])
            original = json.loads(receipt.read_bytes())
            context = receipt.parents[2]
            for path in (receipt, receipt.with_name("stdout.txt"),
                         receipt.with_name("stderr.txt"), context / "compile_commands.json",
                         context.parent / "power/compile_commands.json",
                         self.build / "native-debug/compile_commands.json"):
                with self.subTest(kind=kind, altered=path.name):
                    before = path.read_bytes()
                    path.write_bytes(before + b" ")
                    try:
                        with self.assertRaises(ValueError):
                            admit()
                    finally:
                        path.write_bytes(before)
            for change in ({"outcome": "timed_out", "exit_code": 124},
                           {"child_returncode": False}, {"cwd": str(self.build)},
                           {"command": [str(self.root / "unused"), "--version"]}):
                with self.subTest(kind=kind, change=change):
                    atomic_json(receipt, {**original, **change})
                    result["receipt"] = file_identity(receipt)
                    with self.assertRaises(ValueError):
                        admit()
            receipt.unlink()
            with self.assertRaises((FileNotFoundError, ValueError)):
                admit()

    def test_missing_consumer_context_fails_even_when_other_node_is_present(self):
        for missing in ("node.c", "run.c", "uart_only.c", "chassis.c", "power.c"):
            with self.subTest(missing=missing):
                self.robot_database(omit=missing, power="" if missing == "power.c" else "power.c")
                self.assertEqual(quality_tools.run(
                    "tidy", self.root, self.build, self.tool(0), self.report), 1)
                self.assertIn(missing, self.report.read_text())
                self.assertFalse(self.report.with_suffix(".schedule.json").exists())

    def test_new_uncovered_consumer_cannot_be_silently_ignored(self):
        product = self.robot_database()
        (product / "new_role.c").write_text("int unregistered;\n")
        self.assertEqual(quality_tools.run(
            "cppcheck", self.root, self.build, self.tool(0), self.report), 1)
        self.assertIn("new_role.c", self.report.read_text())

    def test_consumer_configuration_failure_prevents_analysis(self):
        product = self.robot_database()
        (product / "CMakeLists.txt").write_text('message(FATAL_ERROR "invalid consumer")\n')
        self.assertEqual(quality_tools.run(
            "tidy", self.root, self.build, self.tool(0), self.report), 1)
        self.assertIn("consumer", self.report.read_text())
        self.assertFalse(self.report.with_suffix(".schedule.json").exists())

    def test_public_consumers_and_hosted_implementations_use_real_database_entries(self):
        files = [
            "cmake/package/verification/io_evolution/consumers/native-time-pair.c",
            "cmake/package/verification/mcuboot_boot/public_key.c",
            "tests/integration/c_api/native_io_test.c",
            "tests/integration/esp_idf/main/main.c",
            "integrations/esp_idf/nexus_connect/station.c",
        ]
        for name in files:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("int unit;\n")
        self.database([self.source, *(self.root / name for name in files)])
        selected = quality_tools.commands(self.root, self.build)
        self.assertEqual([r["nexus_production_source"] for r in selected[1:]], files)
        self.assertEqual([r["nexus_analysis_scope"] for r in selected[1:]],
                         ["public-consumer"] * 4 + ["production"])

    def test_native_public_consumers_need_an_actual_command(self):
        self.robot_database()
        for name in ("tests/integration/c_api/new.c",
                     "cmake/package/verification/io_evolution/consumers/native-time-pair.c"):
            with self.subTest(name=name):
                new = self.root / name
                new.parent.mkdir(parents=True)
                new.write_text("int next;\n")
                self.assertEqual(quality_tools.run(
                    "tidy", self.root, self.build, self.tool(0), self.report), 1)
                self.assertIn(name, self.report.read_text())
                new.unlink()

    def test_consumer_results_must_match_actual_input_contexts(self):
        product = self.robot_database()
        self.assertEqual(quality_tools.run(
            "tidy", self.root, self.build, self.tool(0), self.report), 0)
        record = json.loads(self.report.with_suffix(".schedule.json").read_text())
        first, second = [r for r in record["contexts"] if r["source"].endswith("/node.c")]
        results = record["results"]
        for row, key, value in (
            (record, "consumer_database_sha256", None),
            (first, "identity", second["identity"]),
            (first, "context_id", second["context_id"]),
            (first, "context_id", ""),
            (results[first["index"]], "database_sha256",
             results[second["index"]]["database_sha256"]),
        ):
            with self.subTest(key=key), patch.dict(row, {key: value}):
                with self.assertRaises(ValueError):
                    quality_tools.validate_consumers(self.root, record)
        (product / "power.c").write_text("int changed;\n")
        with self.assertRaisesRegex(ValueError, "consumer"):
            quality_tools.validate_consumers(self.root, record)

    def test_consumer_source_arguments_resolve_in_the_compiler_directory(self):
        product = self.robot_database()
        database = self.build / "compile_commands.json"
        rows = json.loads(database.read_text())
        rows[1].update(directory=str(product), file="node.c",
                       arguments=["cc", "-c", "node.c"])
        database.write_text(json.dumps(rows))
        self.assertEqual(quality_tools.commands(self.root, self.build)[1]["file"],
                         str(product / "node.c"))
        rows[1]["arguments"][-1] = "run.c"
        database.write_text(json.dumps(rows))
        with self.assertRaisesRegex(ValueError, "translation unit"):
            quality_tools.commands(self.root, self.build)

    def test_consumer_logical_identity_survives_relocation_but_not_macro_changes(self):
        previous = None
        for suffix in ("a", "b"):
            root = self.root / suffix
            source = root / "tests/integration/robot/run.c"
            directory = root / ("build-" + suffix)
            source.parent.mkdir(parents=True)
            source.write_text("int consumer;\n")
            directory.mkdir()
            rows = [{"directory": str(directory), "file": str(source),
                     "arguments": ["cc", f"-I{directory}/generated", f"-I{root}/core",
                                   f"-DMODE={mode}", "-c", str(source)]}
                    for mode in ("a", "b")]
            (directory / "compile_commands.json").write_text(json.dumps(rows))
            selected = quality_tools.commands(root, directory)
            contexts = quality_tools.analysis_contexts(selected)
            plan = quality_tools.analysis_plan("tidy", root, selected, contexts, 1, "a" * 64)
            self.assertTrue(all(r.get("context_id") for r in plan["contexts"]))
            pair = [r["context_id"] for r in plan["contexts"]]
            self.assertNotEqual(*pair)
            if previous:
                self.assertEqual(pair, previous)
            previous = pair

    def test_shared_driver_in_actual_cmake_database_is_owned(self):
        self.assertIsNotNone(shutil.which("cmake"),
                             "CMake is required for the real database contract")
        source = self.root / "soc/stm32/common/i2c_v1_async/i2c_v1_async.c"
        source.parent.mkdir(parents=True)
        source.write_text("int shared_driver;\n")
        external = self.root / "vendors/fixture/driver.c"
        external.parent.mkdir(parents=True)
        external.write_text("int external_driver;\n")
        (self.root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.21)\n"
            "project(shared_driver_analysis_scope C)\n"
            "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n"
            "add_library(owned OBJECT components/sample.c "
            "soc/stm32/common/i2c_v1_async/i2c_v1_async.c)\n"
            "add_library(external OBJECT vendors/fixture/driver.c)\n")
        configured = subprocess.run(
            ["cmake", "-S", str(self.root), "-B", str(self.build)],
            capture_output=True, text=True, timeout=60)
        self.assertEqual(configured.returncode, 0,
                         configured.stdout + configured.stderr)
        raw = json.loads((self.build / "compile_commands.json").read_text())
        actual = next(entry for entry in raw if entry["file"] == str(source))
        selected = quality_tools.commands(self.root, self.build)
        self.assertEqual({entry["file"] for entry in selected},
                         {str(self.source), str(source)})
        driver = next(entry for entry in selected
                      if entry["file"] == str(source))
        self.assertEqual(driver["nexus_analysis_scope"], "production")
        self.assertEqual(driver["nexus_production_source"],
                         "soc/stm32/common/i2c_v1_async/i2c_v1_async.c")
        self.assertEqual(quality_tools.compilation_entry(driver), actual)

    def test_tidy_header_filter_includes_shared_driver_headers(self):
        header = self.root / "soc/stm32/common/i2c_v1_async/i2c_v1_async.h"
        header.parent.mkdir(parents=True)
        header.write_text("extern int shared_driver;\n")
        self.assertEqual(quality_tools.run("tidy", self.root, self.build,
                             self.tool(0), self.report), 0)
        argv = json.loads(next(line.removeprefix("Invocation: ")
                               for line in self.report.read_text().splitlines()
                               if line.startswith("Invocation: ")))
        expression = next(argument.removeprefix("--header-filter=")
                          for argument in argv
                          if argument.startswith("--header-filter="))
        self.assertRegex(str(header), expression)
        self.assertNotRegex(str(self.root / "vendors/fixture/driver.h"),
                            expression)
        self.assertNotRegex(str(self.root / "drivers-extra/driver.h"),
                            expression)

    def test_owned_posix_event_support_is_analyzed(self):
        support = self.root / "tests/integration/kernels/os_freertos_runtime/posix_event.c"
        support.parent.mkdir(parents=True)
        support.write_text("int event_support;\n")
        self.database([support])
        selected = quality_tools.commands(self.root, self.build)
        self.assertEqual(len(selected), 1)
        self.assertEqual(selected[0]["nexus_analysis_scope"], "host-model")
        self.assertEqual(selected[0]["nexus_production_source"],
                         "tests/integration/kernels/os_freertos_runtime/posix_event.c")

    def test_owned_posix_idle_signal_progress_is_analyzed(self):
        support = self.root / "tests/integration/kernels/os_freertos_runtime/posix_idle.c"
        support.parent.mkdir(parents=True)
        support.write_text("int idle_support;\n")
        self.database([support])
        selected = quality_tools.commands(self.root, self.build)
        self.assertEqual(len(selected), 1)
        self.assertEqual(selected[0]["nexus_analysis_scope"], "host-model")
        self.assertEqual(selected[0]["nexus_production_source"],
                         "tests/integration/kernels/os_freertos_runtime/posix_idle.c")

    def test_register_models_use_actual_production_compilation_entries(self):
        source = self.root / "soc/stm32/stm32f4/drivers/uart/uart.c"
        source.parent.mkdir(parents=True)
        source.write_text("int production_driver;\n")
        model = self.root / "tests/integration/providers/stm32_io_test.c"
        model.parent.mkdir(parents=True)
        model.write_text("int model_test;\n")
        entries = [
            {"file": str(source), "directory": str(self.root),
             "arguments": ["cc", "-DNX_REGISTER_MODEL=1", "-c", str(source)]},
            {"file": str(source), "directory": str(self.root),
             "arguments": ["cc", "-DSTM32F407xx=1", "-c", str(source)]},
            {"file": str(model), "directory": str(self.root),
             "arguments": ["cc", "-c", str(model)]},
        ]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        selected = quality_tools.commands(self.root, self.build)
        self.assertEqual(len(selected), 2)
        self.assertEqual(selected[0]["arguments"][1], "-DNX_REGISTER_MODEL=1")
        self.assertEqual(selected[1]["arguments"][1], "-DSTM32F407xx=1")
        self.assertTrue(all(e["nexus_analysis_scope"] == "production" for e in selected))

    def test_malformed_database_fails(self):
        (self.build / "compile_commands.json").write_text("{}")
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0), self.report), 1)

    def test_missing_owned_source_fails(self):
        self.source.unlink()
        self.assertEqual(quality_tools.run("tidy", self.root, self.build, self.tool(0), self.report), 1)

    def compiler(self, name="fixture-gcc", identity="17", failure=0, empty=False):
        path = self.root / name
        log = self.root / (name + ".queries.jsonl")
        lines = "" if empty else f"#define __GNUC__ {identity}\n#define __SIZEOF_POINTER__ {{size}}\n#define {{target_macro}} 1\n#define __INTPTR_MAX__ {{signed_max}}\n#define __UINTPTR_MAX__ {{unsigned_max}}\n#define __INT32_C(x) x\n#define PROJECT_ONLY 123\n"
        path.write_text(
            f"#!{sys.executable}\nimport json, sys\n"
            f"with open({str(log)!r}, 'a') as log: log.write(json.dumps(sys.argv[1:]) + '\\n')\n"
            "if '--version' in sys.argv:\n print('fixture compiler identity'); sys.exit(0)\n"
            f"if {failure}: sys.exit({failure})\n"
            "assert '-E' in sys.argv and '-dM' in sys.argv and sys.argv[-1] == '-'\n"
            "assert '-c' not in sys.argv and '-o' not in sys.argv\n"
            "query_input = sys.stdin.read()\n"
            "arm = '--target=arm-fixture' in sys.argv\n"
            "size = '4' if arm else '8'\n"
            "signed_max = '2147483647' if arm else '9223372036854775807L'\n"
            "unsigned_max = '4294967295U' if arm else '18446744073709551615UL'\n"
            "target_macro = '__arm__' if arm else '__x86_64__'\n"
            f"print({lines!r}.format(size=size, target_macro=target_macro, signed_max=signed_max, unsigned_max=unsigned_max), end='')\n"
            "if '#include <stdint.h>' in query_input:\n"
            " print('#define INTPTR_MAX __INTPTR_MAX__\\n#define UINTPTR_MAX __UINTPTR_MAX__')\n")
        path.chmod(0o700)
        return str(path), log

    def recording_analyzer(self):
        path = self.root / "recording-analyzer"
        self.analyzer_log = self.root / "analyzer.jsonl"
        path.write_text(
            f"#!{sys.executable}\nimport json, sys\n"
            "if '--version' in sys.argv: print('fixture cppcheck'); sys.exit(0)\n"
            f"with open({str(self.analyzer_log)!r}, 'a') as log: log.write(json.dumps(sys.argv[1:]) + '\\n')\n"
            "assert any(a.startswith('-D__GNUC__=') for a in sys.argv)\n"
            "assert not any(a.startswith('-DPROJECT_ONLY=') or a.startswith('-D__INT32_C') for a in sys.argv)\n"
            "print('fixture analysis executed')\n")
        path.chmod(0o700)
        return str(path)

    def test_cppcheck_reuses_only_same_run_compiler_observations(self):
        driver, log = self.compiler()
        second = self.source.with_name('second.c')
        second.write_text('int second(void) { return 2; }\n')
        entries = [
            {'directory': str(self.root), 'file': str(source),
             'arguments': [driver, '-std=c11', '-c', str(source)]}
            for source in (self.source, second)
        ]
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        tool = self.recording_analyzer()
        self.assertEqual(quality_tools.run(
            'cppcheck', self.root, self.build, tool, self.report, parallel=2), 0)
        self.assertEqual(len(self.analyzer_log.read_text().splitlines()), 2)
        self.assertLessEqual(len(log.read_text().splitlines()), 6,
                             'one observation and one closing ABI validation')
        # A later invocation observes the compiler anew, never an old success.
        self.compiler(identity='23')
        self.assertEqual(quality_tools.run(
            'cppcheck', self.root, self.build, tool, self.report, parallel=2), 0)
        self.assertLessEqual(len(log.read_text().splitlines()), 12)
        rows = [json.loads(line) for line in
                self.analyzer_log.read_text().splitlines()]
        self.assertTrue(all('-D__GNUC__=23' in row for row in rows[2:]))

    def test_changed_compiler_invalidates_shared_observations(self):
        driver, _ = self.compiler()
        second = self.source.with_name('second.c')
        second.write_text('int second(void) { return 2; }\n')
        entries = [
            {'directory': str(self.root), 'file': str(source),
             'arguments': [driver, '-c', str(source)]}
            for source in (self.source, second)
        ]
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        tool = self.root / 'compiler-changing-analyzer'
        tool.write_text(
            f'#!{sys.executable}\nimport pathlib,sys\n'
            "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
            f"pathlib.Path({driver!r}).write_text('#!{sys.executable}\\nimport sys\\nsys.exit(42)\\n')\n")
        tool.chmod(0o700)
        self.assertEqual(quality_tools.run(
            'cppcheck', self.root, self.build, str(tool), self.report), 1,
            'replacement must invalidate the shared compiler observation')

    def test_closing_compiler_cancellation_preserves_exit_130(self):
        driver, log = self.compiler()
        compiler = Path(driver)
        compiler.write_text(compiler.read_text().replace(
            "if '--version' in sys.argv:\n print('fixture compiler identity'); sys.exit(0)",
            "if '--version' in sys.argv:\n"
            f" rows=[json.loads(line) for line in open({str(log)!r})]\n"
            " if sum('--version' in row for row in rows) > 1:\n"
            "  import os,signal,time\n"
            "  os.kill(os.getppid(),signal.SIGTERM); time.sleep(0.2)\n"
            " print('fixture compiler identity'); sys.exit(0)"))
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'arguments': [driver, '-c', str(self.source)]}]))
        self.assertEqual(quality_tools.run(
            'cppcheck', self.root, self.build, self.recording_analyzer(),
            self.report), 130)

    def test_cppcheck_shares_foreign_inventory_without_merging_analysis(self):
        driver, _ = self.compiler()
        second = self.source.with_name('second.c')
        second.write_text('int second(void) { return 2; }\n')
        headers = self.root / 'vendors/fixture/include'
        headers.mkdir(parents=True)
        header = headers / 'header.h'
        header.write_text('typedef unsigned fixture_word;\n')
        entries = [
            {'directory': str(self.root), 'file': str(source),
             'arguments': [driver, '-isystem', str(headers), '-c', str(source)]}
            for source in (self.source, second)
        ]
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        with patch.object(quality_tools, 'external_system_headers',
                          wraps=quality_tools.external_system_headers) as scan:
            self.assertEqual(quality_tools.run(
                'cppcheck', self.root, self.build, self.recording_analyzer(),
                self.report, parallel=2), 0)
            self.assertLessEqual(scan.call_count, 2,
                                 'one inventory plus its closing validation')
        self.assertEqual(len(self.analyzer_log.read_text().splitlines()), 2)
        self.assertIn(str(header), self.report.read_text())

    def test_changed_foreign_alias_cannot_hide_owned_diagnostics(self):
        driver, _ = self.compiler()
        second = self.source.with_name('second.c')
        second.write_text('int second(void) { return 2; }\n')
        owned = self.root / 'os/owned.h'
        owned.parent.mkdir()
        owned.write_text('extern int dangerous(void);\n')
        alias = self.root / 'vendors/fixture/include/alias.h'
        alias.parent.mkdir(parents=True)
        alias.write_text('extern int foreign(void);\n')
        entries = [
            {'directory': str(self.root), 'file': str(source),
             'arguments': [driver, '-isystem', str(alias.parent),
                           '-c', str(source)]}
            for source in (self.source, second)
        ]
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        tool = self.root / 'alias-changing-analyzer'
        tool.write_text(
            f'#!{sys.executable}\nimport pathlib,sys\n'
            "if '--version' in sys.argv: print('fixture'); sys.exit(0)\n"
            f'alias=pathlib.Path({str(alias)!r})\n'
            'if not alias.is_symlink():\n'
            f' alias.unlink(); alias.symlink_to({str(owned)!r}); sys.exit(0)\n'
            f"sys.exit(0 if {'--suppress=*:' + str(alias)!r} in sys.argv else 2)\n")
        tool.chmod(0o700)
        self.assertEqual(quality_tools.run(
            'cppcheck', self.root, self.build, str(tool), self.report), 1,
            'changed ownership must invalidate earlier header exclusions')

    def test_cppcheck_imports_actual_compiler_and_target_per_duplicate_source(self):
        first, first_log = self.compiler("one-gcc", "17")
        second, second_log = self.compiler("two-gcc", "23")
        entries = [
            {"directory": str(self.root), "file": str(self.source), "arguments": [first, "--target=arm-fixture", "-mabi=ilp32", "-std=c11", "-o", "discard.o", "-c", str(self.source)]},
            {"directory": str(self.root), "file": str(self.source), "arguments": [second, "--target=x86-fixture", "-std=c11", "-c", str(self.source)]},
        ]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 0)
        analyzed = [json.loads(line) for line in self.analyzer_log.read_text().splitlines()]
        self.assertEqual(len(analyzed), 2)
        self.assertIn("--check-level=exhaustive", analyzed[0])
        self.assertIn("-D__GNUC__=17", analyzed[0])
        self.assertIn("-D__arm__=1", analyzed[0])
        self.assertIn("-D__SIZEOF_POINTER__=4", analyzed[0])
        self.assertIn("-D__UINTPTR_MAX__=4294967295U", analyzed[0])
        self.assertIn("-D__INTPTR_MAX__=2147483647", analyzed[0])
        self.assertIn("-DUINTPTR_MAX=__UINTPTR_MAX__", analyzed[0])
        self.assertIn("-DINTPTR_MAX=__INTPTR_MAX__", analyzed[0])
        self.assertNotIn("-D__x86_64__=1", analyzed[0])
        self.assertIn("-D__GNUC__=23", analyzed[1])
        self.assertIn("-D__SIZEOF_POINTER__=8", analyzed[1])
        self.assertIn("-D__UINTPTR_MAX__=18446744073709551615UL", analyzed[1])
        self.assertIn("-D__INTPTR_MAX__=9223372036854775807L", analyzed[1])
        self.assertNotIn("-D__arm__=1", analyzed[1])
        query = json.loads(first_log.read_text().splitlines()[-1])
        self.assertIn("-mabi=ilp32", query)
        self.assertIn("--target=arm-fixture", query)
        self.assertIn("Compiler predefined output SHA256:", self.report.read_text())
        self.assertIn("Compiler stdint output SHA256:", self.report.read_text())

    def test_missing_standard_pointer_limits_fail_before_analysis(self):
        driver, _ = self.compiler()
        path = Path(driver)
        path.write_text(path.read_text().replace("if '#include <stdint.h>' in query_input:", "if False:"))
        entries = [{"directory": str(self.root), "file": str(self.source),
                    "arguments": [driver, "-c", str(self.source)]}]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 1)
        self.assertFalse(self.analyzer_log.exists())
        self.assertIn("compiler stdint pointer limit scope is incomplete", self.report.read_text())

    def test_unobserved_pointer_limit_dependency_fails_before_analysis(self):
        driver, _ = self.compiler()
        path = Path(driver)
        path.write_text(path.read_text().replace("UINTPTR_MAX __UINTPTR_MAX__", "UINTPTR_MAX UNKNOWN_ABI_LIMIT"))
        entries = [{"directory": str(self.root), "file": str(self.source),
                    "arguments": [driver, "-c", str(self.source)]}]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 1)
        self.assertFalse(self.analyzer_log.exists())
        self.assertIn("unobserved dependency", self.report.read_text())

    def test_command_string_with_spaces_uses_argv_without_shell(self):
        driver, log = self.compiler()
        spaced = self.source.with_name("source with spaces.c")
        spaced.write_text("int sample;\n")
        marker = self.root / "shell-marker"
        argv = [driver, "--target=arm-fixture", "-DOPAQUE=a;touch " + str(marker), "-c", str(spaced)]
        (self.build / "compile_commands.json").write_text(json.dumps([
            {"directory": str(self.root), "file": str(spaced), "command": shlex.join(argv)}]))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 0)
        self.assertFalse(marker.exists())
        self.assertIn(argv[2], json.loads(log.read_text().splitlines()[-1]))

    def test_analyzer_databases_preserve_two_actual_cmake_compilation_contexts(self):
        self.assertIsNotNone(shutil.which('cmake'), 'CMake is required for the real database contract')
        self.assertIsNotNone(shutil.which('cc'), 'A C compiler is required for the real consumer')
        for profile, value in (('first', 17), ('second', 23)):
            directory = self.root / ('headers ' + profile) / 'owned'
            directory.mkdir(parents=True)
            (directory / 'context.h').write_text(f'#define EXPECTED_VALUE {value}\n')
        self.source.write_text(
            '#include "owned/context.h"\n'
            '_Static_assert(PROFILE_VALUE == EXPECTED_VALUE, "wrong include/define context");\n'
            'int sample(void) { return PROFILE_VALUE; }\n')
        (self.root / 'CMakeLists.txt').write_text(
            'cmake_minimum_required(VERSION 3.21)\nproject(quality_database_contract C)\n'
            'set(CMAKE_C_STANDARD 11)\nset(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
            'add_library(first OBJECT components/sample.c)\n'
            'target_include_directories(first PRIVATE "${CMAKE_SOURCE_DIR}/headers first")\n'
            'target_compile_definitions(first PRIVATE PROFILE_VALUE=17)\n'
            'add_library(second OBJECT components/sample.c)\n'
            'target_include_directories(second PRIVATE "${CMAKE_SOURCE_DIR}/headers second")\n'
            'target_compile_definitions(second PRIVATE PROFILE_VALUE=23)\n')
        for argv in (['cmake', '-S', str(self.root), '-B', str(self.build)],
                     ['cmake', '--build', str(self.build), '--parallel', '2']):
            result = subprocess.run(argv, text=True, capture_output=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        tool = self.root / 'strict-database-consumer'
        log = self.root / 'database-consumer.jsonl'
        tool.write_text(
            f'#!{sys.executable}\nimport json, pathlib, shlex, subprocess, sys\n'
            "if '--version' in sys.argv: print('process fixture with real compiler'); sys.exit(0)\n"
            "args = sys.argv[1:]\n"
            "database = (pathlib.Path(args[args.index('-p') + 1]) / 'compile_commands.json' "
            "if '-p' in args else pathlib.Path(next(a.split('=', 1)[1] for a in args if a.startswith('--project='))))\n"
            "entries = json.loads(database.read_text())\nassert len(entries) == 1\n"
            "entry = entries[0]\n"
            "assert set(entry) <= {'directory', 'file', 'command', 'arguments', 'output'}, 'unknown compilation database key'\n"
            "argv = entry.get('arguments') or shlex.split(entry['command'])\n"
            # Consume the original compile invocation, rather than reconstructing
            # flags in the fixture. Header lookup and the C static assertion
            # independently verify that both target contexts remain intact.
            "result = subprocess.run(argv, cwd=entry['directory'])\n"
            f"with open({str(log)!r}, 'a') as output: output.write(json.dumps(entry) + '\\n')\n"
            "sys.exit(result.returncode)\n")
        tool.chmod(0o700)
        for kind in ('tidy', 'cppcheck'):
            with self.subTest(kind=kind):
                log.unlink(missing_ok=True)
                self.assertEqual(quality_tools.run(kind, self.root, self.build, str(tool), self.report), 0,
                                 self.report.read_text())
                consumed = [json.loads(line) for line in log.read_text().splitlines()]
                self.assertEqual(len(consumed), 2)
                self.assertIn('PROFILE_VALUE=17', consumed[0].get('command', ''))
                self.assertIn('PROFILE_VALUE=23', consumed[1].get('command', ''))
                self.assertIn('Source scope:', self.report.read_text())

    def test_compiler_query_failure_never_runs_analysis(self):
        driver, _ = self.compiler(failure=71)
        self.database([self.source])
        entries = json.loads((self.build / "compile_commands.json").read_text())
        entries[0]["arguments"][0] = driver
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        tool = self.recording_analyzer()
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, tool, self.report), 1)
        self.assertFalse(self.analyzer_log.exists())
        self.assertIn("Compiler query exit code: 71", self.report.read_text())

    def test_empty_compiler_predefines_never_pass(self):
        driver, _ = self.compiler(empty=True)
        entries = [{"directory": str(self.root), "file": str(self.source), "arguments": [driver, "-c", str(self.source)]}]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 1)
        self.assertIn("query failed or empty", self.report.read_text())

    def test_missing_compiler_never_passes(self):
        entries = [{"directory": str(self.root), "file": str(self.source), "arguments": [str(self.root / "missing-gcc"), "-c", str(self.source)]}]
        (self.build / "compile_commands.json").write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run("cppcheck", self.root, self.build, self.recording_analyzer(), self.report), 1)
        self.assertFalse(self.analyzer_log.exists())

    def test_language_and_target_flags_preserved_without_compile_outputs(self):
        entry = {"directory": str(self.root), "file": str(self.source),
                 "arguments": ["arm-none-eabi-gcc", "-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard", "-x", "c++", "-DREAL=1", "-UOTHER", "-Iinclude", "-MMD", "-MF", "deps.d", "-MT", "target", "-oresult.o", "-c", str(self.source)]}
        version, query = quality_tools.compiler_query(entry)
        self.assertEqual(version, ["arm-none-eabi-gcc", "--version"])
        for flag in ("-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard", "-DREAL=1", "-UOTHER", "-Iinclude", "c++"):
            self.assertIn(flag, query)
        for flag in ("-MMD", "-MF", "deps.d", "-MT", "target", "-oresult.o", "-c", str(self.source)):
            self.assertNotIn(flag, query)

    def test_unsupported_response_file_fails_closed(self):
        entry = {"directory": str(self.root), "file": str(self.source), "arguments": ["cc", "@unexpanded.rsp", "-c", str(self.source)]}
        with self.assertRaises(ValueError):
            quality_tools.compiler_query(entry)

    def cppcheck_importer_fixture(self):
        """Model the observed 2.13 importer boundary, use the real compiler."""
        tool = self.root / 'system-import-consumer'
        self.analyzer_log = self.root / 'system-consumer.jsonl'
        tool.write_text(
            f'#!{sys.executable}\nimport json, pathlib, shlex, subprocess, sys\n'
            "if '--version' in sys.argv: print('Cppcheck importer boundary fixture'); sys.exit(0)\n"
            "database = pathlib.Path(next(a.split('=', 1)[1] for a in sys.argv if a.startswith('--project=')))\n"
            "entries = json.loads(database.read_text()); assert len(entries) == 1\n"
            "entry = entries[0]; argv = entry.get('arguments') or shlex.split(entry['command'])\n"
            # Actual Cppcheck 2.13 ignores these compilation-database arguments.
            # All other flags/configuration remain intact in this process model.
            "imported = []; index = 0\n"
            "while index < len(argv):\n"
            " if argv[index] == '-isystem': index += 2; continue\n"
            " if argv[index].startswith('-isystem'): index += 1; continue\n"
            " if argv[index] == '-include': index += 2; continue\n"
            " if argv[index].startswith('-include'): index += 1; continue\n"
            " if argv[index] in ('-I', '-D', '-U', '-o', '-x'):\n"
            "  imported.extend(argv[index:index + 2]); index += 2; continue\n"
            " imported.append(argv[index]); index += 1\n"
            # Simplecpp 2.13 pushes --include files onto a LIFO stack. The
            # production wrapper must preserve GNU's original include order.
            " forced = [arg.split('=', 1)[1] for arg in sys.argv if arg.startswith('--include=')]\n"
            " imported[1:1] = [part for header in reversed(forced) for part in ('-include', header)]\n"
            "result = subprocess.run(imported, cwd=entry['directory'])\n"
            f"with open({str(self.analyzer_log)!r}, 'a') as log: log.write(json.dumps(entry) + '\\n')\n"
            "sys.exit(result.returncode)\n")
        tool.chmod(0o700)
        return str(tool)

    def test_cppcheck_forced_headers_preserve_order_cwd_and_duplicate_context(self):
        self.source.write_text(
            '#if VALUE != EXPECTED || ORDER != 2\n'
            '#error "forced header context lost"\n'
            '#endif\nint sample(void) { return VALUE; }\n')
        entries = []
        for label, value in [('first', 17), ('second', 23)]:
            directory = self.root / ('working ' + label)
            directory.mkdir()
            (directory / 'first header.h').write_text(
                f'#define VALUE {value}\n#define ORDER 1\n')
            (directory / 'second header.h').write_text(
                '#if ORDER != 1\n#error "forced include order changed"\n'
                '#endif\n#undef ORDER\n#define ORDER 2\n')
            argv = ['cc', f'-DEXPECTED={value}', '-includefirst header.h',
                    '-include', 'second header.h', '-std=c11',
                    '-c', str(self.source), '-o', str(directory / 'sample.o')]
            real = subprocess.run(argv, cwd=directory, capture_output=True,
                                  text=True, timeout=30)
            self.assertEqual(real.returncode, 0, real.stdout + real.stderr)
            entries.append({'directory': str(directory),
                            'file': str(self.source), 'arguments': argv})
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())
        self.assertEqual(json.loads((self.build / 'compile_commands.json').read_text()), entries)

    def test_cppcheck_forced_header_uses_actual_compiler_search_order(self):
        regular = self.root / 'regular headers'
        system = self.root / 'system headers'
        regular.mkdir(); system.mkdir()
        (regular / 'context.h').write_text('#define VALUE 17\n')
        (system / 'context.h').write_text('#error "wrong include priority"\n')
        self.source.write_text(
            '#if VALUE != 17\n#error "forced header missing"\n'
            '#endif\nint sample(void) { return VALUE; }\n')
        argv = ['cc', '-isystem', str(system), '-I', str(regular),
                '-include', 'context.h', '-std=c11', '-c', str(self.source),
                '-o', str(self.root / 'sample.o')]
        real = subprocess.run(argv, cwd=self.root, capture_output=True,
                              text=True, timeout=30)
        self.assertEqual(real.returncode, 0, real.stdout + real.stderr)
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'command': shlex.join(argv)}]))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())

    def test_cppcheck_forced_header_diagnostic_is_retained(self):
        header = self.root / 'owned.h'
        header.write_text('#ifndef __GNUC__\n#error "compiler identity lost"\n'
                          '#endif\n#define OWNED_ENABLED 1\n')
        self.source.write_text(
            '#ifdef OWNED_ENABLED\n#error "owned diagnostic retained"\n'
            '#endif\nint sample(void) { return 0; }\n')
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'arguments': ['cc', '-include' + str(header),
                           '-c', str(self.source)]}]))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 1)
        self.assertIn('owned diagnostic retained', self.report.read_text())

    def test_cppcheck_forced_header_keeps_nested_macro_include_and_relative_search(self):
        headers = self.root / 'relative headers'
        headers.mkdir()
        (headers / 'entry.h').write_text(
            '#define NESTED_HEADER "nested.h"\n#include NESTED_HEADER\n')
        (headers / 'nested.h').write_text('#define VALUE 41\n')
        self.source.write_text(
            '#if VALUE != 41\n#error "nested forced dependency lost"\n'
            '#endif\nint sample(void) { return VALUE; }\n')
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'arguments': ['cc', '-Irelative headers', '-includeentry.h',
                           '-c', str(self.source)]}]))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())

    def test_cppcheck_unprojected_preprocessor_forms_fail_closed(self):
        for flags in (['-imacros', 'macros.h'], ['-imacrosmacros.h'],
                      ['-include-pch', 'cache.pch'],
                      ['-include-pth', 'cache.pth'],
                      ['-Xpreprocessor', '-include', '-Xpreprocessor', 'forced.h'],
                      ['-Wp,-include,forced.h']):
            with self.subTest(flags=flags):
                entry = {'directory': str(self.root), 'file': str(self.source),
                         'arguments': ['cc', *flags, '-c', str(self.source)]}
                with self.assertRaisesRegex(ValueError, 'explicit analyzer projection'):
                    quality_tools.cppcheck_compilation_entry(entry)

    def test_cppcheck_forced_include_option_values_are_not_reparsed(self):
        argv = ['cc', '-D', 'OPAQUE=-includecontext.h', '-U', 'IGNORED',
                '-includeactual.h', '-c', str(self.source)]
        entry = {'directory': str(self.root), 'file': str(self.source),
                 'arguments': argv}
        original = json.loads(json.dumps(entry))
        normal, headers = quality_tools.forced_include_arguments(entry)
        self.assertEqual(headers, ['actual.h'])
        self.assertEqual(normal, argv[:5] + argv[6:])
        self.assertEqual(entry, original)

    def test_cppcheck_forced_header_preserves_system_path_option_value(self):
        headers = self.root / '-includeheaders'
        headers.mkdir()
        (headers / 'entry.h').write_text('#define VALUE 17\n')
        self.source.write_text(
            '#if VALUE != 17\n#error "system option value reparsed"\n'
            '#endif\nint sample(void) { return VALUE; }\n')
        argv = ['cc', '-isystem', '-includeheaders', '-include', 'entry.h',
                '-c', str(self.source), '-o', str(self.root / 'sample.o')]
        real = subprocess.run(argv, cwd=self.root, capture_output=True,
                              text=True, timeout=30)
        self.assertEqual(real.returncode, 0, real.stdout + real.stderr)
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'arguments': argv}]))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())

    def test_cppcheck_implicit_precompiled_header_sidecar_fails_closed(self):
        import io
        header = self.root / 'forced.h'
        header.write_text('#define VALUE 17\n')
        sidecar = self.root / 'forced.h.gch'
        entry = {'directory': str(self.root), 'file': str(self.source),
                 'arguments': ['cc', '-includeforced.h', '-c', str(self.source)]}
        for directory in (False, True):
            with self.subTest(directory=directory):
                if directory:
                    sidecar.mkdir()
                else:
                    sidecar.write_bytes(b'opaque PCH candidate')
                with self.assertRaisesRegex(ValueError, 'precompiled'):
                    quality_tools.observed_forced_includes(entry, self.build,
                                                          io.StringIO())
                if directory:
                    sidecar.rmdir()
                else:
                    sidecar.unlink()

    def test_cppcheck_precompiled_header_flags_fail_closed(self):
        for flag in ('-fpch-preprocess', '-fpch-deps'):
            with self.subTest(flag=flag):
                entry = {'directory': str(self.root), 'file': str(self.source),
                         'arguments': ['cc', flag, '-c', str(self.source)]}
                with self.assertRaisesRegex(ValueError, 'explicit analyzer projection'):
                    quality_tools.cppcheck_compilation_entry(entry)

    def test_cppcheck_restores_each_actual_system_header_context(self):
        self.assertIsNotNone(shutil.which('cc'), 'Real compiler required')
        entries = []
        self.source.write_text(
            '#include <context.h>\n'
            '#if PROFILE_VALUE != EXPECTED_VALUE\n'
            '#error "different compilation header context"\n'
            '#endif\nint sample(void) { return PROFILE_VALUE; }\n')
        for label, value in [('first', 17), ('second', 23)]:
            headers = self.root / ('system headers ' + label)
            headers.mkdir()
            (headers / 'context.h').write_text(f'#define EXPECTED_VALUE {value}\n')
            argv = ['cc', '-isystem', str(headers), f'-DPROFILE_VALUE={value}',
                    '-std=c11', '-c', str(self.source), '-o', str(self.root / (label + '.o'))]
            real = subprocess.run(argv, capture_output=True, text=True, timeout=30)
            self.assertEqual(real.returncode, 0, real.stdout + real.stderr)
            entries.append({'directory': str(self.root), 'file': str(self.source),
                            'arguments': argv})
        (self.build / 'compile_commands.json').write_text(json.dumps(entries))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())
        consumed = [json.loads(line) for line in self.analyzer_log.read_text().splitlines()]
        self.assertEqual(len(consumed), 2)
        for index, value in enumerate([17, 23]):
            self.assertIn(f'-DPROFILE_VALUE={value}', consumed[index]['arguments'])
            self.assertIn(str(self.root / ('system headers ' + ['first', 'second'][index])),
                          consumed[index]['arguments'])
        self.assertEqual(json.loads((self.build / 'compile_commands.json').read_text()), entries)

    def test_cppcheck_preserves_gnu_regular_before_system_header_priority(self):
        regular = self.root / 'regular headers'
        system = self.root / 'system headers'
        regular.mkdir(); system.mkdir()
        (regular / 'shared.h').write_text('#define SHARED_VALUE 17\n')
        (system / 'shared.h').write_text('#define SHARED_VALUE 23\n')
        (system / 'system_only.h').write_text('#define SYSTEM_VALUE 41\n')
        self.source.write_text(
            '#include <shared.h>\n#include <system_only.h>\n'
            '#if SHARED_VALUE != 17 || SYSTEM_VALUE != 41\n'
            '#error "GNU include priority changed"\n'
            '#endif\nint sample(void) { return SHARED_VALUE; }\n')
        # GNU searches -I directories before -isystem irrespective of argv order.
        argv = ['cc', '-isystem', str(system), '-I', str(regular), '-std=c11',
                '-c', str(self.source), '-o', str(self.root / 'priority.o')]
        real = subprocess.run(argv, capture_output=True, text=True, timeout=30)
        self.assertEqual(real.returncode, 0, real.stdout + real.stderr)
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.source),
             'command': shlex.join(argv)}]))
        self.assertEqual(quality_tools.run('cppcheck', self.root, self.build,
                             self.cppcheck_importer_fixture(), self.report), 0,
                         self.report.read_text())

    def test_system_projection_preserves_joined_paths_abi_and_literal_defines(self):
        argv = ['arm-none-eabi-gcc', '-isystemsystem headers', '-mcpu=cortex-m4',
                '-mthumb', '-DOPAQUE=-isystem;$(literal)', '-Iregular',
                '-UOTHER', '-c', str(self.source), '-o', 'discard.o']
        entry = {'directory': str(self.root), 'file': str(self.source),
                 'command': shlex.join(argv)}
        original = json.loads(json.dumps(entry))
        projected = quality_tools.cppcheck_compilation_entry(entry)
        self.assertEqual(projected['arguments'], [*argv[:1], *argv[2:],
                                                  '-I', 'system headers'])
        self.assertEqual(entry, original)
        self.assertNotIn('command', projected)

    def test_quoted_definitions_use_a_lossless_cppcheck_command(self):
        for system in ([], ['-isystem', 'system headers']):
            for definitions in (['-DPATH="/work/a b"'],
                                ['-D', 'PATH="/work/a b"']):
                argv = ['cc', *definitions, *system, '-std=c11', '-c',
                        str(self.source), '-o', 'sample.o']
                for mode in ('arguments', 'command'):
                    with self.subTest(system=system, mode=mode,
                                      definitions=definitions):
                        entry = {'directory': str(self.root),
                                 'file': str(self.source),
                                 mode: argv if mode == 'arguments'
                                 else shlex.join(argv)}
                        original = json.loads(json.dumps(entry))
                        projected = quality_tools.cppcheck_compilation_entry(entry)
                        # Cppcheck 2.13 strips literal quotes from its argv
                        # import. Command text retains them without changing
                        # the compiler's argument values or include priority.
                        self.assertNotIn('arguments', projected)
                        self.assertEqual(shlex.split(projected['command']),
                            ['cc', *definitions, '-std=c11', '-c',
                             str(self.source), '-o', 'sample.o',
                             *(['-I', 'system headers'] if system else [])])
                        self.assertEqual(entry, original)

    def test_missing_system_include_argument_fails_before_analysis(self):
        entry = {'directory': str(self.root), 'file': str(self.source),
                 'arguments': ['cc', '-c', str(self.source), '-isystem']}
        with self.assertRaisesRegex(ValueError, 'system include'):
            quality_tools.cppcheck_compilation_entry(entry)

    def test_sysroot_relative_system_paths_require_explicit_expansion(self):
        for directory in ('=/usr/include', '$SYSROOT/usr/include'):
            with self.subTest(directory=directory):
                entry = {'directory': str(self.root), 'file': str(self.source),
                         'arguments': ['cc', '-isystem', directory, '-c', str(self.source)]}
                with self.assertRaisesRegex(ValueError, 'system include'):
                    quality_tools.cppcheck_compilation_entry(entry)

    def header_scope_case(self, header, *, system=True, relative_diagnostic=False):
        header.parent.mkdir(parents=True, exist_ok=True)
        if not header.exists():
            header.write_text('extern int first, last;\n'
                              'static inline int compare(void) {return &first < &last;}\n')
        self.source.write_text(f'#include "{header}"\nint sample(void) {{return compare();}}\n')
        entry = {'directory': str(self.root), 'file': str(self.source),
                 'arguments': ['cc', '-isystem' if system else '-I',
                               str(header.parent), '-c', str(self.source)]}
        (self.build / 'compile_commands.json').write_text(json.dumps([entry]))
        tool = self.root / 'header-ownership-analyzer'
        diagnostic = header.relative_to(self.root) if relative_diagnostic else header
        tool.write_text(
            f'#!{sys.executable}\nimport sys\n'
            "if '--version' in sys.argv: print('header ownership fixture'); sys.exit(0)\n"
            f"if {'--suppress=*:' + str(diagnostic)!r} in sys.argv: sys.exit(0)\n"
            "print('<results><errors><error id=\"comparePointers\" severity=\"error\">')\n"
            f"print('<location file=\"{diagnostic}\" line=\"2\"/></error></errors></results>')\n"
            'sys.exit(2)\n')
        tool.chmod(0o700)
        return quality_tools.run('cppcheck', self.root, self.build, str(tool), self.report)

    def test_exact_declared_external_system_header_is_outside_owned_checks(self):
        header = self.root / 'vendors/fixture/include/header.h'
        self.assertEqual(self.header_scope_case(header), 0, self.report.read_text())
        self.assertIn('External system header exclusions:', self.report.read_text())
        self.assertIn(str(header), self.report.read_text())

    def test_external_system_header_project_relative_diagnostic_is_matched(self):
        header = self.root / 'vendors/fixture/include/header.h'
        self.assertEqual(self.header_scope_case(header, relative_diagnostic=True),
                         0, self.report.read_text())
        self.assertIn('--suppress=*:vendors/fixture/include/header.h',
                      self.report.read_text())
        self.assertNotIn('--suppress=*:*/header.h', self.report.read_text())

    def test_owned_headers_are_checked_even_with_system_include_flags(self):
        for system in (False, True):
            with self.subTest(system=system):
                header = self.root / 'os/include/header.h'
                self.assertEqual(self.header_scope_case(header, system=system), 1)
                self.assertIn('Exit code: 2', self.report.read_text())
                self.assertIn('comparePointers', self.report.read_text())
                self.assertNotIn('--suppress=*:' + str(header), self.report.read_text())

    def test_external_implementation_file_is_not_a_header_exclusion(self):
        header = self.root / 'ext/fixture/include/body.c'
        self.assertEqual(self.header_scope_case(header), 1)
        self.assertIn('Exit code: 2', self.report.read_text())
        self.assertNotIn('--suppress=*:' + str(header), self.report.read_text())

    def test_vendor_header_without_declared_system_scope_is_checked(self):
        header = self.root / 'vendors/fixture/include/header.h'
        self.assertEqual(self.header_scope_case(header, system=False), 1)
        self.assertIn('Exit code: 2', self.report.read_text())
        self.assertNotIn('--suppress=*:' + str(header), self.report.read_text())

    def test_external_header_symlink_cannot_hide_owned_code(self):
        owned = self.root / 'os/owned.h'
        owned.parent.mkdir()
        owned.write_text('extern int first, last;\n'
                         'static inline int compare(void) {return &first < &last;}\n')
        header = self.root / 'vendors/fixture/include/alias.h'
        header.parent.mkdir(parents=True)
        header.symlink_to(owned)
        self.assertEqual(self.header_scope_case(header), 1)
        self.assertIn('Exit code: 2', self.report.read_text())
        self.assertNotIn('--suppress=*:' + str(header), self.report.read_text())


if __name__ == "__main__":
    unittest.main()
