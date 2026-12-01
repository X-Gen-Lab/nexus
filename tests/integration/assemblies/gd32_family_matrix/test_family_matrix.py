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
