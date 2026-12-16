"""Failure-path regressions for the real Cortex-M Runtime graph audit."""
import json
from pathlib import Path
import tempfile
import unittest

import cortex_runtime as gate


class RuntimeAuditTests(unittest.TestCase):
    def test_permission_observation_is_retained_by_every_runtime(self):
        for backend in ('baremetal', 'freertos'):
            self.assertIn('nx_arch_nonsecure_check',
                          gate.required_symbols(backend))

    def test_cold_cache_control_is_retained_by_every_runtime(self):
        for backend in ('baremetal', 'freertos'):
            self.assertLessEqual({'nx_arch_cache_cold_enable',
                                  'nx_arch_cache_cold_disable'},
                                 gate.required_symbols(backend))

    def test_nonsecure_permission_requires_actual_secure_instruction_path(self):
        secure = {'facts': {'cpu': {'security': 'secure'}}}
        nonsecure = {'facts': {'cpu': {'security': 'nonsecure'}}}
        single = {'facts': {'cpu': {'security': 'single'}}}
        evidence = (
            '08000100 <nx_arch_nonsecure_check>:\n'
            ' 8000100: f000 f80e bl 8000120 <cmse_check_address_range>\n'
            '08000120 <cmse_check_address_range>:\n'
            ' 8000120: e841 f080 ttat r0, r1\n')
        gate.check_nonsecure_boundary(secure, evidence)
        for bad in ('', evidence.replace('ttat', 'nop'),
                    evidence.replace('bl 8000120', 'nop 8000120')):
            with self.assertRaisesRegex(ValueError, 'CMSE'):
                gate.check_nonsecure_boundary(secure, bad)
        for variant in (single, nonsecure):
            gate.check_nonsecure_boundary(variant, '')
            with self.assertRaisesRegex(ValueError, 'CMSE'):
                gate.check_nonsecure_boundary(variant, evidence)

    def test_runtime_retains_new_sleep_and_static_service_bodies(self):
        sleep = {'nx_arch_wait_for_interrupt', 'nx_arch_idle_if_unchanged'}
        services = {
            'nx_queue_send_until', 'nx_queue_receive_until',
            'nx_freertos_direct_notify_init', 'nx_freertos_direct_notify_port',
            'nx_freertos_direct_notify_destroy',
            'nx_permanent_task_start',
            'nx_channel_waiter_init',
            'nx_channel_waiter_destroy',
            'nx_channel_init',
            'nx_channel_send_until',
            'nx_channel_receive_until',
            'nx_channel_close',
            'nx_channel_destroy',
        }
        self.assertLessEqual(sleep, gate.required_symbols('baremetal'))
        self.assertLessEqual(sleep | services,
                             gate.required_symbols('freertos'))

    def test_source_manifest_includes_the_kernel_configuration_authority(self):
        root = Path(__file__).resolve().parents[2]
        identities = gate.source_inputs(root)
        self.assertIn(str(root / 'tools/configure/kernel.py'),
                      {item['path'] for item in identities})

    def test_source_manifest_binds_the_actual_abi_probe_and_toolchain_policy(self):
        root = Path(__file__).resolve().parents[2]
        paths = {item['path'] for item in gate.source_inputs(root)}
        required = {str(root / name) for name in (
            'cmake/platform/BuildProfile.cmake', 'tools/measurement/build_profile.py',
            'tools/evidence/common.py', 'dependencies/toolchains.lock.json')}
        self.assertFalse(required - paths, sorted(required - paths))

    def test_source_manifest_binds_reviewed_mpu_port_derivation(self):
        root = Path(__file__).resolve().parents[2]
        identities = gate.source_inputs(root)
        self.assertIn(str(root / 'os/freertos/mpu/prepare_port.py'),
                      {item['path'] for item in identities})

    def test_source_manifest_binds_owned_patch_loader_and_patch_bytes(self):
        root = Path(__file__).resolve().parents[2]
        paths = {item['path'] for item in gate.source_inputs(root)}
        required = {str(root / 'os/reviewed_patch.py')}
        for directory in ('os/freertos/patches', 'os/freertos/mpu/patches',
                          'os/threadx/patches'):
            patches = set((root / directory).glob('*.patch'))
            self.assertTrue(patches, directory)
            required.update(str(path) for path in patches)
        self.assertFalse(required - paths, sorted(required - paths))

    def test_matrix_resolves_every_backend_without_board_identity(self):
        matrix = gate.matrix()
        self.assertEqual(len(matrix), 104)
        self.assertEqual(len({item['name'] for item in matrix}), 104)
        self.assertEqual({item['backend'] for item in matrix},
                         {'baremetal', 'freertos'})
        self.assertTrue(all('board' not in item['facts'] for item in matrix))

    def test_m0_runtime_rejects_libatomic_but_allows_its_irq_guard(self):
        gate.check_runtime_dependencies('00000000 T _start\n')
        with self.assertRaisesRegex(ValueError, 'atomic runtime helper'):
            gate.check_runtime_dependencies(
                '00000000 T __atomic_fetch_add_4\n')

    def test_linked_api_and_exception_retention_cannot_be_empty_or_partial(self):
        complete = '\n'.join('00000000 T ' + name for name in
                             gate.required_symbols('freertos'))
        gate.check_retention(complete, 'freertos')
        for missing in ('nx_request_result', 'nx_deadline_finite_after',
                        'nx_arch_sau_write',
                        'PendSV_Handler', 'vTaskStartScheduler'):
            with self.assertRaisesRegex(ValueError, 'retained symbols'):
                gate.check_retention(complete.replace(missing, 'wrong'),
                                     'freertos')

    def test_fpu_and_mve_context_evidence_matches_exact_profile(self):
        variant = next(item for item in gate.matrix()
                       if item['backend'] == 'freertos' and
                       item['facts']['cpu']['mve'] == 'integer' and
                       item['facts']['cpu']['fpu'] == 'none')
        context = ('vstmdb r0!, {s16-s31}\nvldmia r0!, {s16-s31}\n'
                   'tst lr, #16\n')
        gate.check_kernel_context(variant, context)
        for bad in ('', context.replace('vldmia', 'nop'),
                    context.replace('tst lr, #16', '')):
            with self.assertRaisesRegex(ValueError, 'coprocessor context'):
                gate.check_kernel_context(variant, bad)
        plain = next(item for item in gate.matrix()
                     if item['backend'] == 'freertos' and
                     item['facts']['cpu']['arch'] == 'cortex-m0')
        with self.assertRaisesRegex(ValueError, 'unexpected coprocessor'):
            gate.check_kernel_context(plain, context)

    def test_instruction_probes_require_actual_retained_cpu_instructions(self):
        variant = next(item for item in gate.matrix()
                       if item['facts']['cpu']['mve'] == 'float')
        with self.assertRaisesRegex(ValueError, 'floating probe'):
            gate.check_probes(variant, '')

    def test_fixture_inputs_are_one_authored_toml_and_exact_facts(self):
        with tempfile.TemporaryDirectory() as value:
            directory = Path(value)
            variant = gate.matrix()[0]
            assembly = gate.write_inputs(directory, variant)
            self.assertEqual(assembly.name, 'runtime.toml')
            self.assertIn('cpu_facts = "cpu.json"', assembly.read_text())
            self.assertEqual(json.loads((directory / 'cpu.json').read_text()),
                             variant['facts'])

    @staticmethod
    def _m7_database(value):
        directory = Path(value)
        root, build = directory / 'source', directory / 'build'
        root.mkdir()
        build.mkdir()
        variant = next(item for item in gate.matrix()
                       if item['backend'] == 'freertos' and
                       item['facts']['cpu']['arch'] == 'cortex-m7' and
                       item['facts']['cpu']['fpu'] == 'none')
        names = ('core/src/request.c', 'core/src/time.c', 'core/src/fault.c',
                 'arch/arm/cortex_m/nx_arch_cortex_m.c',
                 'arch/arm/cortex_m/nx_arch_cycle.c',
                 'arch/nx_arch_features.c',
                 'arch/arm/cortex_m/nx_arch_cache.c',
                 'arch/arm/cortex_m/nx_arch_cache_control.c',
                 'arch/arm/cortex_m/nx_arch_mpu.c',
                 'arch/arm/cortex_m/nx_arch_security.c',
                 'arch/arm/cortex_m/nx_arch_nonsecure.c',
                 'arch/arm/cortex_m/nx_arch_sleep.c', 'os/wait.c')
        sources = [root / name for name in names] + [
            build / 'nexus-runtime/os/freertos/m7-integer-port/port.c']
        entries = []
        for index, source in enumerate(sources):
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text('int actual_database_boundary;\n')
            obj = build / f'actual-{index}.o'
            obj.write_bytes(b'object boundary')
            entries.append({'directory': str(build), 'file': str(source),
                            'arguments': ['arm-none-eabi-gcc',
                                          *variant['profile']['compile_options'],
                                          '-o', str(obj), '-c', str(source)]})
        return root, build, variant, entries

    def test_request_and_arch_objects_follow_the_selected_consumer(self):
        with tempfile.TemporaryDirectory() as value:
            root, build, variant, entries = self._m7_database(value)
            database = build / 'compile_commands.json'
            observer = root / 'core/src/request_observer.c'
            observer.write_text('int observer;\n')
            unused = build / 'observer.o'
            probe = dict(entries[0], file=str(observer))
            probe['arguments'] = [
                *entries[0]['arguments'][:-4], '-o', str(unused), '-c', str(observer)]

            def audit(objects, consumer):
                database.write_text(json.dumps(objects))
                return gate.compiled_objects(root, build, variant, consumer=consumer)

            optional = {'nx_arch_mpu.c', 'nx_arch_security.c', 'nx_arch_nonsecure.c',
                        'nx_arch_cycle.c'}
            cache = {'nx_arch_cache.c', 'nx_arch_cache_control.c'}
            kernel = [e for e in entries if Path(e['file']).name not in
                      optional | cache | {'request.c'}]
            # An unbuilt optional rule is not an object in the kernel image.
            self.assertEqual(len(audit([*kernel, probe], 'kernel')), len(kernel))
            for entry in entries:
                name = Path(entry['file']).name
                missing = [e for e in entries if e is not entry]
                if entry not in kernel:
                    with self.subTest(unselected=name), self.assertRaisesRegex(
                            ValueError, 'unselected.*' + name):
                        audit([*kernel, entry], 'kernel')
                if not name.endswith('port.c'):
                    with self.subTest(missing=name), self.assertRaisesRegex(
                            ValueError, 'source closure'):
                        audit(missing, 'runtime')
            costs = [e for e in entries if Path(e['file']).name not in optional]
            with self.assertRaisesRegex(ValueError, 'request_observer.c'):
                audit([*costs, probe], 'cost')
            unused.write_bytes(b'linked by cost probes')
            self.assertEqual(len(audit([*costs, probe], 'cost')), len(costs) + 1)
            with self.assertRaisesRegex(ValueError, 'unselected.*request_observer.c'):
                audit([*entries, probe], 'runtime')
            with self.assertRaisesRegex(ValueError, 'unselected.*nx_arch_mpu.c'):
                audit([*entries, probe], 'cost')
            with self.assertRaisesRegex(ValueError, 'request.c'):
                audit([*kernel, probe], 'cost')
            with self.assertRaisesRegex(ValueError, 'consumer'):
                audit(entries, 'unknown')

    def test_generated_m7_kernel_source_is_part_of_the_actual_graph(self):
        with tempfile.TemporaryDirectory() as value:
            root, build, variant, entries = self._m7_database(value)
            (build / 'compile_commands.json').write_text(json.dumps(entries))
            objects = gate.compiled_objects(root, build, variant)
            self.assertEqual(len(objects), len(entries))
            self.assertEqual(objects[-1]['source']['path'], entries[-1]['file'])
            for name in ('drivers/i2c/i2c_v2/i2c_v2.c',
                         'platform/clock_domain.c',
                         'integrations/power.c',
                         'soc/stm32/stm32g474/drivers/i2c.c',
                         'boards/probe/startup.c'):
                with self.subTest(non_runtime_source=name):
                    unexpected = root / name
                    unexpected.parent.mkdir(parents=True, exist_ok=True)
                    unexpected.write_text('int non_runtime_source;\n')
                    extra = dict(entries[0], file=str(unexpected))
                    extra['arguments'] = [
                        *entries[0]['arguments'][:-1], str(unexpected)]
                    (build / 'compile_commands.json').write_text(
                        json.dumps([*entries, extra]))
                    with self.assertRaisesRegex(ValueError, 'CPU-only'):
                        gate.compiled_objects(root, build, variant)
            incomplete = [item for item in entries
                          if not item['file'].endswith('nx_arch_sleep.c')]
            (build / 'compile_commands.json').write_text(json.dumps(incomplete))
            with self.assertRaisesRegex(ValueError, 'source closure'):
                gate.compiled_objects(root, build, variant)
            (build / 'compile_commands.json').write_text(json.dumps(entries))
            # A caller CFLAGS value must not establish a second ABI truth.
            original = entries[0]['arguments'][:]
            for extra in ('-march=armv7e-m', '-mcpu=cortex-m7',
                          '-mfpu=fpv5-d16', '-mfloat-abi=softfp', '-mcmse',
                          '-fno-short-enums', '-fshort-enums', '-marm'):
                entries[0]['arguments'] = [*original, extra]
                (build / 'compile_commands.json').write_text(json.dumps(entries))
                with self.assertRaisesRegex(ValueError, 'CPU ABI'):
                    gate.compiled_objects(root, build, variant)
            entries[0]['arguments'] = [*original, '-Os', '-Wall']
            (build / 'compile_commands.json').write_text(json.dumps(entries))
            gate.compiled_objects(root, build, variant)

    def test_kernel_port_source_must_match_the_resolved_contract(self):
        root, build = Path('/reference/source'), Path('/reference/build')
        variant = next(item for item in gate.matrix()
                       if item['backend'] == 'freertos' and
                       item['facts']['cpu']['arch'] == 'cortex-m55' and
                       item['facts']['cpu']['fpu'] == 'none' and
                       item['facts']['cpu']['mve'] == 'none')
        path = root / 'ext/freertos/portable/GCC/ARM_CM55_NTZ/non_secure'
        objects = [{'source': {'path': str(path / name)}}
                   for name in ('port.c', 'portasm.c')]
        gate.check_kernel_sources(root, build, variant, objects)
        with self.assertRaisesRegex(ValueError, 'kernel port source'):
            gate.check_kernel_sources(root, build, variant, objects[:1])

    def test_mve_integer_context_requires_actual_coprocessor_initialization(self):
        variant = next(item for item in gate.matrix()
                       if item['backend'] == 'freertos' and
                       item['facts']['cpu']['mve'] == 'integer' and
                       item['facts']['cpu']['fpu'] == 'none')
        # Real GCC patterns: a literal CPACR pointer and base+offset FPCCR.
        initialization = (
            '08002384 <vPortEnableVFP>:\n'
            ' 8002384: f8df 000c ldr.w r0, [pc, #12] @ 8002394\n'
            ' 8002388: 6801 ldr r1, [r0, #0]\n'
            ' 800238a: f441 0170 orr.w r1, r1, #15728640\n'
            ' 800238e: 6001 str r1, [r0, #0]\n'
            ' 8002390: 4770 bx lr\n'
            ' 8002394: e000ed88 .word 0xe000ed88\n'
            '080024a8 <xPortStartScheduler>:\n'
            ' 8002574: f04f 24e0 mov.w r4, #3758153728\n'
            ' 80025a6: f8d4 3f34 ldr.w r3, [r4, #3892]\n'
            ' 80025aa: f043 4340 orr.w r3, r3, #3221225472\n'
            ' 80025ae: f8c4 3f34 str.w r3, [r4, #3892]\n')
        gate.check_coprocessor_initialization(variant, initialization)
        for bad in (initialization.replace('6001 str', '6001 nop'),
                    initialization.replace('#3221225472', '#0'),
                    initialization.replace('#3892', '#3896'),
                    initialization.replace('f8c4 3f34 str.w',
                                           '2400 movs r4, #0\n'
                                           ' 80025ae: f8c4 3f34 str.w')):
            with self.assertRaisesRegex(ValueError, 'coprocessor initialization'):
                gate.check_coprocessor_initialization(variant, bad)

    def test_inert_mmio_literals_do_not_prove_coprocessor_initialization(self):
        variant = next(item for item in gate.matrix()
                       if item['facts']['cpu']['fpu'] != 'none')
        with self.assertRaisesRegex(ValueError, 'coprocessor initialization'):
            gate.check_coprocessor_initialization(variant, (
                '08001000 <unrelated_unused_literals>:\n'
                ' 8001000: e000ed88 .word 0xe000ed88\n'
                ' 8001004: e000ef34 .word 0xe000ef34\n'))

    def test_m7_integer_kernel_requires_actual_saved_mask_errata_guards(self):
        variant = next(item for item in gate.matrix()
                       if item['profile']['irq']['kernel_port'] ==
                       'nexus/ARM_CM7_integer')
        guard = (' 8001000: f04f 0350 mov.w r3, #80\n'
                 ' 8001004: f3ef 8210 mrs r2, primask\n'
                 ' 8001008: b672 cpsid i\n'
                 ' 800100a: f383 8811 msr basepri, r3\n'
                 ' 800100e: f3bf 8f4f dsb sy\n'
                 ' 8001012: f3bf 8f6f isb sy\n'
                 ' 8001016: f382 8810 msr primask, r2\n')
        functions = ('vPortEnterCritical', 'nx_freertos_kernel_tick_handler',
                     'PendSV_Handler')
        text = ''.join('08001000 <' + name + '>:\n' + guard
                       for name in functions)
        text += ('08002000 <SysTick_Handler>:\n'
                 ' 8002000: b508 push {r3, lr}\n'
                 ' 8002002: f000 f801 bl 8001000 '
                 '<nx_freertos_kernel_tick_handler>\n'
                 ' 8002006: e8bd 4008 ldmia.w sp!, {r3, lr}\n'
                 ' 800200a: f000 b801 b.w 8003000 <nx_arch_dsb>\n'
                 '08003000 <nx_arch_dsb>:\n'
                 ' 8003000: f3bf 8f4f dsb sy\n'
                 ' 8003004: 4770 bx lr\n')
        gate.check_kernel_context(variant, text)
        for name in functions:
            for bad_guard in (guard.replace('cpsid i', 'nop i'),
                              guard.replace('msr primask, r2', 'cpsie i'),
                              guard.replace('isb sy', 'nop sy'),
                              guard.replace('#80', '#64'),
                              guard.replace('msr primask, r2',
                                            'movs r2, #0\n'
                                            ' 8001016: f382 8810 msr primask, r2')):
                with self.assertRaisesRegex(ValueError, 'M7 integer errata'):
                    gate.check_kernel_context(variant, text.replace(
                        '08001000 <' + name + '>:\n' + guard,
                        '08001000 <' + name + '>:\n' + bad_guard))

    def test_tick_entry_reaches_the_real_kernel_then_final_barrier(self):
        text = ('08002000 <SysTick_Handler>:\n'
                ' 8002000: b508 push {r3, lr}\n'
                ' 8002002: f000 f801 bl 8001000 '
                '<nx_freertos_kernel_tick_handler>\n'
                ' 8002006: e8bd 4008 ldmia.w sp!, {r3, lr}\n'
                ' 800200a: f000 b801 b.w 8003000 <nx_arch_dsb>\n'
                '08003000 <nx_arch_dsb>:\n'
                ' 8003000: f3bf 8f4f dsb sy\n'
                ' 8003004: 4770 bx lr\n')
        gate.check_kernel_tick_entry(text)
        for bad in (text.replace('<nx_freertos_kernel_tick_handler>',
                                 '<unrelated>'),
                    text.replace('dsb sy', 'nop sy'),
                    text.replace(' 8003000: f3bf 8f4f dsb sy',
                                 ' 8002ffe: 4770 bx lr\n'
                                 ' 8003000: f3bf 8f4f dsb sy'),
                    text.replace('b.w 8003000 <nx_arch_dsb>',
                                 'b.w 8003000 <unrelated>'),
                    text.replace('b508 push {r3, lr}',
                                 'd001 beq.n 8002006 '
                                 '<SysTick_Handler+0x6>'),
                    text.replace('08003000 <nx_arch_dsb>:',
                                 ' 800200e: 6001 str r1, [r0, #0]\n'
                                 '08003000 <nx_arch_dsb>:')):
            with self.subTest(disassembly=bad):
                with self.assertRaisesRegex(ValueError, 'SysTick'):
                    gate.check_kernel_tick_entry(bad)

    def test_changed_production_input_cannot_qualify_a_mixed_matrix(self):
        with tempfile.TemporaryDirectory() as value:
            file = Path(value) / 'actual.c'
            file.write_text('int first_source;\n')
            before = [gate.compiler_gate.digest(file)]
            gate.verify_source_inputs(before)
            file.write_text('int different_source;\n')
            with self.assertRaisesRegex(ValueError, 'source changed'):
                gate.verify_source_inputs(before)


if __name__ == '__main__':
    unittest.main()
