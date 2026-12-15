"""Read-only developer views over the existing configuration authorities.

These views never choose an alternative mode, supply a source dependency graph,
or turn hardware facts into qualification. Generation still consumes typed IR.
"""

import argparse
from dataclasses import asdict, replace
import hashlib
import json
import os
from pathlib import Path
import sys

from tools.configure import (
    board_hardware, packages, resource_graph, selected_contracts, timer_advanced)
from tools.configure.generation import factory
from tools.configure.ir import ConfigurationIR, effective_projection, thaw
from tools.configure.resource_graph import json_value, normalize_resource


def project(result):
    """Return the JSON projection without mutating the immutable resolution."""
    return result.to_dict() if hasattr(result, "to_dict") else result


def physical_scope(data, context=None):
    """Configuration never substitutes for a station's physical evidence."""
    model = (context is not None and
             context.descriptor.family == data["soc_family"] and
             context.provider.MODEL is True and
             data.get("cpu", {}).get("arch") == "native")
    return ("not_applicable" if model or data["soc_family"] == "native" else
            "not_established_by_configuration")


def limitations(data):
    """Do not display the legacy IR placeholder as a station observation."""
    return [item for item in data.get("limitations", [])
            if item != "Physical qualification not executed"]


def describe(result):
    """Explain decisions and obligations; budgets remain distinct from costs."""
    data = project(result)
    contracts = ({item.id: selected_contracts.describe(item)
                  for item in result.controllers}
                 if hasattr(result, "controllers") else {})
    clock = data["clock"]
    lines = [f"Platform: {data['part']} / {data['board']}",
             f"Family: {data['soc_family']}  Backend: {data['backend']}",
             f"Clock: {data['clock_profile']} ({clock['core_hz']} Hz core)",
             f"Optimization: {data['optimization']}",
             f"Configuration: {data['configuration_sha256']}",
             "Physical verification: " + physical_scope(
                 data, getattr(result, "provider_context", None)),
             "Consult exact-board station records for physical evidence.",
             "", "Controllers:"]
    if "hardware" in data:
        selected = data["hardware"]["selected"]
        lines[8:8] = ["Board hardware choices (declared, not inspected):", *(
            "  " + option + ": " + selected.get(option, "<unselected>")
            for option in data["hardware"]["options"]), ""]
    for item in data["controllers"]:
        lines.append(f"  {item['kind']}.{item['id']}: {item['controller']} / "
                     f"{item['mode']} (binding {item['binding']})")
        contract = contracts.get(item["id"])
        if contract is not None:
            lines.append(f"    Public face: {contract.public_class}; "
                         f"features={','.join(contract.features) or 'none'}")
            lines.append(f"    Transfer: unit={contract.unit}; "
                         f"unit_bytes={contract.unit_bytes}; "
                         f"alignment={contract.buffer_alignment}; "
                         f"maximum={contract.max_transfer_units}")
            lines.append(f"    Continuity: {contract.continuity}; "
                         f"abort_scope={contract.abort_scope}; "
                         f"DMA policy={contract.dma_policy}")
        lines.append("    Pins: " + ", ".join(
            f"{pin['pin']}:{pin['function']}" for pin in item["pins"]))
        if item.get("dma"):
            lines.append("    DMA: " + ", ".join(item["dma"]))
        if "irq_priority" in item:
            lines.append(f"    IRQ priority: {item['irq_priority']}; "
                         f"calls_os: {item.get('calls_os', False)}")
        for field in ("baud", "max_hz", "rx_capacity", "event_capacity",
                      "stream_resolution", "timing_resolution"):
            if field in item:
                lines.append(f"    {field}: " + json.dumps(item[field],
                                                           sort_keys=True))
    if not data["controllers"]:
        lines.append("  none selected")
    lines.extend(("", "Endpoints:"))
    for item in data["devices"]:
        lines.append(f"  {item['id']}: {item['controller']} / {item['driver']}")
    if not data["devices"]:
        lines.append("  none selected")
    lines.extend(("", "Factory access (assembly-local nominal identities):"))
    accessors = (factory.accessors(result)
                 if hasattr(result, "controllers") else ())
    for include in sorted({item.include for item in accessors}):
        lines.append(f'  #include "{include}"')
    for item in accessors:
        lines.append(f"  {item.class_name}.{item.id}: {item.return_type}")
        lines.append(f"    {item.getter}({item.reference})")
    if not accessors:
        lines.append("  none selected")
    lines.extend(("", "Resource owners:"))
    for claim in data["claims"]:
        lines.append(f"  {claim['key']}: {claim['owner']} "
                     f"({claim['mode']}; source {claim['source']})")
    lines.extend(("", "Memory domains:"))
    for region in data["memory"]:
        lines.append(f"  {region['id']}: 0x{region['origin']:08x}, "
                     f"{region['size']} bytes; DMA=" + json.dumps(
                         region.get("dma_engines", region.get("dma")),
                         sort_keys=True))
    lines.extend(("", "Declared budgets (not measured ELF or stack costs):"))
    for name, value in sorted(data["memory_budgets"].items()):
        lines.append(f"  {name}: " + json.dumps(value, sort_keys=True))
    lines.extend(("", "Execution responsibility:",
                  "  The product owns service, waits, queues and shutdown.",
                  "  Cancel or timeout does not return borrowed storage; "
                  "observe SETTLED.", "", "Limitations:"))
    lines.extend("  " + text for text in limitations(data))
    lines.extend(("", "Reviewed input identities:"))
    lines.extend("  " + item["path"] for item in data["inputs"])
    return "\n".join(lines)


