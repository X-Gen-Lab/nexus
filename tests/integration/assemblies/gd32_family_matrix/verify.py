#!/usr/bin/env python3
"""Build exact GD32 references through the public graph and inspect real ELF."""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT))
from gd32_matrix import cases, inputs


def execute(argv, output, stage, environment):
    from tools.dev.process import run
    result = run(argv, cwd=ROOT, env=environment, log=output / (stage + '.log'),
                 timeout=240, stage='gd32-family-' + stage)
    return result


def audit_vectors(case, elf, section, selected):
    """Compare every linked vector with the exact device and its selected owners."""
    from tools.configure.providers.common import vendor_device_catalog
    document = ROOT / 'soc/gd32' / case['family'] / 'facts/devices.json'
    profile = vendor_device_catalog(json.loads(document.read_text()))[case['device']]
    external = profile.external_irq_count
    if section['size'] != 4 * (16 + external) or external != case['external_irq_count']:
        raise ValueError('Linked vector extent differs from the selected device')
    words = struct.unpack_from(f'<{16 + external}I', elf.data, section['offset'])
    expected = {1: 'Reset_Handler', 2: 'NMI_Handler', 3: 'HardFault_Handler',
        4: 'MemManage_Handler', 5: 'BusFault_Handler', 6: 'UsageFault_Handler',
        11: 'SVC_Handler', 12: 'DebugMon_Handler', 14: 'PendSV_Handler',
        15: 'SysTick_Handler'}
    expected.update({16 + binding.number: binding.handler
                     for binding in profile.irq_bindings.values()})
    for slot in range(1, len(words)):
        name = expected.get(slot)
        if name is None:
            if words[slot]:
                raise ValueError(f'Reserved vector slot {slot} must be zero')
        elif (words[slot] & 1) == 0 or words[slot] != elf.symbol(name):
            raise ValueError(f'Vector slot {slot} does not reach Thumb handler {name}')
    strong = {symbol['name'] for symbol in elf.defined_symbols if symbol['binding'] == 1}
    for handler, number in selected.items():
        if expected.get(16 + number) != handler or handler not in strong:
            raise ValueError(f'Selected vector {handler} lacks a strong owner')
    return {'named_slots': len(expected), 'reserved_slots': len(words) - 1 - len(expected),
            'strong_selected_irqs': sorted(selected)}


def audit_fault(elf, enabled):
    """Verify optional strong Cortex-M4 entries and their retained RAM layout."""
    from tools.measurement.retention import linked_object, object_words
    entry = 'nx_fault_m4_exception_entry'
    if not enabled:
        if entry in elf.symbols or any(s['name'] == '.nx_fault_noinit' for s in elf.sections):
            raise ValueError('Unselected fault capture was linked')
        return None
    target = elf.symbol(entry)
    strong = {symbol['name'] for symbol in elf.defined_symbols if symbol['binding'] == 1}
    for name in ('HardFault_Handler', 'MemManage_Handler', 'BusFault_Handler', 'UsageFault_Handler'):
        if name not in strong or elf.symbol(name) != target:
            raise ValueError(f'Fault profile lacks a strong {name} owner')
    source = {'path': 'fault_profile.c'}
    record, region = linked_object(elf, 's_record', 'fault record', writable=True,
                                   local=True, source=source)
    stack, _ = linked_object(elf, 's_emergency_stack', 'fault stack', writable=True,
                             local=True, source=source)
    pointer, const_section = linked_object(elf, 'nx_fault_m4_emergency_stack_top', 'fault stack top')
    top, = object_words(elf, pointer, const_section)
    if (record['size'] != 160 or region['name'] != '.nx_fault_noinit' or region['kind'] != 8
            or record['value'] < 0x20000000 or record['value'] + record['size'] > elf.symbol('_sbss')
            or stack['size'] != 1024 or top % 8 or top != stack['value'] + stack['size']
            or not elf.symbol('_sbss') <= stack['value'] < top <= elf.symbol('_ebss')
            or elf.symbol('_ebss') > elf.symbol('__nx_msp_start')):
        raise ValueError('Fault record or emergency stack leaves its reviewed SRAM range')
    return {'record_bytes': record['size'], 'emergency_stack_bytes': stack['size']}


