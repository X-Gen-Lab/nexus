"""Exact fixture inputs shared by configuration and real image observations."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
HERE = Path(__file__).resolve().parent


def cases(*, package=None):
    value = json.loads((HERE / 'cases.json').read_text())
    rows = value['cases']
    if value['schema_version'] != 1 or len(rows) != 104:
        raise ValueError('The exact ordering matrix must contain 104 parts')
    if len({row['part'] for row in rows}) != len(rows):
        raise ValueError('Duplicate exact part in the matrix')
    if package is not None:
        if package not in {'gd32f403', 'gd32f4xx'}:
            raise ValueError('Unknown GD32 matrix package')
        rows = [row for row in rows if row['family'] == package]
    return rows


def inputs(case, output, *, root=ROOT, part=None, memory=None, route=None):
    """Author a software-only external Board and a normal schema-2 assembly."""
    output = Path(output)
    board = output / 'board'
    board.mkdir(parents=True, exist_ok=True)
    gpio = case['gpio']
    selected = case['part'] if part is None else part
    bindings = ([{'id': 'status', 'controller': 'GPIOA',
                  'route': route or 'gpio-pa4', 'mask': 16, 'initial': 0}]
                if gpio else [])
    (board / 'board.json').write_text(json.dumps({
        'schema_version': 1, 'id': selected.lower() + '-software-matrix',
        'soc': selected, 'soc_family': case['family'],
        'source_revision': 'datasheet-ordering-20261201',
        'physical_pcb_revision': None, 'clocks': {}, 'bindings': bindings,
        'reserved_resources': ['PA13', 'PA14'],
        'unknowns': ['Silicon-only software reference; no PCB or physical execution',
                     'Internal oscillator accuracy and physical timing unmeasured'],
        'provenance': []}, indent=2) + '\n')
    values = {'main_stack_bytes': 2048, 'libc_heap_bytes': 0,
              'flash_load_limit_bytes': 65536, 'static_ram_limit_bytes': 16384}
    values.update(memory or {})
    assembly = output / 'assembly.toml'
    assembly.write_text('schema=2\n'
        + 'soc_package=' + json.dumps(str(Path(root) / 'soc/gd32' / case['family'])) + '\n'
        + 'board_package="board"\nbackend="baremetal"\n'
        + 'clock="' + ('irc8' if case['family'] == 'gd32f403' else 'irc16') + '"\n'
        + 'optimization="Os"\n[memory]\n'
        + ''.join(f'{name}={value}\n' for name, value in values.items())
        + ('[gpio.status]\nbinding="status"\nmode="output"\n' if gpio else ''))
    return assembly