def dependency_view(result):
    """Expose selection and claims without inferring CMake link edges."""
    return thaw({
        "board": result.board, "part": result.part, "backend": result.backend,
        "configuration_sha256": result.configuration_sha256,
        "image_sha256": result.image_sha256,
        "components": result.components, "required_io_domains": result.required_io_domains,
        "source_dependencies": result.source_dependencies, "inputs": result.inputs,
        "claims": result.projection()["claims"],
    })


def difference_impacts(before, after, changes):
    """Explain changed public contracts without estimating a linked cost."""
    impacts = []

    def append(category, path, old, new, obligation):
        impacts.append({"category": category, "path": path,
                        "before": json_value(old), "after": json_value(new),
                        "obligation": obligation})

    for change in changes:
        path = change["path"]
        field = path.rsplit(".", 1)[-1]
        if (path.startswith("memory_budgets.") or
                field.endswith(("_capacity", "_bytes")) or
                field in {"rx_count", "tx_count", "blocks"}):
            append("storage", path, change["before"], change["after"],
                   "Review caller storage and measure the linked image; "
                   "declared capacity is not a measured saving.")

    def faces(result):
        controllers = {item.id: item for item in result.controllers}
        records = {"controllers." + item.id: selected_contracts.describe(item)
                   for item in result.controllers}
        records.update({"devices." + item.id: selected_contracts.describe(
            controllers[item.controller], item) for item in result.devices})
        return records

    def factory_ids(result):
        groups = {}
        for record in selected_contracts.for_configuration(result):
            groups.setdefault(record.public_class, []).append(record.id)
        return groups

    old_ids, new_ids = factory_ids(before), factory_ids(after)
    for name in sorted(old_ids.keys() | new_ids.keys()):
        old, new = old_ids.get(name, []), new_ids.get(name, [])
        if old != new:
            append("factory_ids", "factory_ids." + name, old, new,
                   "Recompile consumers; generated numeric IDs belong to "
                   "this exact assembly and must not be persisted as ABI.")

    old_faces, new_faces = faces(before), faces(after)
    transfer_fields = ("unit", "unit_bytes", "buffer_alignment",
                       "max_transfer_units", "max_messages",
                       "max_segment_units", "max_segments", "max_total_units",
                       "word_bits")
    execution_fields = ("mode", "model", "features", "abort_scope",
                        "continuity", "timestamp_source", "dma_policy",
                        "cache_line_bytes", "dma_engines")
    for path in sorted(old_faces.keys() | new_faces.keys()):
        old, new = old_faces.get(path), new_faces.get(path)
        old_class = old.public_class if old is not None else None
        new_class = new.public_class if new is not None else None
        if old_class != new_class:
            append("public_interface", path, old_class, new_class,
                   "Use the selected typed face and factory namespace; "
                   "do not cast between nominal interfaces.")
        for category, fields, obligation in (
            ("transfer_contract", transfer_fields,
             "Review payload units, bounds and alignment before reusing "
             "request or buffer storage."),
            ("execution", execution_fields,
             "Review the product executor, service, DMA/cache and stop "
             "sequence; cancel does not release borrowed storage."),
        ):
            left = ({key: getattr(old, key) for key in fields}
                    if old is not None else None)
            right = ({key: getattr(new, key) for key in fields}
                     if new is not None else None)
            if left != right:
                append(category, path, left, right, obligation)
    return impacts