def inspect(case, build, *, fault=False):
    from tools.evidence.common import file_identity
    from tools.measurement.elf import Elf32
    from tools.measurement.resources import validate_elf_configuration
    images = list((build / 'bin').glob('*.elf'))
    if len(images) != 1:
        raise ValueError('Expected one real firmware ELF')
    image, = images
    resolved_paths = list(build.rglob('resolved.json'))
    if len(resolved_paths) != 1:
        raise ValueError('Expected one exact resolved configuration')
    resolved_path, = resolved_paths
    resolved = json.loads(resolved_path.read_text())
    if resolved['part'] != case['part']:
        raise ValueError('Linked configuration substituted the exact part')
    elf = Elf32(image.read_bytes())
    validate_elf_configuration(elf, resolved)
    vector, = [section for section in elf.sections if section['name'] == '.isr_vector']
    vector_evidence = audit_vectors(case, elf, vector, resolved['cortex_m_irq_vectors'])
    initial_sp, reset = struct.unpack_from('<II', elf.data, vector['offset'])
    if (initial_sp != 0x20000000 + case['linker_sram_bytes']
            or initial_sp != elf.symbol('__nx_msp_end') or reset != elf.entry):
        raise ValueError('Actual startup MSP or reset vector differs from exact physical memory')
    if elf.symbol('__nx_msp_end') - elf.symbol('__nx_msp_start') != 2048:
        raise ValueError('The real linked MSP reservation differs')
    if elf.symbol('__nx_heap_end') != elf.symbol('__nx_heap_start'):
        raise ValueError('The minimal reference must not reserve a heap')
    flash_origin = elf.symbol('__nx_flash_start')
    flash_end = elf.symbol('__nx_flash_end')
    if flash_origin != 0x08000000 or flash_end - flash_origin != case['code_flash_bytes']:
        raise ValueError('The linked code Flash extent differs from the exact device')
    if not flash_origin <= (reset & ~1) < flash_end:
        raise ValueError('Reset is outside the linked code Flash extent')
    commands = json.loads((build / 'compile_commands.json').read_text())
    startup = [entry for entry in commands if Path(entry['file']).name == case['startup']]
    if len(startup) != 1:
        raise ValueError('The actual compiler graph did not select exactly one required startup')
    for entry in commands:
        source = Path(entry['file'])
        if 'gigadevice' not in source.parts and not source.is_relative_to(ROOT / 'soc/gd32'):
            continue
        text = entry.get('command', ' '.join(entry.get('arguments', [])))
        selected = set(re.findall(r'-D(GD32F(?:403|405|407|425|427|450|470))\b', text))
        if selected != {case['device'].upper()}:
            raise ValueError('Vendor code has a missing or competing device macro: ' + str(source))
    budgets = list((build / 'bin').glob('*.resources.json'))
    if len(budgets) != 1:
        raise ValueError('The public firmware graph did not produce one fresh budget result')
    budget = json.loads(budgets[0].read_text())
    if (budget['status'] != 'passed' or budget['violations']
            or budget['elf'] != file_identity(image) or budget['part'] != case['part']):
        raise ValueError('The firmware budget result does not bind the real image')
    artifacts = [image, image.with_suffix('.bin'), image.with_suffix('.map')]
    if not all(path.is_file() for path in artifacts):
        raise ValueError('Required ELF, BIN and map were not generated')
    if image.with_suffix('.bin').stat().st_size != budget['metrics']['flash']['footprint_bytes']:
        raise ValueError('The flat binary does not match the observed Flash footprint')
    return {'part': case['part'], 'family': case['family'],
        'scope': 'gpio-pa4' if case['gpio'] else 'platform-only',
        'status': 'passed', 'initial_sp': initial_sp, 'reset_vector': reset,
        'vector_table': vector_evidence, 'fault_capture': audit_fault(elf, fault),
        'physical_flash_bytes': case['flash_bytes'], 'code_flash_bytes': flash_end - flash_origin,
        'physical_total_sram_bytes': case['sram_bytes'],
        'physical_linker_sram_bytes': case['linker_sram_bytes'],
        'artifacts': [file_identity(path) for path in artifacts],
        'resolved': file_identity(resolved_path), 'budget': file_identity(budgets[0]),
        'compile_commands': file_identity(build / 'compile_commands.json'),
        'metrics': budget['metrics'], 'physical_status': 'not_executed'}


