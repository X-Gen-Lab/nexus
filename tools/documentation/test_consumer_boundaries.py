"""Exercise standalone documentation consumers in fresh interpreters."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import textwrap
import unittest


class ConsumerBoundaries(unittest.TestCase):
    def standalone(self, code, *args):
        # The full suite imports both coordinators before these tests run.
        source = ("import json, sys\nfrom pathlib import Path\n"
                  "sys.path.insert(0, str(Path.cwd()))\n"
                  + textwrap.dedent(code)
                  + "\nprint(json.dumps([result, sorted(sys.modules)]))")
        process = subprocess.run(
            [sys.executable, "-I", "-B", "-c", source, *args],
            cwd=Path(__file__).resolve().parents[2],
            capture_output=True, text=True, timeout=30)
        self.assertEqual(process.returncode, 0, process.stderr)
        result, modules = json.loads(process.stdout)
        coordinators = {"tools.documentation.check",
                        "tools.documentation.diagrams"}
        self.assertEqual(coordinators.intersection(modules), set())
        return result

    def test_configuration_scans_only_current_examples(self):
        with tempfile.TemporaryDirectory() as directory:
            docs = Path(directory) / "docs"
            (docs / "locale").mkdir(parents=True)
            (docs / "guide.md").write_text(
                "<!-- nexus-toml-fragment: application supplies pin -->\n"
                "```toml\n[gpio.led]\n```\n", encoding="utf-8")
            (docs / "locale/draft.md").write_text(
                "```toml\n[broken\n```\n", encoding="utf-8")
            records = self.standalone("""
                from tools.configure import documentation
                result = documentation.check(Path(sys.argv[1]))
            """, directory)
            self.assertEqual(len(records), 1)
            self.assertEqual(records[0]["reason"], "application supplies pin")

    def test_sphinx_language_and_search_share_authored_metadata(self):
        result = self.standalone(r"""
            from tools.documentation import sphinx_ext
            page = ("---\nid: guide\ntype: how-to\naudience: author\n"
                    "source_language: zh_CN\n---\n")
            result = [sphinx_ext.source_language(page),
                      sphinx_ext.search_page_type(page, "reference/guide")]
        """)
        self.assertEqual(result, ["zh_CN", "how-to"])

    def test_localization_checks_labels_without_registry_or_renderer(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            (folder / "flow.dot").write_text(
                'digraph { a [label="Run"]; }', encoding="utf-8")
            (folder / "flow.labels.json").write_text(json.dumps({
                "schema_version": 1, "en": {"Run": "Run"},
                "zh_CN": {"Run": "运行"}}), encoding="utf-8")
            result = self.standalone("""
                from tools.documentation import diagram_localization
                result = diagram_localization.check(Path(sys.argv[1]))
            """, directory)
            self.assertEqual(result, {"localized_diagrams": 2, "errors": []})