def projection_changes(old, new):
    """Describe field changes, preserving absence and instance order."""
    changes = []
    missing = object()

    def named(values):
        return (isinstance(values, list) and
                all(isinstance(item, dict) and isinstance(item.get("id"), str)
                    for item in values) and
                len({item["id"] for item in values}) == len(values))

    def compare(path, left, right):
        if type(left) is type(right) and left == right:
            return
        if isinstance(left, dict) and isinstance(right, dict):
            for name in sorted(left.keys() | right.keys()):
                compare(path + "." + name, left.get(name, missing),
                        right.get(name, missing))
        elif named(left) and named(right):
            # Identity makes a storage/mode change readable; order still
            # matters to emitted enum values and initialization sequencing.
            compare(path + ".$order", [item["id"] for item in left],
                    [item["id"] for item in right])
            compare(path, {item["id"]: item for item in left},
                    {item["id"]: item for item in right})
        elif (isinstance(left, list) and isinstance(right, list) and
              len(left) == len(right) and
              all(isinstance(item, dict) for item in left + right)):
            # A CAN filter's numeric ID is a match value, not an instance ID.
            for index, (previous, current) in enumerate(zip(left, right)):
                compare(f"{path}[{index}]", previous, current)
        else:
            changes.append({"path": path,
                            "before_present": left is not missing,
                            "after_present": right is not missing,
                            "before": None if left is missing else left,
                            "after": None if right is missing else right})

    for field in sorted(old.keys() | new.keys()):
        compare(field, old.get(field, missing), new.get(field, missing))
    return changes


def differences(before, after):
    """Compare resolved decisions without importing audit files as input."""
    changes = projection_changes(effective_projection(before),
                                 effective_projection(after))
    return {"schema_version": 1,
            "before_configuration": before.configuration_sha256,
            "after_configuration": after.configuration_sha256,
            "measurement": "declared configuration, not measured",
            "changes": changes,
            "impacts": difference_impacts(before, after, changes)}


