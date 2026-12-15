"""Keep host libraries acyclic, including local imports and Native dispatch."""
import ast
from functools import cache
from graphlib import TopologicalSorter
from importlib.util import resolve_name
from pathlib import Path
import unittest
from unittest.mock import patch

from tools.configure.dependencies import VENDOR_VERIFIER
from tools.maintenance.source_catalogue import ALL_DEPENDENCIES


ROOT = Path(__file__).resolve().parents[3]


def modules():
    for directory in ("tools", "scripts", "cmake/package", "tests/support/native"):
        for path in (ROOT / directory).rglob("*.py"):
            name = path.relative_to(ROOT).with_suffix("")
            if name.name.startswith("test_") or "tests" in name.parts[1:]:
                continue
            yield ".".join(name.parts).removesuffix(".__init__"), path


def imports(path, files):
    """Include function bodies and type annotations, excluding CLI-only wiring."""
    tree = ast.parse(path.read_bytes(), filename=str(path))
    package = ".".join(path.parent.relative_to(ROOT).parts)
    for statement in tree.body:
        if (isinstance(statement, ast.If) and
                ast.unparse(statement.test) == "__name__ == '__main__'"):
            # A script can import its libraries. They never import __main__.
            statement.body = []
        for node in ast.walk(statement):
            if isinstance(node, ast.Import):
                yield from (item.name for item in node.names)
            elif isinstance(node, ast.ImportFrom):
                parent = resolve_name("." * node.level + (node.module or ""), package)
                for item in node.names:
                    child = parent + "." + item.name
                    yield child if child in files else parent
            elif (isinstance(node, ast.Call) and node.args and
                  getattr(node.func, "id", getattr(node.func, "attr", "")) == "import_module"
                  and isinstance(node.args[0], ast.Constant)
                  and isinstance(node.args[0].value, str)):
                yield node.args[0].value


class HostDependencyTests(unittest.TestCase):
    def test_single_library_changes_retain_the_graph_contract(self):
        from tools.testing import run_tool_tests as runner
        # This read-only sweep uses one module inventory per domain. Recompute
        # the selection for each library and discard the inventory at teardown.
        self.enterContext(patch.object(runner, "discover_modules",
                                       cache(runner.discover_modules)))
        gate = Path(__file__).resolve().relative_to(ROOT).as_posix()
        for _, path in modules():
            name = path.relative_to(ROOT).as_posix()
            with self.subTest(name=name):
                plan = runner.commit_tool_plan([name])
                self.assertIn("testing", plan)
                if plan["testing"] is not None:
                    self.assertIn(gate, plan["testing"])

    def test_host_library_imports_have_a_topological_order(self):
        files = dict(modules())
        aliases = {path.stem: name for name, path in files.items()
                   if name.startswith(("scripts.ci.", "cmake.package."))}
        graph = TopologicalSorter()
        for name, path in sorted(files.items()):
            for target in imports(path, files):
                target = aliases.get(target, target)
                if name.startswith(("tools.configure.", "tools.nexus_tooling.", "cmake.package.")):
                    self.assertFalse(target.startswith("scripts.ci."), (name, target))
                if target in files:
                    graph.add(name, target)

        # These entry points load a script by path, outside import_module.
        verifier = "cmake.package.package_source_sdk"
        vendor = VENDOR_VERIFIER.removesuffix(".py").replace("/", ".")
        self.assertIn(verifier, files)
        self.assertIn(vendor, files)
        self.assertTrue(vendor.startswith("tools.nexus_tooling."))
        graph.add("tools.configure.sdk", verifier)
        graph.add("tools.maintenance.compatibility", verifier)
        graph.add("tools.configure.configure", vendor)
        # suppliers._driver imports the paired checker named by the catalogue.
        loader = "tools.nexus_tooling.packages.suppliers"
        self.assertIn(loader, files)
        for item in ALL_DEPENDENCIES:
            if item.paired_driver_checker:
                checker = "tools.maintenance." + item.paired_driver_checker
                self.assertIn(checker, files)
                graph.add(loader, checker)
        graph.prepare()


if __name__ == "__main__":
    unittest.main()