def build_case(case, output, environment, *, bss=0, rom=0, reject=False, toolchain=None, fault=False):
    from tools.evidence.common import file_identity
    output.mkdir(parents=True, exist_ok=False)
    memory = ({'static_ram_limit_bytes': case['linker_sram_bytes'],
               'flash_load_limit_bytes': case['code_flash_bytes']} if bss or rom else {})
    assembly = inputs(case, output / 'input', memory=memory)
    build = output / 'build'
    configure = ['cmake', '-S', str(HERE), '-B', str(build), '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain or ROOT / 'cmake/toolchains/arm-gcc.cmake'),
        '-DNEXUS_SOURCE_ROOT=' + str(ROOT), '-DNEXUS_ASSEMBLY_FILE=' + str(assembly),
        '-DNEXUS_GD32_MATRIX_GPIO=' + ('ON' if case['gpio'] else 'OFF')]
    if fault:
        configure.append('-DNEXUS_GD32_MATRIX_FAULT=ON')
    for kind, size in [('BSS', bss), ('ROM', rom)]:
        if size:
            configure.append(f'-DNEXUS_GD32_MATRIX_{kind}_BYTES={size}')
    admitted = execute(configure, output, 'configure', environment)
    if admitted.returncode:
        raise ValueError('Configure failed; see ' + str(output / 'configure.command.json'))
    linked = execute(['cmake', '--build', str(build), '--target',
                      'nexus_gd32_family_consumer', '--parallel', '1'],
                     output, 'build', environment)
    if reject:
        diagnostics = linked.stdout + linked.stderr
        if linked.returncode == 0 or not re.search(
                r'overflowed by|will not fit in region|region .* overflow', diagnostics):
            raise ValueError('The smaller density did not fail at the real linker boundary')
        return {'part': case['part'], 'status': 'expected_linker_rejection',
            'actual_exit_code': linked.returncode, 'bss_bytes': bss, 'rom_bytes': rom,
            'build_command': file_identity(output / 'build.command.json')}
    if linked.returncode:
        raise ValueError('Build failed; see ' + str(output / 'build.command.json'))
    return inspect(case, build, fault=fault)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--fault', action='store_true',
                        help='select the M4 exception owner and its dedicated SRAM profile')
    parser.add_argument('--part', action='append', default=[],
                        help='explicit development subset; default builds all 104')
    parser.add_argument('--package', choices=('gd32f403', 'gd32f4xx'),
                        help='select only one package without requiring the other package files')
    parser.add_argument('--toolchain', type=Path,
                        default=Path(os.environ.get('CMAKE_TOOLCHAIN_FILE',
                            str(ROOT / 'cmake/toolchains/arm-gcc.cmake'))),
                        help='existing CMake toolchain; its compiler selection or PATH is authoritative')
    args = parser.parse_args()
    if ((ROOT / '.nexus-source-sdk.json').is_file() or not (ROOT / '.git').exists()
            or not (ROOT / 'tools/evidence/identity.py').is_file()):
        parser.error('This image observer requires a full Nexus developer checkout. '
                     'An installed Source SDK uses the public CMake consumer and '
                     'the package-scoped configuration tests; no checkout fallback is permitted.')
    from tools.evidence.common import file_identity
    from tools.evidence.identity import observe_git_source
    args.toolchain = args.toolchain.resolve()
    if not args.toolchain.is_file():
        parser.error('Select an existing reviewed CMake toolchain with --toolchain or CMAKE_TOOLCHAIN_FILE')
    rows = cases(package=args.package)
    selected = [row for row in rows if not args.part or row['part'] in args.part]
    if args.part and {row['part'] for row in selected} != set(args.part):
        parser.error('Unknown exact matrix part')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    environment = dict(os.environ, PYTHONDONTWRITEBYTECODE='1',
        NEXUS_BUILD_JOBS='1', CMAKE_BUILD_PARALLEL_LEVEL='1')
    report = {'schema_version': 1, 'kind': 'gd32_family_compile_matrix',
        'status': 'running', 'scope': ('selected-development' if args.part else
                  'package:' + args.package if args.package else 'all-104'),
        'toolchain': file_identity(args.toolchain), 'fault_capture_selected': args.fault,
        'source_before': observe_git_source(ROOT), 'images': [], 'failures': [],
        'cross_density_controls': [], 'qualification': False,
        'physical_status': 'not_executed'}
    path = output / 'report.json'
    def save():
        path.write_text(json.dumps(report, indent=2) + '\n')
    save()
    for index, case in enumerate(selected, 1):
        try:
            image = build_case(case, output / case['part'], environment, toolchain=args.toolchain, fault=args.fault)
            report['images'].append(image)
            print(f'[{index}/{len(selected)}] {case["part"]}: linked and inspected', flush=True)
        except Exception as error:
            report['failures'].append({'part': case['part'], 'error': str(error)})
            print(f'[{index}/{len(selected)}] {case["part"]}: {error}', flush=True)
        save()
    if not args.part:
        by_part = {row['part']: row for row in rows}
        controls = [('ram-large', 'GD32F403CCT7', 81920, 0, False),
                    ('ram-small', 'GD32F403CCT6', 81920, 0, True),
                    ('code-small-f403', 'GD32F403CET6', 0, 307200, True),
                    ('code-large', 'GD32F470ZIT6', 0, 307200, False),
                    ('code-small', 'GD32F450ZIT6', 0, 307200, True)]
        controls = [control for control in controls if control[1] in by_part]
        for name, part, bss, rom, reject in controls:
            try:
                value = build_case(by_part[part], output / 'controls' / name,
                    environment, bss=bss, rom=rom, reject=reject, toolchain=args.toolchain, fault=args.fault)
                report['cross_density_controls'].append({'name': name, **value})
            except Exception as error:
                report['failures'].append({'control': name, 'part': part, 'error': str(error)})
            save()
    report['source_after'] = observe_git_source(ROOT)
    report['source_inputs_stable'] = report['source_before'] == report['source_after']
    report['status'] = 'failed' if report['failures'] else 'passed'
    report['successful_images'] = len(report['images'])
    report['limits'] = ['Compile/link and observed ELF facts only; no device execution.',
        'The F403 image has no GPIO; the other six device groups retain PA4 GPIO only.',
        'Uncommitted development results do not establish a clean release candidate.',
        'Aggregate source stability is recorded separately; each image keeps exact resolved identities.']
    save()
    print(json.dumps({'status': report['status'], 'successful_images': len(report['images']),
                      'failures': report['failures'], 'report': str(path)}), flush=True)
    return int(bool(report['failures']))


if __name__ == '__main__':
    raise SystemExit(main())