def board_catalogue(gate, root, *, board=None, board_package=None,
                    soc_package=None, test_support=False):
    """Read reviewed routes without inventing a backend, clock or assembly."""
    root = root.resolve()
    gate.sdk.verify(root)
    if board is not None:
        if not gate.IDENTIFIER.fullmatch(board):
            gate.fail("Board id cannot be a path; use explicit board_package")
        from tools.configure import authored
        directory = authored.builtin_board_directory(
            root, board, gate.fail, test_support=test_support)
    else:
        directory = Path(board_package)
    directory = gate.board_directory(directory)
    snapshots = {}
    read = gate._SnapshotReader(snapshots)
    board_data = gate.validate_board_declaration(read(directory / "board.json"))
    hardware_conditions = gate.validate_board_context(board_data)
    family = gate.identity(board_data["soc_family"], "SoC family")
    context = gate.integration_package.select(
        str(soc_package) if soc_package is not None else None,
        family=family, root=root, assembly_directory=Path.cwd(),
        test_support=test_support, read=read)
    provider = context.provider
    part = gate.identity(board_data["soc"], "exact part")
    soc_dir = context.source_directory
    source_owner = root / ("tests/support/native" if family == "native" and
                           test_support else "soc")
    if (not context.external and (soc_dir.is_symlink() or
            not soc_dir.resolve().is_relative_to(source_owner))):
        gate.fail("SoC package escapes owned source")
    soc_path = (context.package.fact("soc") if context.package is not None else
                gate.contained_file(soc_dir, "soc.json"))
    soc = (packages.read_soc(context.package, read=read)
           if context.package is not None else read(soc_path))
    if context.external and context.package is None and "source_lock" in soc:
        gate.fail("External SDK sources must be bound by package inputs; "
                  "Nexus source_lock belongs to internal integrations")
    catalog = None
    if context.descriptor.device_catalog is not None:
        catalog_path = (context.package.fact("device_catalog") if context.package is not None
                        else gate.contained_file(soc_dir, context.descriptor.device_catalog))
        catalog = read(catalog_path)
    selected = gate.resolve_device_facts(soc, part, provider, catalog=catalog)
    soc, device, provider = selected.soc, selected.device, selected.provider
    policy = getattr(provider, "binding_policy", None)
    context = replace(context, provider=provider,
        binding_policy=(policy.with_irq_bindings(selected.irq_bindings,
            soc["controllers"]) if policy is not None else None))
    if soc["id"] != family:
        gate.fail("Board SoC family differs from the package identity")
    routes_path = (context.package.fact("routes") if context.package is not None else
                   gate.contained_file(soc_dir, "routes.json"))
    routes_doc = read(routes_path)
    routes = gate.resolve_routes(routes_doc, soc, part, provider,
                                 controller_profiles=selected.controller_profiles)
    bindings = gate.resolve_bindings(board_data, routes, part, hardware_conditions,
                                     pad_facts=getattr(provider, "PAD_FACTS", None))
    reservations = gate.reserved_claims(soc, board_data, provider)
    inputs = [*snapshots, *context.inputs]
    for name in gate.sequence(board_data.get("inputs", []), "declared Board inputs"):
        inputs.append(gate.contained_file(directory, name))
    if context.package is not None:
        gate.fact_references.read_package(context.package, soc["variants"], provider, read=read)
    gate.bind_input_identities(inputs, root, snapshots, None, context)
    return {**({"hardware": hardware_conditions.to_dict()}
                if hardware_conditions is not None else {}),
            "_provider_context": context, "cpu": device.cpu,
            "board": board_data["id"], "part": part, "soc_family": family,
            "board_bindings": bindings, "routes": routes,
            "claims": reservations,
            "controller_facts": thaw(soc["controllers"]),
            "controllers": [], "limitations": board_data["unknowns"],
            "physical_pcb_revision": board_data["physical_pcb_revision"],
            "board_clocks": board_data["clocks"],
            "physical_qualified": False,
            "fact_sources": sorted(str(path) for path in set(inputs))}


def binding_facts(gate, result, root):
    """Read the exact SoC bytes bound by IR without changing its identity."""
    if not isinstance(result, ConfigurationIR):
        raise TypeError("Assembly queries require ConfigurationIR")
    data = result.to_dict()
    context = result.provider_context
    metadata = context.descriptor
    if context.package is not None:
        path = context.package.fact("soc")
        catalog_path = (context.package.fact("device_catalog")
                        if "device_catalog" in context.package.facts else None)
    else:
        source = context.source_directory
        path = source / "soc.json"
        catalog_path = source / metadata.device_catalog if metadata.device_catalog is not None else None
    snapshots = {}
    read = gate._SnapshotReader(snapshots)

    def bound_fact(source):
        label = ("soc-package/" + context.identity["id"] + "/" +
                 source.relative_to(context.directory).as_posix()
                 if context.external else
                 source.relative_to(root).as_posix())
        expected = next((item["sha256"] for item in data["inputs"]
                         if item["path"] == label), None)
        facts = read(source)
        if expected is None or hashlib.sha256(read.snapshot_bytes(source)).hexdigest() != expected:
            gate.fail("Binding query facts differ from the resolved input: " + str(source))
        return facts

    facts = (packages.read_soc(context.package, read=bound_fact)
             if context.package is not None else bound_fact(path))
    catalog = bound_fact(catalog_path) if catalog_path is not None else None
    selected = gate.resolve_device_facts(facts, data["part"], context.provider,
                                        catalog=catalog)
    return {**data, "controller_facts": thaw(selected.soc["controllers"]),
            "_provider_context": context,
            "_controllers": result.controllers}


