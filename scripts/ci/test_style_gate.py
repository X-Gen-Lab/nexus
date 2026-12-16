"""Exercise actual tools and Git hooks in disposable repositories."""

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
import yaml

from scripts.ci import style_gate as gate

ROOT = Path(__file__).resolve().parents[2]
GOOD = b"""/**
 * \\file            main.c
 * \\brief           Commit automation fixture
 * \\author          Nexus Team
 * \\version         1.0.0
 * \\date            2026-10-09
 *
 * \\copyright       Copyright (c) 2026 Nexus Team
 */

int main(void) {
    return 0;
}
"""


class TextHygieneTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "notes.txt"

    def test_rejects_hidden_ascii_controls_with_lf_line_numbers(self):
        controls = [value for value in range(1, 32)
                    if value not in {9, 10, 13}] + [127]
        for value in controls:
            with self.subTest(codepoint=f"U+{value:04X}"):
                self.path.write_bytes(b"First line\nBrief " + bytes([value])
                                      + b" text\n")
                self.assertEqual(gate.check_text(self.path, "notes.txt"), [
                    f"notes.txt:2: ASCII control U+{value:04X}",
                ])

    def test_utf8_text_with_tabs_and_lf_passes(self):
        self.path.write_bytes("中文\ttext\n第二行\n".encode("utf-8"))
        self.assertEqual(gate.check_text(self.path, "notes.txt"), [])

    def test_existing_nul_and_cr_diagnostics_are_preserved(self):
        self.path.write_bytes(b"Text\0\n")
        with self.assertRaisesRegex(
            ValueError, "^Text file contains NUL bytes: notes[.]txt$",
        ):
            gate.check_text(self.path, "notes.txt")
        self.path.write_bytes(b"Text\r\n")
        self.assertEqual(gate.check_text(self.path, "notes.txt"), [
            "notes.txt: use LF line endings",
        ])

    def test_python_text_is_compiled_without_execution(self):
        self.path = self.path.with_suffix(".py")
        self.path.write_text('raise RuntimeError("must not execute")\n')
        self.assertEqual(gate.check_text(self.path, "notes.py"), [])
        for text in ('/* invalid Python */\n', 'return 1\n'):
            with self.subTest(text=text):
                self.path.write_text(text)
                errors = gate.check_text(self.path, "notes.py")
                self.assertEqual(len(errors), 1)
                self.assertTrue(errors[0].startswith("notes.py:1:"))


class OrdinaryHookOrderingTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.configuration = (ROOT / ".pre-commit-config.yaml").read_bytes()
        (self.root / ".pre-commit-config.yaml").write_bytes(self.configuration)
        (self.root / ".gitignore").write_text("/build/\n")
        (self.root / "src").mkdir()
        (self.root / "src/input.c").write_text("valid style\n")
        self.expected = ["nexus-style", "nexus-docs", "nexus-workflow-lint",
                         "nexus-tdd-gate"]
        hooks = [hook for repo in yaml.safe_load(self.configuration)["repos"]
                 for hook in repo["hooks"]]
        self.assertEqual([hook["id"] for hook in hooks
                          if "pre-commit" in hook["stages"]], self.expected)
        for hook in hooks:
            entry = shlex.split(hook["entry"])
            self.assertEqual(entry[0], "python")
            script = self.root / entry[1]
            script.parent.mkdir(parents=True, exist_ok=True)
            script.write_text(
                "from pathlib import Path\n"
                f"identity = {hook['id']!r}\n"
                "area = Path('build')\narea.mkdir(exist_ok=True)\n"
                "with (area / 'hook-order.txt').open('a') as trace:\n"
                "    trace.write(identity + '\\n')\n"
                "(area / (identity + '.started')).write_text('started')\n"
                "bad = Path('src/input.c').read_text() == 'invalid style\\n'\n"
                "raise SystemExit(1 if identity == 'nexus-style' and bad else 0)\n")
        self.environment = os.environ | {
            "PIP_NO_INDEX": "1", "PIP_DISABLE_PIP_VERSION_CHECK": "1",
            "PYTHONDONTWRITEBYTECODE": "1",
            "GIT_AUTHOR_NAME": "Hook fixture",
            "GIT_AUTHOR_EMAIL": "fixture@example.invalid",
            "GIT_COMMITTER_NAME": "Hook fixture",
            "GIT_COMMITTER_EMAIL": "fixture@example.invalid",
        }
        self.assertFalse(self.environment.get("SKIP"))
        for arguments in (("init", "--quiet"), ("add", "."),
                          ("commit", "--quiet", "-m", "initial fixture")):
            subprocess.run(["git", "-c", "maintenance.auto=false", "-c",
                            "gc.auto=0", "-C", str(self.root), *arguments],
                           env=self.environment, check=True,
                           capture_output=True, text=True, timeout=10)

    def run_hooks(self):
        result = subprocess.run(
            [sys.executable, "-B", "-m", "pre_commit", "run", "--all-files",
             "--hook-stage", "pre-commit"], cwd=self.root,
            env=self.environment, capture_output=True, text=True, timeout=10)
        self.assertNotIn("Installing environment", result.stdout + result.stderr)
        self.assertNotIn("Initializing environment", result.stdout + result.stderr)
        self.assertEqual((self.root / ".pre-commit-config.yaml").read_bytes(),
                         self.configuration)
        return result

    def test_invalid_style_never_starts_the_later_tdd_hook(self):
        (self.root / "src/input.c").write_text("invalid style\n")
        subprocess.run(["git", "add", "src/input.c"], cwd=self.root,
                       env=self.environment, check=True,
                       capture_output=True, text=True, timeout=10)
        result = self.run_hooks()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertFalse((self.root / "build/nexus-tdd-gate.started").exists())
        self.assertEqual((self.root / "build/hook-order.txt").read_text(),
                         "nexus-style\n")

    def test_valid_style_runs_every_ordinary_hook_once_in_order(self):
        result = self.run_hooks()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "build/hook-order.txt").read_text().splitlines(),
                         self.expected)


