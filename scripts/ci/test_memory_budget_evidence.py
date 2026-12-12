"""Keep canonical-budget tampering distinct from measured authored overruns."""

import importlib
from pathlib import Path
import tempfile
import tomllib
import unittest


ROOT = Path(__file__).resolve().parents[2]


class MemoryBudgetEvidenceTests(unittest.TestCase):
    def gate(self):
        return importlib.import_module('scripts.ci.qualification.memory_budget')

    def test_family_checkers_capture_shared_budget_and_recorder_sources(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'scripts/ci/qualification').mkdir(parents=True)
            (root / 'CMakeLists.txt').write_text('# Source fixture.\n')
            for name in ('qualification/memory_budget.py', 'arch_compile.py'):
                (root / 'scripts/ci' / name).write_text('# Recorded helper.\n')
            binding = root / 'integrations/Power.cmake'
            binding.parent.mkdir()
            binding.write_text('include_guard(GLOBAL)\n')
            for module in ('stm32_memory', 'os_threadx'):
                gate = importlib.import_module(module)
                before = gate.source_inputs(root)
                paths = {item['path'] for item in before}
                with self.subTest(module=module):
                    self.assertIn(str(binding), paths)
                recorder = root / 'scripts/ci/arch_compile.py'
                self.assertIn(str(recorder), paths)
                if module != 'os_threadx':
                    shared = root / 'scripts/ci/qualification/memory_budget.py'
                    self.assertIn(str(shared), paths)
                    shared.write_text(shared.read_text() + '# Changed helper.\n')
                    self.assertNotEqual(before, gate.source_inputs(root))
                    before = gate.source_inputs(root)
                recorder.write_text(recorder.read_text() + '# Changed recorder.\n')
                self.assertNotEqual(before, gate.source_inputs(root))

    def test_family_checkers_capture_shared_driver_source_and_header_bytes(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'scripts/ci/qualification').mkdir(parents=True)
            (root / 'CMakeLists.txt').write_text('# Source fixture.\n')
            for name in ('qualification/memory_budget.py', 'arch_compile.py'):
                (root / 'scripts/ci' / name).write_text('# Recorded helper.\n')
            for module in ('stm32_memory', 'os_threadx'):
                gate = importlib.import_module(module)
                for suffix in ('.c', '.h'):
                    with self.subTest(module=module, suffix=suffix):
                        source = root / (
                            'soc/stm32/stm32f4/drivers/uart' + suffix)
                        source.parent.mkdir(parents=True, exist_ok=True)
                        source.write_text('/* Reviewed driver bytes. */\n')
                        before = gate.source_inputs(root)
                        source.write_text('/* Changed driver bytes. */\n')
                        self.assertNotEqual(before, gate.source_inputs(root))

    def test_budget_json_tamper_requires_the_precise_authority_rejection(self):
        report = {'schema_version': 1, 'kind': 'elf_resource_budget',
                  'status': 'failed',
                  'failure': 'resource budget differs from the resolved memory contract'}
        self.gate().check_budget_tamper(report)
        for changed in ({**report, 'status': 'passed'},
                        {**report, 'failure': 'ELF is missing'},
                        {**report, 'violations': []},
                        {**report, 'metrics': {}},
                        {**report, 'schema_version': True}):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                self.gate().check_budget_tamper(changed)

    def test_authored_budget_overflow_requires_actual_measured_region(self):
        for region in ('ccm', 'addsram', 'tcm'):
            report = {'schema_version': 1, 'kind': 'elf_resource_budget',
                      'status': 'failed',
                      'metrics': {'ram': {region: {'reserved_bytes': 36}}},
                      'violations': [{'metric': 'ram.' + region,
                                      'actual': 36, 'maximum': 32}]}
            self.gate().check_budget_overflow(report, region)
            for changed in ({**report, 'status': 'passed'},
                            {**report, 'violations': []},
                            {**report, 'violations': [{'metric': 'ram.' + region,
                                                      'actual': 36, 'maximum': 35}]},
                            {**report, 'failure': 'resource budget differs from the resolved memory contract'},
                            {**report, 'metrics': {'ram': {region: {'reserved_bytes': 0}}}},
                            {**report, 'schema_version': True}):
                with self.subTest(region=region, changed=changed), self.assertRaises(ValueError):
                    self.gate().check_budget_overflow(changed, region)

    def test_withdrawn_firmware_uses_only_the_measured_image_identity(self):
        with tempfile.TemporaryDirectory() as name:
            elf = Path(name) / 'firmware.elf'
            identity = {'path': str(elf), 'size': 4096, 'sha256': 'a' * 64}
            self.assertEqual(self.gate().withdrawn_elf(elf, identity),
                             {'path': str(elf), 'bytes': 4096, 'sha256': 'a' * 64})
            for changed in ({**identity, 'path': str(elf.with_name('other.elf'))},
                            {**identity, 'size': True}, {**identity, 'size': 0},
                            {**identity, 'sha256': 'invalid'}, {}):
                with self.subTest(identity=changed), self.assertRaises(ValueError):
                    self.gate().withdrawn_elf(elf, changed)
            for suffix in ('.elf', '.bin', '.map'):
                retained = elf.with_suffix(suffix)
                retained.touch()
                with self.subTest(retained=retained), self.assertRaises(ValueError):
                    self.gate().withdrawn_elf(elf, identity)
                retained.unlink()

    def test_small_limit_is_authored_toml_and_preserves_other_regions(self):
        with tempfile.TemporaryDirectory() as name:
            output = Path(name)
            for family, preset, region in (('stm32', 'zg-ccm', 'ccm'),):
                template = ROOT / 'tests/integration/resources' / (family + '_memory') / (preset + '.toml')
                before = template.read_bytes()
                selected = output / (region + '.toml')
                self.gate().write_budget_assembly(template, selected, region)
                old = tomllib.loads(before.decode())
                new = tomllib.loads(selected.read_text())
                self.assertEqual(new['memory']['regions'][region]['limit_bytes'], 32)
                new['memory']['regions'][region]['limit_bytes'] = 128
                self.assertEqual(old, new)
                self.assertEqual(template.read_bytes(), before)

    def test_authored_overflow_input_rejects_invalid_region_and_occupied_output(self):
        template = ROOT / 'tests/integration/resources/stm32_memory/zg-ccm.toml'
        with tempfile.TemporaryDirectory() as name:
            output = Path(name) / 'assembly.toml'
            with self.assertRaises(ValueError):
                self.gate().write_budget_assembly(template, output, 'unknown')
            self.assertFalse(output.exists())
            output.write_text('keep original input\n')
            with self.assertRaises(ValueError):
                self.gate().write_budget_assembly(template, output, 'ccm')
            self.assertEqual(output.read_text(), 'keep original input\n')


if __name__ == '__main__':
    unittest.main()
