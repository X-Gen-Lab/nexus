"""Authoring/factory/provider consistency and public reference boundaries."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools.configure import configure
from tools.configure.generation import factory
from tools.configure import matrix



class MaintainedMatrixTests(unittest.TestCase):
    def test_authoring_factory_provider_and_cmake_contracts_agree(self):
        contract = matrix.check_contracts()
        self.assertEqual(set(contract["kinds"]), configure.KINDS)
        self.assertEqual(contract["components"], sorted(matrix.COMPONENTS))
        manifests = (configure.ROOT / "soc").glob("*/*/package.json")
        production = sorted(row["family"] for path in manifests
                            if (row := json.loads(path.read_text())).get("scope", "production") == "production")
        self.assertEqual(contract["families"], production)
        self.assertNotIn("native", production)

    def test_shared_component_catalogue_drift_is_rejected(self):
        name = "components/catalog.json"
        original = json.loads((configure.ROOT / name).read_text())
        entries = original["components"]
        variants = (
            [row for row in entries if row["id"] != "log"],
            [dict(row, id="unknown") if row["id"] == "log" else row
             for row in entries],
        )
        for index, altered in enumerate(variants):
            with self.subTest(mapping=index):
                with tempfile.TemporaryDirectory() as directory:
                    root = Path(directory)
                    path = root / name
                    path.parent.mkdir(parents=True)
                    path.write_text(json.dumps({"schema_version": 1,
                                                "components": altered}))
                    module = root / "cmake/platform/Components.cmake"
                    module.parent.mkdir(parents=True)
                    module.write_bytes((configure.ROOT /
                                        "cmake/platform/Components.cmake").read_bytes())
                    with self.assertRaisesRegex(ValueError, "components"):
                        matrix.check_contracts(root)

    def test_missing_factory_kind_is_rejected(self):
        with patch.object(factory, "KINDS", tuple(
                kind for kind in factory.KINDS if kind != "gpio")):
            with self.assertRaisesRegex(ValueError, "kinds"):
                matrix.check_contracts()

    def test_unmapped_component_is_rejected(self):
        with patch.object(matrix, "COMPONENTS", matrix.COMPONENTS | {"unknown"}):
            with self.assertRaisesRegex(ValueError, "components"):
                matrix.check_contracts()

    def test_reviewed_alternate_interface_requires_execution_traits(self):
        original = matrix.mode_traits

        def without_frames(kind, mode):
            if kind == "eth_frames":
                raise ValueError("alternate execution contract is missing")
            return original(kind, mode)

        with patch.object(matrix, "mode_traits", side_effect=without_frames):
            with self.assertRaisesRegex(ValueError, "alternate execution"):
                matrix.check_contracts()

    def test_endpoint_personality_is_checked_without_becoming_a_controller(self):
        contract = matrix.check_contracts()
        self.assertNotIn("parallel16", contract["kinds"])
        self.assertNotIn("memory_window", contract["kinds"])
        original = matrix.mode_traits

        def without_parallel(kind, mode):
            if kind == "parallel16":
                raise ValueError("endpoint execution contract is missing")
            return original(kind, mode)

        with patch.object(matrix, "mode_traits", side_effect=without_parallel):
            with self.assertRaisesRegex(ValueError, "endpoint execution"):
                matrix.check_contracts()

    def test_explicit_references_resolve_without_claiming_physical_support(self):
        result = matrix.resolve_catalogue()
        self.assertEqual(result["physical_status"], "not_executed")
        references = result["references"]
        self.assertTrue(references)
        self.assertEqual(len({item["assembly"] for item in references}), len(references))
        board_families = {json.loads(path.read_text())["soc_family"]
                          for path in (configure.ROOT / "boards").glob("*/board.json")}
        self.assertEqual({item["family"] for item in references}, board_families)
        for item in references:
            self.assertEqual(item["physical_status"], "not_executed")
            self.assertEqual(item["scope"], "public_reference")
            self.assertEqual(len(item["configuration_sha256"]), 64)
        selected = {item["assembly"] for item in result["references"]}
        authored = {
            path.relative_to(configure.ROOT).as_posix()
            for path in (configure.ROOT / "boards").glob("*/assemblies/*.toml")
        }
        self.assertTrue(authored)
        self.assertTrue(authored.issubset(selected), authored - selected)
        self.assertEqual(
            {json.loads(path.read_text())["id"]
             for path in (configure.ROOT / "boards").glob("*/board.json")},
            {item["board"] for item in result["references"]
             if not item["assembly"].endswith("-i2s2-slave-tx.toml")})

    def test_catalogue_still_rejects_missing_duplicate_and_unknown_references(self):
        original = json.loads((configure.ROOT / matrix.CATALOGUE).read_text())
        entries = original["assemblies"]
        selected = entries[0]
        variants = (([name for name in entries if name != selected],
                     "catalogue differs"),
                    (entries + [selected], "duplicate"),
                    (entries + ["tools/configure/assemblies/unknown-reference.toml"], "catalogue differs"))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalogue.json"
            for names, message in variants:
                with self.subTest(message=message, entries=names):
                    path.write_text(json.dumps({"schema_version": 2,
                                                "assemblies": names}))
                    with patch.object(matrix, "CATALOGUE", str(path)):
                        with self.assertRaisesRegex(ValueError, message):
                            matrix.resolve_catalogue()


if __name__ == "__main__":
    unittest.main()