def bindings_view(result, *, kind=None):
    """Show routing candidates and current ownership, not mode admission."""
    data = project(result)
    context = getattr(result, "provider_context", None)
    if context is None:
        context = data.get("_provider_context")
    if context is None:
        raise TypeError("Binding queries require ConfigurationIR or a verified catalogue")
    provider = context.provider
    controllers = getattr(result, "controllers", data.get("_controllers", ()))
    facts = data.get("controller_facts")
    if facts is None:
        facts = getattr(provider, "soc", {}).get("controllers", {})
    claims = data.get("resource_plan", {}).get("claims", data["claims"])

    def occupied_resources(resources):
        return [claim for claim in claims if any(
            resource_graph.related(claim["key"], key) for key in resources)]

    rows = []
    for name, binding in sorted(data["board_bindings"].items()):
        route = data["routes"][binding["route"]]
        if kind is not None and route["kind"] != kind:
            continue
        keys = set(resource_graph.route_keys(route))
        hardware = (timer_advanced.selected_hardware(
            route, facts[route["controller"]], provider)
            if route["controller"] in facts else {"irq": ()})
        occupied = occupied_resources(keys)
        selected = [item["id"] for item in data["controllers"]
                    if item["binding"] == name]
        modes = {}
        for mode in route["modes"]:
            shape, irqs, resources, dma = resource_graph.mode_resources(
                route, hardware, mode)
            owners = [item for item in controllers
                      if item.binding == name and item.mode == mode]
            if owners:
                # Options may narrow pads or select extra triggers and DMA.
                resource_keys = {claim.key for item in owners
                                 for claim in item.integration.resources}
                dma = [lane for item in owners for lane in item.dma]
                scope = "selected controller claims"
            else:
                dma_keys = resource_graph.dma_keys(provider, shape, dma)
                resource_keys = {*keys, *irqs, *route.get("register_settings", {})}
                resource_keys.update(map(normalize_resource, resources))
                resource_keys.update(map(normalize_resource, dma_keys))
                scope = ("reviewed mode facts; selected options "
                         "and complete reservation checks still required")
            modes[mode] = {
                "implementation": provider.mode_implementation(
                    route["kind"], mode, route["controller"]),
                "model": provider.MODEL,
                "execution": asdict(shape), "dma": list(dma),
                "resources": list(resources), "resource_keys": sorted(resource_keys),
                "occupied_resources": occupied_resources(resource_keys),
                "admission": "configuration-required",
                "resource_scope": scope}
        rows.append({"binding": name, "kind": route["kind"],
                     "controller": route["controller"], "route": route["id"],
                     "modes": route["modes"], "pins": route["pins"],
                     "selected_by": selected, "occupied_resources": occupied,
                     "mode_contracts": modes,
                     "admission": "configuration-required"})
        if "requires" in binding:
            rows[-1].update(
                hardware_requirements=binding["requires"],
                hardware_selection=board_hardware.binding_status(
                    binding, data.get("hardware")))
        if "electrical" in binding:
            rows[-1]["electrical"] = thaw(binding["electrical"])
    return {**({"hardware": data["hardware"]} if "hardware" in data else {}),
            "schema_version": 1, "board": data["board"], "part": data["part"],
            "physical_verification": physical_scope(data, context), "bindings": rows,
            "selection": {"family": data["soc_family"],
                          "backend": data.get("backend"),
                          "clock_profile": data.get("clock_profile"),
                          "physical_pcb_revision": data.get(
                              "physical_pcb_revision")},
            "fact_sources": data.get("fact_sources", [
                item["path"] for item in data.get("inputs", [])]),
            "limitations": limitations(data)}


def render_bindings(view):
    lines = [f"Board: {view['board']} ({view['part']})",
             "Physical verification: " + view["physical_verification"],
             "Consult exact-board station records for physical evidence.",
             "Routes are candidates; complete configuration is required."]
    for row in view["bindings"]:
        lines.append(f"{row['binding']}: {row['kind']} {row['controller']} "
                     f"modes={','.join(row['modes'])} "
                     f"[{row['admission']}]")
        if row["selected_by"]:
            lines.append("  Selected by: " + ", ".join(row["selected_by"]))
        if "electrical" in row:
            lines.append("  Required electrical: " +
                         json.dumps(row["electrical"], sort_keys=True))
        for item in row["occupied_resources"]:
            lines.append(f"  Occupied {item['key']}: {item['owner']} "
                         f"(source {item['source']})")
        for mode, contract in row["mode_contracts"].items():
            lines.append("  " + mode + " resources: " +
                         ", ".join(contract["resource_keys"]))
            for item in contract["occupied_resources"]:
                lines.append(f"    {item['key']}: {item['owner']} "
                             f"(source {item['source']})")
    return "\n".join(lines)


