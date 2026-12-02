"""Exact density, startup, optional-domain and rejection contracts for GD32."""
import argparse
import json
from pathlib import Path
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(HERE))
from gd32_matrix import cases, inputs
from tools.configure import configure, packages


SELECTED_PACKAGE = None


def selected_cases():
    return cases(package=SELECTED_PACKAGE)


class ExactPartMatrixTests(unittest.TestCase):
    def test_linker_uses_code_area_and_fmc_keeps_physical_capacity(self):
        expected = {"GD32F403ZET6": (256, 512), "GD32F450ZIT6": (256, 2048),
                    "GD32F470ZIT6": (512, 2048), "GD32F470ZGT6": (768, 1024),
                    "GD32F470ZKT6": (1024, 3072)}
        with tempfile.TemporaryDirectory() as area:
            for case in selected_cases():
                if case["part"] not in expected:
                    continue
                with self.subTest(part=case["part"]):
                    code, total = expected[case["part"]]
                    cfg = inputs(case, Path(area) / case["part"])
                    typed = configure.resolve_ir(cfg, ROOT)
                    self.assertEqual((typed.layout.size, typed.flash["size"]),
                                     (code * 1024, total * 1024))
                    cfg = inputs(case, Path(area) / (case["part"] + "-oversize"),
                                 memory={"flash_load_limit_bytes": code * 1024 + 1})
                    with self.assertRaisesRegex(ValueError, "Flash"):
                        configure.resolve_ir(cfg, ROOT)

    def test_data_partition_can_use_capacity_beyond_the_code_area(self):
        with tempfile.TemporaryDirectory() as area:
            for case in selected_cases():
                if case['part'] not in {'GD32F403ZET6', 'GD32F450ZIT6'}:
                    continue
                with self.subTest(part=case['part']):
                    directory = Path(area) / case['part']
                    assembly = inputs(case, directory)
                    assembly.write_text('layout="layout.json"\n' + assembly.read_text())
                    origin = 0x08000000
                    capacity = case['flash_bytes']
                    code = case['code_flash_bytes']
                    regions = [{'id': 'firmware', 'origin': origin, 'size': code,
                                'kind': 'image'},
                               {'id': 'storage', 'origin': origin + code,
                                'size': capacity - code, 'kind': 'data'}]
                    layout = directory / 'layout.json'
                    layout.write_text(json.dumps({'schema_version': 1, 'regions': regions}))
                    self.assertEqual(configure.resolve_ir(assembly, ROOT).layout.size, code)
                    regions[0]['size'] = capacity
                    layout.write_text(json.dumps({'schema_version': 1, 'regions': regions[:1]}))
                    with self.assertRaisesRegex(ValueError, 'code Flash area'):
                        configure.resolve_ir(assembly, ROOT)

    def test_every_ordering_part_has_one_consumable_physical_variant(self):
        rows = selected_cases()
        self.assertEqual(len(rows), {'gd32f403': 25, 'gd32f4xx': 79}.get(SELECTED_PACKAGE, 104))
        for family in sorted({row['family'] for row in rows}):
            package = packages.load(ROOT / 'soc/gd32' / family / 'package.json')
            source = packages.read_soc(package)
            expected = {row['part'] for row in rows if row['family'] == family}
            self.assertEqual(set(source['variants']), expected)
            for case in (row for row in rows if row['family'] == family):
                with self.subTest(part=case['part']):
                    variant = source['variants'][case['part']]
                    self.assertEqual(variant['package'], case['package'])
                    self.assertEqual(variant['device'], case['device'])
                    self.assertEqual(variant['flash']['size'], case['flash_bytes'])
                    self.assertEqual(sum(region['size'] for region in variant['memory']),
                                     case['sram_bytes'])
                    self.assertEqual(next(region['size'] for region in variant['memory']
                                          if region['linker']), case['linker_sram_bytes'])

    def test_all_exact_parts_resolve_without_substituting_density_or_startup(self):
        with tempfile.TemporaryDirectory(prefix='gd32-exact-positive-') as temporary:
            for case in selected_cases():
                with self.subTest(part=case['part']):
                    assembly = inputs(case, Path(temporary) / case['part'])
                    typed = configure.resolve_ir(assembly, ROOT)
                    resolved = typed.to_dict()
                    self.assertEqual(resolved['part'], case['part'])
                    self.assertEqual(resolved['package'], case['package'])
                    self.assertEqual(resolved['flash']['size'], case['flash_bytes'])
                    self.assertEqual(typed.layout.size, case['code_flash_bytes'])
                    self.assertEqual(resolved['irq']['external_count'],
                                     case['external_irq_count'])
                    self.assertEqual(Path(typed.physical_part.device.startup).name,
                                     case['startup'])

    def test_unknown_part_and_over_density_budgets_are_rejected(self):
        selected = {row['part']: row for row in cases()}
        scenarios = [
            (selected['GD32F403CCT6'], {'part': 'GD32F403CCT8'}),
            (selected['GD32F470ZGT6'], {'part': 'GD32F470ZKT7'}),
            (selected['GD32F403CCT6'], {'memory': {'static_ram_limit_bytes': 65537}}),
            (selected['GD32F403CCT7'], {'memory': {'flash_load_limit_bytes': 262145}}),
            (selected['GD32F470VET6'], {'memory': {'flash_load_limit_bytes': 524289}}),
            (selected['GD32F450VIT6'], {'memory': {'static_ram_limit_bytes': 196609}})]
        scenarios = [(case, changed) for case, changed in scenarios
                     if SELECTED_PACKAGE is None or case['family'] == SELECTED_PACKAGE]
        with tempfile.TemporaryDirectory(prefix='gd32-exact-negative-') as temporary:
            for index, (case, changed) in enumerate(scenarios):
                with self.subTest(part=case['part'], changed=changed):
                    assembly = inputs(case, Path(temporary) / str(index), **changed)
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly, ROOT)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--package', choices=('gd32f403', 'gd32f4xx'))
    selection, remaining = parser.parse_known_args()
    SELECTED_PACKAGE = selection.package
    unittest.main(argv=[sys.argv[0], *remaining])