class StyleGateTests(unittest.TestCase):
    def setUp(self):
        # Disposable hook installs must not leave periodic wheel daemons.
        environment = patch.dict(os.environ,
                                 {"VIRTUALENV_NO_PERIODIC_UPDATE": "1"})
        environment.start()
        self.addCleanup(environment.stop)
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for name in (
            ".clang-format", ".gersemirc", ".pre-commit-config.yaml", "dependencies/development-tools.txt",
            "scripts/ci/style_gate.py", "scripts/ci/comment_style.py",
            "scripts/ci/check_commit_message.py", "scripts/tools/format.py",
            "scripts/tools/cmake_format.py",
            "scripts/tools/tool_lock.py",
            "tools/documentation/cli.py", "tools/documentation/check.py",
            "tools/documentation/page_sources.py",
            "tools/documentation/build.py", "tools/documentation/diagrams.py",
            "tools/documentation/diagram_assets.py",
            "tools/documentation/diagram_localization.py",
            "tools/documentation/publication.py",
            "tools/documentation/install.py", "tools/dev/build_lock.py",
            "tools/dev/process.py", "tools/evidence/identity.py",
            "tools/evidence/common.py",
        ):
            destination = self.root / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, destination)
        # This disposable project tests style and message hooks, not firmware.
        # Actual TDD configuration and execution are checked in the real tree.
        hook_path = self.root / ".pre-commit-config.yaml"
        hooks = yaml.safe_load(hook_path.read_text())
        for repository in hooks["repos"]:
            repository["hooks"] = [hook for hook in repository["hooks"]
                                   if hook["id"] not in (
                                       "nexus-tdd-gate", "nexus-workflow-lint")]
        hook_path.write_text(yaml.safe_dump(hooks, sort_keys=False))
        (self.root / ".clang-format-dirs").write_text(
            "src\n!vendors\n!ext\n!build\n[extensions]\n.c\n.h\n.inc\n"
        )
        (self.root / ".gitignore").write_text(".venv/\nbuild/\n")
        (self.root / "src").mkdir()
        (self.root / "src/main.c").write_bytes(GOOD)
        os.symlink(sys.prefix, self.root / ".venv", target_is_directory=True)
        self.baseline = {
            "schema_version": 1, "source_revision": gate.BOOTSTRAP_SOURCE,
            "formatter_version": "14.0.6", "format": {},
            "comments": {"schema_version": 1, "ruleset_version": 1, "files": {}},
        }
        self.write_baseline()
        self.git("init", "-q")
        self.git("config", "user.name", "Nexus hook test")
        self.git("config", "user.email", "hook-test@example.invalid")
        self.git("add", ".")
        self.git("commit", "-qm", "test: initialize disposable fixture")

    def git(self, *arguments, check=True):
        result = subprocess.run(
            ["git", *arguments], cwd=self.root, capture_output=True,
            env={key: value for key, value in os.environ.items() if not key.startswith("NEXUS_STYLE_")},
        )
        if check and result.returncode:
            self.fail(result.stderr.decode("utf-8", "replace") + result.stdout.decode("utf-8", "replace"))
        return result

    def write_baseline(self):
        (self.root / gate.BASELINE_PATH).write_text(json.dumps(self.baseline) + "\n")

    def install_hooks(self):
        result = subprocess.run(
            [sys.executable, "-m", "pre_commit", "install", "--hook-type", "pre-commit",
             "--hook-type", "commit-msg"], cwd=self.root, capture_output=True,
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))

    def check(self, *files, full=False):
        return gate.run_checks(self.root, list(files), all_files=full)

    def staged_check(self, *files, full=False):
        report = self.root / "build/quality/staged-style.json"
        environment = {
            key: value for key, value in os.environ.items()
            if not key.startswith("NEXUS_STYLE_")
        }
        if full:
            environment["NEXUS_STYLE_FULL"] = "1"
        result = subprocess.run(
            [sys.executable, "scripts/ci/style_gate.py", "--staged",
             "--report", str(report), *files],
            cwd=self.root, capture_output=True, env=environment,
        )
        self.assertTrue(report.is_file(), result.stderr.decode("utf-8", "replace"))
        return result, json.loads(report.read_text())

    def test_style_hook_checks_one_complete_staged_index(self):
        configuration = yaml.safe_load((ROOT / ".pre-commit-config.yaml").read_text())
        matches = [hook for repo in configuration["repos"] for hook in repo["hooks"]
                   if hook["id"] == "nexus-style"]
        self.assertEqual(len(matches), 1)
        self.assertIn("--staged", matches[0]["entry"].split())
        self.assertFalse(matches[0]["pass_filenames"])
        self.assertTrue(matches[0]["always_run"])
        self.assertTrue(matches[0]["require_serial"])

    def test_staged_check_reports_bad_first_file_and_all_later_good_files(self):
        (self.root / "a-bad.txt").write_bytes(b"bad trailing whitespace \n")
        (self.root / "z-good.txt").write_bytes(b"Good\n")
        self.git("add", "a-bad.txt", "z-good.txt")
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(report["selection_scope"], "staged")
        self.assertEqual(report["selected_files"], ["a-bad.txt", "z-good.txt"])
        self.assertTrue(any("a-bad.txt:1: trailing whitespace" in item
                            for item in report["errors"]))

    def test_staged_check_rejects_filename_subset_that_hides_bad_file(self):
        (self.root / "a-bad.txt").write_bytes(b"Bad \n")
        (self.root / "z-good.txt").write_bytes(b"Good\n")
        self.git("add", "a-bad.txt", "z-good.txt")
        result, report = self.staged_check("z-good.txt")
        self.assertEqual(result.returncode, 1)
        self.assertEqual(report["status"], "failed")
        self.assertTrue(any("--staged cannot select a filename subset" in item
                            for item in report["errors"]))

    @unittest.skipIf(os.name == "nt", "POSIX newline/tab filename fixture")
    def test_staged_nul_selection_preserves_odd_names(self):
        names = ["space name.txt", "tab\tname.txt", "line\nname.txt",
                 "中文.txt", "-option.txt"]
        for name in names:
            (self.root / name).write_bytes(b"Good\n")
        self.git("add", "--", *names)
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        self.assertEqual(report["selected_files"], sorted(names))
        self.assertEqual(report["text_files_selected"], len(names))

    def test_staged_deletion_is_not_read_and_rename_checks_new_path(self):
        for name in ("removed.txt", "old.txt"):
            (self.root / name).write_bytes(b"Good\n")
        self.git("add", "removed.txt", "old.txt")
        self.git("commit", "-qm", "test: prepare staged rename fixture")
        self.git("rm", "removed.txt")
        self.git("mv", "old.txt", "new name.txt")
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        self.assertEqual(report["selected_files"], ["new name.txt"])

    def test_staged_check_rejects_unmerged_index_before_selection(self):
        source = self.git("rev-parse", ":src/main.c").stdout.decode().strip()
        entries = (
            f"0 {'0' * 40}\tsrc/main.c\n"
            f"100644 {source} 2\tsrc/main.c\n"
        ).encode()
        result = subprocess.run(
            ["git", "update-index", "--index-info"], cwd=self.root,
            input=entries, capture_output=True, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 1)
        self.assertTrue(any("unmerged entries" in item for item in report["errors"]))

    def test_staged_ownership_checks_cannot_hide_deleted_old_owned_name(self):
        (self.root / "vendors").mkdir()
        self.git("mv", "src/main.c", "vendors/main.c")
        (self.root / "src/remaining.c").write_bytes(GOOD.replace(b"return 0;", b"return 1;"))
        self.git("add", "src/remaining.c")
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 1)
        self.assertTrue(any("cannot move outside ownership" in item
                            for item in report["errors"]))

    def test_ci_full_environment_keeps_full_owned_check_with_clean_index(self):
        result, report = self.staged_check(full=True)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        self.assertTrue(report["full_source_check"])
        self.assertEqual(report["source_files_checked"], 1)
        self.assertEqual(report["selection_scope"], "full")

    @unittest.skipIf(os.name == "nt", "POSIX long argument batching fixture")
    def test_real_hook_does_not_overwrite_bad_first_batch_with_later_pass(self):
        self.install_hooks()
        bad = "a-bad.txt"
        (self.root / bad).write_bytes(b"Bad \n")
        directory = Path("z" * 210) / ("x" * 210) / ("y" * 210)
        (self.root / directory).mkdir(parents=True)
        names = [bad]
        for number in range(260):
            name = (directory / f"good-{number:03}.txt").as_posix()
            (self.root / name).write_bytes(b"Good\n")
            names.append(name)
        self.git("add", "--", *names)
        before = self.git("write-tree").stdout
        result = self.git("commit", "-qm", "test: reject first bad batch", check=False)
        self.assertNotEqual(result.returncode, 0)
        report = json.loads((self.root / "build/quality/style-gate.json").read_text())
        output = result.stdout + result.stderr
        self.assertEqual(report["status"], "failed", output.decode("utf-8", "replace"))
        self.assertEqual(report["selected_files"], sorted(names))
        self.assertEqual(output.count(b"Nexus style:"), 1, output.decode("utf-8", "replace"))
        self.assertEqual(self.git("write-tree").stdout, before)

    def test_clean_source_passes_real_formatter_and_comments(self):
        result = self.check("src/main.c", full=True)
        self.assertFalse(result["errors"])
        self.assertEqual(result["source_files_checked"], 1)

    def test_full_check_reads_old_sources_only_for_sealed_debt(self):
        bad = GOOD.replace(b"return 0;", b"return  0;")
        (self.root / "src/legacy.c").write_bytes(bad)
        self.baseline["format"]["src/legacy.c"] = gate.digest(bad)
        self.write_baseline()
        self.git("add", ".")
        self.git("commit", "-qm", "test: seal disposable format debt")
        (self.root / "src/main.c").write_bytes(bad + b"// forbidden\n")
        with patch.object(gate, "blob", wraps=gate.blob) as lookup:
            report = self.check(full=True)
        self.assertEqual(report["source_files_checked"], 2)
        self.assertEqual(report["legacy_format_files"], 1)
        self.assertTrue(any("src/main.c: run" in e for e in report["errors"]))
        self.assertTrue(any("line_comment" in e for e in report["errors"]))
        self.assertNotIn("src/main.c", [c.args[2] for c in lookup.call_args_list])

    def test_real_repository_configures_tdd_hook_without_bypass(self):
        configuration = yaml.safe_load((ROOT / ".pre-commit-config.yaml").read_text())
        matches = [hook for repo in configuration["repos"] for hook in repo["hooks"]
                   if hook["id"] == "nexus-tdd-gate"]
        self.assertEqual(len(matches), 1)
        self.assertEqual(matches[0]["entry"], "python scripts/ci/tdd_gate.py --staged")
        self.assertEqual(matches[0]["stages"], ["pre-commit"])
        self.assertTrue(matches[0]["always_run"])
        self.assertFalse(matches[0]["pass_filenames"])
        self.assertTrue((ROOT / "scripts/ci/tdd_gate.py").is_file())

    def test_tdd_isolation_contains_the_complete_locked_tool_closure(self):
        configuration = yaml.safe_load((ROOT / ".pre-commit-config.yaml").read_text())
        hook = next(hook for repo in configuration["repos"]
                    for hook in repo["hooks"] if hook["id"] == "nexus-tdd-gate")
        pins = gate.locked_versions(ROOT)
        expected = [name + "==" + version for name, version in pins.items()]
        for filename in ("workflow-tools.txt", "hook-build-tools.txt"):
            lock = (ROOT / "dependencies" / filename).read_text()
            expected += [line.strip() for line in lock.splitlines()
                         if line.strip() and not line.startswith("#")]
        self.assertEqual(hook["language"], "python")
        self.assertEqual(hook.get("additional_dependencies"), expected)

    def test_authored_toml_is_checked_by_staged_text_gate(self):
        (self.root / "assembly.toml").write_bytes(b"schema = 2\r\n")
        self.git("add", "assembly.toml")
        result = self.check("assembly.toml")
        self.assertTrue(any("LF line endings" in error
                            for error in result["errors"]))

    def test_staged_ascii_controls_follow_maintained_text_selection(self):
        maintained = ["notes.md", "notes.rst", "notes.toml", "notes.txt"]
        ignored = ["capture.log", "capture.bin", "vendors/notes.txt"]
        for name in maintained + ignored + ["untracked.txt"]:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"First line\nBrief \x08 text\n")
        self.git("add", "--", *maintained, *ignored)
        result, report = self.staged_check()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(report["selected_files"], sorted(maintained + ignored))
        self.assertEqual(report["errors"], [
            f"{name}:2: ASCII control U+0008" for name in sorted(maintained)
        ])

    def test_new_source_with_comment_violation_is_rejected(self):
        (self.root / "src/new.c").write_bytes(GOOD + b"// forbidden\n")
        self.git("add", "src/new.c")
        result = self.check("src/new.c")
        self.assertTrue(any("line_comment" in error for error in result["errors"]))

    def test_untracked_source_does_not_change_full_check_scope(self):
        (self.root / "src/untracked.c").write_text("not C and no header\n")
        result = self.check(full=True)
        self.assertEqual(result["source_files_checked"], 1)
        self.assertFalse(result["errors"])

    def test_unclassified_tracked_source_is_rejected(self):
        (self.root / "new.c").write_bytes(GOOD)
        self.git("add", "new.c")
        with self.assertRaisesRegex(ValueError, "Unclassified source"):
            self.check("new.c")

    def test_baseline_cannot_add_or_rebase_debt(self):
        self.baseline["format"]["src/main.c"] = gate.digest(GOOD)
        self.write_baseline()
        with self.assertRaisesRegex(ValueError, "cannot be added/rebased"):
            self.check(gate.BASELINE_PATH)

    def test_ownership_manifest_cannot_hide_existing_source(self):
        text = (self.root / ".clang-format-dirs").read_text()
        (self.root / ".clang-format-dirs").write_text(text.replace("!build\n", "!build\n!src/main.c\n"))
        (self.root / "src/remaining.c").write_bytes(GOOD)
        self.git("add", ".")
        with self.assertRaisesRegex(ValueError, "cannot be excluded"):
            self.check(".clang-format-dirs")

    def test_owned_source_cannot_be_renamed_into_vendor_exclusion(self):
        (self.root / "vendors").mkdir()
        self.git("mv", "src/main.c", "vendors/main.c")
        (self.root / "src/remaining.c").write_bytes(GOOD.replace(b"return 0;", b"return 1;"))
        self.git("add", ".")
        with self.assertRaisesRegex(ValueError, "cannot move outside ownership"):
            self.check("vendors/main.c")

    def test_space_in_owned_filename_is_supported(self):
        (self.root / "src/with space.c").write_bytes(GOOD)
        self.git("add", ".")
        self.assertFalse(self.check("src/with space.c")["errors"])

    def test_multiple_commits_cannot_reseal_new_debt_against_trusted_base(self):
        base_ref = self.git("rev-parse", "HEAD").stdout.decode().strip()
        self.baseline["format"]["src/main.c"] = gate.digest(GOOD)
        self.write_baseline()
        self.git("add", ".")
        self.git("commit", "-qm", "test: attempt to reseal disposable debt")
        (self.root / "README.md").write_text("Later commit\n")
        self.git("add", ".")
        self.git("commit", "-qm", "docs: later disposable commit")
        with self.assertRaisesRegex(ValueError, "cannot be added/rebased"):
            gate.run_checks(self.root, [], all_files=True, base_ref=base_ref)

    def test_initial_baseline_only_freezes_the_reviewed_source_snapshot(self):
        self.git("rm", gate.BASELINE_PATH)
        self.git("commit", "-qm", "test: disposable pre-automation source")
        snapshot = self.git("rev-parse", "HEAD").stdout.decode().strip()
        self.baseline["source_revision"] = snapshot
        self.write_baseline()
        self.git("add", ".")
        with patch.object(gate, "BOOTSTRAP_SOURCE", snapshot):
            result = gate.run_checks(self.root, [], all_files=True)
            initial_push = gate.run_checks(self.root, [], all_files=True, base_ref="0" * 40)
        self.assertFalse(result["errors"])
        self.assertEqual(result["debt_source_ref"], snapshot)
        self.assertFalse(initial_push["errors"])
        self.assertEqual(initial_push["base_ref"], snapshot)

    def test_comment_baseline_cannot_increase(self):
        bad = GOOD + b"// old debt\n"
        (self.root / "src/main.c").write_bytes(bad)
        facts = gate.comment_style.inspect_source("src/main.c", bad)
        self.baseline["comments"]["files"]["src/main.c"] = {
            "source_sha256": facts["source_sha256"], "rules": facts["rules"],
        }
        self.write_baseline()
        self.git("add", ".")
        self.git("commit", "-qm", "test: seal disposable historical debt")
        self.baseline["comments"]["files"]["src/main.c"]["rules"]["line_comment"] += 1
        self.write_baseline()
        with self.assertRaisesRegex(ValueError, "cannot increase"):
            self.check(gate.BASELINE_PATH)

    def test_restored_old_debt_after_a_fix_is_rejected(self):
        bad = GOOD + b"// old debt\n"
        (self.root / "src/main.c").write_bytes(bad)
        facts = gate.comment_style.inspect_source("src/main.c", bad)
        self.baseline["comments"]["files"]["src/main.c"] = {
            "source_sha256": facts["source_sha256"], "rules": facts["rules"],
        }
        self.write_baseline()
        self.git("add", ".")
        self.git("commit", "-qm", "test: seal disposable historical debt")
        self.assertFalse(self.check("src/main.c")["errors"])
        (self.root / "src/main.c").write_bytes(GOOD)
        self.git("add", "src/main.c")
        self.git("commit", "-qm", "test: fix disposable historical debt")
        (self.root / "src/main.c").write_bytes(bad)
        result = self.check("src/main.c")
        self.assertTrue(any("line_comment" in error for error in result["errors"]))

    def test_control_only_change_checks_every_owned_source(self):
        (self.root / ".editorconfig").write_text("root = true\n")
        self.git("add", ".editorconfig")
        result = self.check(".editorconfig")
        self.assertTrue(result["full_source_check"])
        self.assertEqual(result["source_files_checked"], 1)

    def test_real_hook_rejects_staged_bad_format_and_keeps_index(self):
        self.install_hooks()
        before = self.git("rev-parse", "HEAD").stdout
        bad = GOOD.replace(b"return 0;", b"return  0;")
        (self.root / "src/main.c").write_bytes(bad)
        self.git("add", "src/main.c")
        # A clean working copy must not conceal the bad staged version.
        (self.root / "src/main.c").write_bytes(GOOD)
        result = self.git("commit", "-qm", "test: reject bad staged format", check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.git("rev-parse", "HEAD").stdout, before)
        self.assertEqual(self.git("show", ":src/main.c").stdout, bad)
        self.assertEqual((self.root / "src/main.c").read_bytes(), GOOD)

    def test_real_hook_accepts_clean_index_and_restores_unstaged_bad_format(self):
        self.install_hooks()
        staged = GOOD.replace(b"return 0;", b"return 1;")
        unstaged = staged.replace(b"return 1;", b"return  1;")
        (self.root / "src/main.c").write_bytes(staged)
        self.git("add", "src/main.c")
        (self.root / "src/main.c").write_bytes(unstaged)
        self.git("commit", "-qm", "test: commit only the clean index")
        self.assertEqual(self.git("show", "HEAD:src/main.c").stdout, staged)
        self.assertEqual((self.root / "src/main.c").read_bytes(), unstaged)

    def test_real_commit_message_hook_blocks_nonconventional_header(self):
        self.install_hooks()
        (self.root / "README.md").write_text("Disposable documentation\n")
        self.git("add", "README.md")
        before = self.git("rev-parse", "HEAD").stdout
        result = self.git("commit", "-qm", "update things", check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.git("rev-parse", "HEAD").stdout, before)

    @unittest.skipIf(os.name == "nt", "POSIX command-path fixture")
    def test_real_hooks_do_not_require_python_on_the_callers_path(self):
        self.install_hooks()
        commands = self.root / "git-command-path"
        commands.mkdir()
        for name in ("git", "bash", "sh", "dirname"):
            target = shutil.which(name)
            self.assertIsNotNone(target)
            (commands / name).symlink_to(target)
        (self.root / "README.md").write_text("GUI-style commit without activation\n")
        self.git("add", "README.md")
        environment = {
            key: value for key, value in os.environ.items()
            if not key.startswith("NEXUS_STYLE_")
        }
        environment["PATH"] = str(commands)
        result = subprocess.run(
            [str(commands / "git"), "commit", "-qm", "test: commit without shell activation"],
            cwd=self.root, capture_output=True, env=environment,
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))


if __name__ == "__main__":
    unittest.main()