def init_contents(gate, args):
    """Render explicit small profiles; normal resolution admits the result."""
    quoted = lambda value: json.dumps(value, ensure_ascii=True)
    if (args.board is None) == (args.board_package is None):
        gate.fail("Select exactly one --board or --board-package")
    if args.board_package is not None:
        package = gate.board_directory(args.board_package)
        relative = os.path.relpath(package, args.output.parent.resolve())
        board_line = "board_package = " + quoted(Path(relative).as_posix())
    else:
        board_line = "board = " + quoted(args.board)
    lines = ["schema = 2", board_line]
    if args.soc_package is not None:
        package = gate.integration_package.directory(args.soc_package)
        relative = os.path.relpath(package, args.output.parent.resolve())
        lines.append("soc_package = " + quoted(Path(relative).as_posix()))
    lines += ["backend = " + quoted(args.backend),
             "clock = " + quoted(args.clock),
             "", "[memory]", "main_stack_bytes = 2048", "libc_heap_bytes = 0"]
    if args.profile != "empty":
        if args.binding is None:
            gate.fail("A nonempty profile requires an explicit --binding")
        gate.c_identity(args.instance)
        mode = "output" if args.profile == "gpio" else "irq"
        lines += ["", f"[{args.profile}.{args.instance}]",
                  "binding = " + quoted(args.binding),
                  "mode = " + quoted(mode)]
        if args.profile == "uart":
            lines += ["baud = 115200", f"[{args.profile}.{args.instance}.rx]",
                      'format = "events"', "capacity = 64",
                      f"[{args.profile}.{args.instance}.irq]", "priority = 5",
                      "calls_os = false"]
    elif args.binding is not None:
        gate.fail("Empty profile has no binding")
    return "\n".join(lines) + "\n"


def run(gate, argv=None):
    """Keep the existing command entry while exposing explicit read views."""
    arguments = list(sys.argv[1:] if argv is None else argv)
    commands = {"generate", "check", "explain", "dependencies", "list-bindings", "init",
                "diff", "provider-check"}
    command = (arguments.pop(0) if arguments and arguments[0] in commands
               else "generate")
    parser = argparse.ArgumentParser(description=gate.__doc__)
    parser.add_argument("--source-root", type=Path, default=gate.ROOT)
    parser.add_argument("--test-support", action="store_true",
                        help="enable explicit host-model test assembly")
    parser.add_argument("--diagnostics-json", action="store_true",
                        help="write configuration rejections as JSON on stderr")
    parser.add_argument("--assembly", type=Path,
                        required=command not in {"init", "list-bindings"})
    parser.add_argument("--output", type=Path,
                        required=command in {"generate", "init"})
    if command in {"explain", "dependencies", "list-bindings", "diff", "provider-check"}:
        parser.add_argument("--json", action="store_true")
    if command in {"init", "list-bindings"}:
        parser.add_argument("--board")
        parser.add_argument("--board-package", type=Path)
        parser.add_argument("--soc-package", type=Path)
    if command == "list-bindings":
        parser.add_argument("--kind", choices=sorted(gate.KINDS))
    if command == "init":
        parser.add_argument(
            "--backend", required=True,
            choices=("native", "baremetal", "freertos", "threadx"))
        parser.add_argument("--clock", required=True)
        parser.add_argument("--profile", choices=("empty", "gpio", "uart"),
                            default="empty")
        parser.add_argument("--binding")
        parser.add_argument("--instance", default="device0")
    if command == "diff":
        parser.add_argument("--against", required=True, type=Path)
    if command == "provider-check":
        parser.add_argument("--expect-family")
        parser.add_argument("--expect-part")
    args = parser.parse_args(arguments)
    context = args.assembly

    def resolve(path):
        nonlocal context
        context = path
        return gate.resolve_ir(path, args.source_root,
                               test_support=args.test_support)

    try:
        if command == "init":
            context = args.output
            if args.output.exists() or args.output.is_symlink():
                gate.fail("init refuses to overwrite an existing "
                          "authored configuration")
            if args.output.suffix != ".toml":
                gate.fail("init output must be authored TOML (.toml)")
            contents = init_contents(gate, args)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            # Own the path only after exclusive create succeeds. A failed
            # write or validation then removes only our incomplete file.
            stream = args.output.open("x", encoding="utf-8")
            validated = False
            try:
                with stream:
                    stream.write(contents)
                result = resolve(args.output)
                validated = True
            finally:
                # Control exceptions must also withdraw our incomplete file.
                if not validated:
                    args.output.unlink(missing_ok=True)
        elif command == "generate":
            result = gate.configure(args.assembly, args.output,
                                    args.source_root,
                                    test_support=args.test_support)
        elif command == "list-bindings":
            if args.assembly is not None and args.soc_package is not None:
                gate.fail("--assembly owns soc_package; --soc-package requires "
                          "a Board-first query")
            if sum(item is not None for item in (
                    args.assembly, args.board, args.board_package)) != 1:
                gate.fail("Select exactly one --assembly, --board "
                          "or --board-package")
            if args.assembly is None:
                from tools.configure import authored
                directory = (args.board_package if args.board_package else
                             authored.builtin_board_directory(
                                 args.source_root, args.board, gate.fail,
                                 test_support=args.test_support))
                context = directory / "board.json"
            result = (resolve(args.assembly) if args.assembly is not None else
                      board_catalogue(gate, args.source_root, board=args.board,
                                      board_package=args.board_package,
                                      soc_package=args.soc_package,
                                      test_support=args.test_support))
            if args.assembly is not None:
                result = binding_facts(gate, result, args.source_root)
        else:
            result = resolve(args.assembly)
        if command == "provider-check":
            from tools.configure import onboarding
            report = onboarding.check(
                result, expected_family=args.expect_family,
                expected_part=args.expect_part)
            if args.json:
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print("Provider configuration checked: " + report["family"] +
                      "/" + report["part"] + "/" + report["board"])
                print("Checks: " + ", ".join(report["checks"]))
                print("Physical verification: " +
                      report["physical_verification"])
                print(report["scope"])
        elif command == "dependencies":
            view = dependency_view(result)
            if args.json:
                print(json.dumps(view, indent=2, sort_keys=True))
            else:
                print(view["part"], view["board"], view["backend"])
                print("I/O", *view["required_io_domains"])
                print("Components", *view["components"])
                for item in view["source_dependencies"]:
                    print("Source", json.dumps(item, sort_keys=True))
                for claim in view["claims"]:
                    print("Resource", claim["key"], claim["owner"], claim["source"])
                for item in view["inputs"]:
                    print("Input", item["path"], item["sha256"])
        elif command == "explain":
            print(json.dumps(project(result), indent=2, sort_keys=True)
                  if args.json else describe(result))
        elif command == "list-bindings":
            view = bindings_view(result, kind=args.kind)
            print(json.dumps(view, indent=2, sort_keys=True)
                  if args.json else render_bindings(view))
        elif command == "diff":
            delta = differences(result, resolve(args.against))
            if args.json:
                print(json.dumps(delta, indent=2, sort_keys=True))
            else:
                print("Configuration changes (declared, not measured):")
                for item in delta["changes"]:
                    old = (json.dumps(item["before"], sort_keys=True)
                           if item["before_present"] else "<absent>")
                    new = (json.dumps(item["after"], sort_keys=True)
                           if item["after_present"] else "<absent>")
                    print(item["path"] + ": " + old + " -> " + new)
                if not delta["changes"]:
                    print("  no effective changes")
                for impact in delta["impacts"]:
                    print("  " + impact["category"] + " " + impact["path"] +
                          ": " + impact["obligation"])
        else:
            data = project(result)
            print(f"Resolved {data['part']}/{data['board']}/"
                  f"{data['backend']}: "
                  f"{data['configuration_sha256']}")
        return 0
    except (gate.ConfigurationError, OSError, ValueError,
            TypeError, KeyError) as error:
        if args.diagnostics_json:
            diagnostic = (error.diagnostic(context) if isinstance(
                error, gate.ConfigurationError) else
                {"code": "input_error", "message": str(error),
                 "source": str(context) if context is not None else None})
            print(json.dumps(diagnostic, sort_keys=True), file=sys.stderr)
        else:
            source = f" [{context}]" if context is not None else ""
            print(f"Nexus configuration rejected{source}: {error}",
                  file=sys.stderr)
        return 1
