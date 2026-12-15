"""Validate worker-specific evidence before it enters the common receipt ledger."""

from pathlib import Path, PureWindowsPath

from tools.evidence.common import digest, load_json, regular_file, sha256_value, stream_digest


# Scope tags are part of the existing reports. Two drivers can share a filename.
ARM_SCOPES = {
    "arch-compiler": "cortex_m_primitives_and_atomic_compiler_probe",
    "cache-control": "m7_cold_cache_leaf",
    "cortex-runtime": "production_runtime_cpu_software_reference_matrix",
    "os-profiles": "authored_kernel_profile_link_and_resource_matrix",
    "os-wait-cost": "linked_wait_abi_cost_models",
    "os-resources": "production_os_resource_and_retained_instruction_matrix",
    "stm32-memory": "development_actual_platform_arm_elf",
    "stm32f4-devices": "sdk_device_compile",
    "os-mpu": "real_mpu_kernel_link_and_domains",
    "os-secure-runtime": "real_cmse_two_image_link",
    "os-threadx": "threadx-production-arm-matrix",
}


def check_arm(relative, report, *, directory=None):
    from scripts.ci.qualification import arm

    kind = Path(relative).parent.name
    field = "kind" if kind == "os-threadx" else "scope"
    if (report.get(field) != ARM_SCOPES[kind] or not report.get("commands") or
            report.get("physical_status") != "not_executed"):
        raise ValueError("missing or mismatched ARM report " + relative)
    try:
        arm.check(kind, report, directory)
    except (KeyError, TypeError, AttributeError, IndexError) as error:
        raise ValueError("malformed target evidence " + relative) from error


def check_suite(relative, report):
    from tools.testing.module_workers import module_digests
    from tools.testing.run_tool_tests import complete_counts, discover_cases

    suite = ("documentation" if relative == "quality/docs-tests.json"
             else Path(relative).stem.removeprefix("tools-"))
    if (report.get("status") != "passed" or report.get("suite") != suite or
            report.get("scope") != "full-tool-domain" or
            not complete_counts(report)):
        raise ValueError("incomplete tool suite " + relative)
    expected = discover_cases(suite)
    cases = sorted(case for ids in expected.values() for case in ids)
    flat = suite in ("documentation", "esp-idf")
    if (len(cases) != report["executed"] or
            report.get("case_ids") != (cases if flat else expected) or
            (not flat and report.get("modules") != module_digests(expected))):
        raise ValueError("incomplete tool identities " + relative)


def check_style(root, report):
    from scripts.tools import format as formatting

    if (report.get("full_source_check") is not True or report.get("selection_scope") != "full"
            or report.get("errors") != [] or type(report.get("source_files_checked")) is not int):
        raise ValueError("incomplete style coverage")
    try:
        paths = formatting.find_source_files(root)
    except formatting.FormatError as error:
        raise ValueError(str(error)) from error
    expected = sorted((p.relative_to(root).as_posix(), digest(p)) for p in paths)
    actual = [(item["path"], item["source_sha256"]) for item in report["records"]]
    if not expected or len(expected) != report["source_files_checked"] or actual != expected:
        raise ValueError("style results differ from owned sources")


def check_documentation(source, report, directory, *, window=None):
    from tools.documentation import build, publication

    identity = report.get("source", {})
    if (report.get("kind") != "nexus_documentation_build" or
            report.get("mode") != "verify" or report.get("scope") != "all" or
            report.get("languages") != ["en", "zh_CN"] or
            identity.get("commit") != source["checkout"] or identity.get("tree") != source.get("tree")
            or identity.get("dirty") is not False or report.get("translations", {}).get("errors") != []
            or report.get("source_check", {}).get("status") != "passed"
            or report.get("source_check", {}).get("errors") != []):
        raise ValueError("incomplete documentation or wrong checkout")
    work = directory / "work"
    receipts = [Path(path) for path in report["command_receipts"]]
    if set(receipts) != set(work.glob("*.attempts/*/receipt.json")):
        raise ValueError("missing or unexpected documentation commands")
    stages = ["doxygen", "gettext", "html-en", "html-zh_CN"]
    for path, stage in zip(receipts, stages, strict=True):
        if path.parent.parent != work / (stage + ".attempts"):
            raise ValueError("wrong documentation command directory")
        command_receipt(path, "documentation-" + stage, window=window)
    with publication.lock(directory):
        view = publication.read(directory)
        files = build.inventory(directory / "site")
        if (publication.attempt(directory, view) != report or view.get("files") != files
                or report.get("files") != files or not {
                    "index.html", "en/index.html", "zh_CN/index.html"} <= files.keys()):
            raise ValueError("published documentation differs from the verified site")


def check_native(directory, preset, report, *, require_schedule=True):
    from scripts.ci.native_build import verify_schedule
    from scripts.ci.native_contracts import (
        check_ctest_settings, discovered_cases, executable_hashes, instrumentation,
    )
    from scripts.validation.junit import validate_junit

    ctest = report.get("ctest", {})
    suites = report.get("suites", [])
    for suite in [ctest, *suites]:
        cases = suite.get("cases", [])
        if (not cases or any(type(suite.get(k)) is not int for k in
                             ("tests", "passed", "skipped", "failures", "errors")) or
                suite.get("tests") != suite["passed"] or len(cases) != suite["passed"] or
                any(suite.get(k) != 0 for k in ("skipped", "failures", "errors")) or
                any(case.get("status") != "passed" or not case.get("name") for case in cases) or
                len({(c.get("classname"), c["name"]) for c in cases}) != len(cases)):
            raise ValueError("incomplete Native case list " + preset)
    registration = load_json(directory.parent / "google-contracts.json")
    binaries = [Path(name).name for name in registration["executables"]]
    plan = load_json(directory / "ctest-plan.txt", max_bytes=64 << 20)
    check_ctest_settings(plan)
    tests = [row["name"] for row in plan["tests"]]
    if (report.get("preset") != preset or type(report.get("passed")) is not int or
            not suites or report["passed"] != sum(s["passed"] for s in suites) or
            registration["schema"] != 1 or len(set(binaries)) != len(binaries) or
            sorted(binaries) != sorted(s["binary"] for s in suites) or
            len(set(tests)) != len(tests) or sorted(tests) != sorted(c["name"] for c in ctest["cases"])):
        raise ValueError("Native discovery and execution differ " + preset)
    commands = {row["command"][0]: row for row in plan["tests"]}
    declared = registration.get("standalone")
    if (not isinstance(declared, list) or not declared or len(set(declared)) != len(declared) or
            len(tests) != len(declared) + len(binaries) or len(commands) != len(tests) or
            set(commands) != set(declared + registration["executables"]) or
            any(commands[path]["command"] != [path] for path in registration["executables"])):
        raise ValueError("Incomplete Native executable coverage " + preset)
    expected = [dict(name=Path(path).stem, binary=Path(path).name, status="passed",
                     arguments=row["command"][1:])
                for path, row in commands.items() if path in declared]
    if (report.get("standalone") != expected or
            any(commands[path]["name"] != Path(path).stem for path in declared) or
            report.get("executable_sha256") != executable_hashes(plan, directory.parent) or
            report.get("instrumentation") != instrumentation(preset, directory.parent) or
            ctest != validate_junit(directory.parent / "ctest-results.xml")):
        raise ValueError("Native standalone, instrumentation or CTest evidence differs " + preset)

    beginning, end = report.get("runtime_ns", ())
    if type(beginning) is not int or type(end) is not int or not 0 < beginning <= end:
        raise ValueError("Invalid Native execution window")
    if {p.name for p in (directory / "google").iterdir()} != {name + ".xml" for name in binaries}:
        raise ValueError("Unexpected Native XML inventory")
    expected = {f"discovery-{index}.attempts" for index in range(len(binaries))}
    for folder in directory.glob("discovery-*.attempts"):
        if folder.name not in expected and any(
                "-" not in p.name or int(p.name.partition("-")[0]) >= beginning
                for p in folder.iterdir() if (p / "receipt.json").exists()):
            raise ValueError("Unplanned Native discovery attempt")
    build = directory.parent
    start = beginning

    def attempt(stage, arguments):
        nonlocal start
        view = load_json(directory / (stage + ".command.json"))
        raw = Path(view.pop("attempt_receipt", ""))
        attempts = directory / (stage + ".attempts")
        # Older attempts can coexist on a warm developer tree. Only this
        # invocation's attempt may back the latest view for each stage.
        current = [p for p in attempts.iterdir()
                   if "-" not in p.name or int(p.name.partition("-")[0]) >= beginning]
        if (current != [raw.parent] or raw.name != "receipt.json" or load_json(raw) != view or
                view["cwd"] != str(build.parent.parent) or
                not start <= view["started_ns"] <= view["finished_ns"] <= end):
            raise ValueError("Native command attempt differs " + stage)
        command = command_receipt(raw, stage)
        if command != arguments:
            raise ValueError("Native command differs " + stage)
        text = "".join(raw.with_name(name + ".txt").read_text(errors="replace")
                       for name in ("stdout", "stderr"))
        if (directory / (stage + ".txt")).read_text(errors="replace") != text:
            raise ValueError("Native command log differs " + stage)
        start = view["finished_ns"]

    ctest_tool = load_json(directory / "ctest-plan.command.json").get("command", [""])[0]
    if Path(ctest_tool).stem != "ctest":
        raise ValueError("Unexpected Native test runner")
    attempt("ctest-plan", [ctest_tool, "--test-dir", str(build), "--show-only=json-v1"])
    for index, (binary, suite) in enumerate(zip(binaries, suites, strict=True)):
        attempt(f"discovery-{index}", [registration["executables"][index],
                                        "--gtest_filter=*", "--gtest_list_tests"])
        discovery = directory / f"discovery-{index}.txt"
        expected = discovered_cases(regular_file(discovery).read_text(encoding="utf-8"))
        evidence = validate_junit(directory / "google" / (binary + ".xml"), google=True)
        if (suite != dict(evidence, binary=binary) or
                {(c["classname"], c["name"]) for c in suite["cases"]} != expected):
            raise ValueError("Native discovery mismatch " + binary)
    attempt("ctest-execution", [ctest_tool, "--preset", preset, "--test-dir", str(build),
                                "--output-on-failure", "--no-tests=error", "--parallel", "1",
                                "--output-junit", str(build / "ctest-results.xml")])
    if not require_schedule and "build_schedule_sha256" not in report:
        return None
    schedule = sha256_value(report.get("build_schedule_sha256"))
    if schedule != verify_schedule(preset, build):
        raise ValueError("Native runtime and build schedule differ")
    return schedule


def command_receipt(path, stage, *, window=None):
    record = load_json(path)
    if (record.get("stage") != stage or record.get("outcome") != "completed" or
            record.get("withdrawal_complete") is not True or record.get("withdrawal_stable") is not True or
            record.get("withdrawn_processes") != [] or not record.get("command") or
            any(type(record.get(key)) is not int or record[key] != 0
                for key in ("exit_code", "child_returncode"))):
        raise ValueError("unfinished command " + path.name)
    if window is not None and not (
            window[0] <= record["started_ns"] <= record["finished_ns"] <= window[1]):
        raise ValueError("command outside worker interval " + stage)
    for name in ("stdout", "stderr"):
        output = regular_file(path.with_name(name + ".txt"), nonempty=False)
        with output.open("rb") as stream:
            if (record[name]["bytes"] != output.stat().st_size or
                    record[name]["sha256"] != stream_digest(stream)):
                raise ValueError("wrong transcript " + name)
    return record["command"]


def sdk_commands(directory, report, *, window=None):
    receipts = set()
    for command in report["commands"]:
        path = directory / command["receipt"]
        if (path in receipts or path.parents[2] != directory or path.name != "receipt.json" or
                path.parents[1].name != Path(command["log"]).stem + ".attempts" or
                command_receipt(path, "source-sdk-consumer", window=window) != command["argv"]):
            raise ValueError("missing, repeated or mismatched SDK command")
        receipts.add(path)
    if not receipts or receipts != set(directory.glob("command-*.attempts/*/receipt.json")):
        raise ValueError("incomplete SDK command inventory")


def robot_commands(directory, item, *, window=None):
    name = item.get("name", "workspace")
    role = name.split("-")[0]
    expected = 4 if name == "workspace" else 5 if role == "uart_only" else 7
    if len(item.get("commands", [])) != expected:
        raise ValueError("wrong command count " + name)
    root = directory / name
    for index, command in enumerate(item["commands"]):
        path = directory / command["receipt"]
        if (path.parents[1] != root / f"command-{index:02}.attempts" or path.name != "receipt.json" or
                command["exit_code"] != 0 or digest(path) != command["sha256"]):
            raise ValueError("wrong robot command " + name)
        command_receipt(path, "external-robot", window=window)
    if name != "workspace":
        nested, = (root / "developer-commands").rglob("receipt.json")
        argv = command_receipt(nested, "development", window=window)
        if (argv[1:2] != ["--build"] or argv[-2:] != ["--target", role] or
                item != load_json(root / "result.json")):
            raise ValueError("wrong robot build " + name)


def sdk_product(path, record):
    """Bind a relocated file to the recorded consumer directory and content."""
    build = next(p for p in path.parents if p.name.endswith(" build"))
    suffix = path.relative_to(build.parent).parts
    if (PureWindowsPath(record["path"]).parts[-len(suffix):] != suffix or
            record["sha256"] != digest(path) or record["size"] != path.stat().st_size):
        raise ValueError("wrong SDK product " + path.name)


def sdk_arm_outputs(product, artifacts):
    """Check worker references as well as the actual files in the image manifest."""
    resources = product.get("resources", product.get("resources.json"))
    if resources != artifacts["resources"]:
        raise ValueError("conflicting resource report")
    if "inputs" not in product:
        files = product.get("artifacts", product)
        if files.get("bin") != artifacts["binary"] or files.get("map") != artifacts["map"]:
            raise ValueError("conflicting firmware outputs")


def check_service_retention(spec, configuration, record):
    from tools.maintenance.consumer_profiles import service_requires_retention

    controllers = configuration.get("controllers")
    if (not isinstance(controllers, list) or
            service_requires_retention(spec, controllers) is not (record is not None)):
        raise ValueError("wrong provider retention obligation " + spec.name)


def sdk_products(directory, report, rows):
    from tools.maintenance.consumer_profiles import consumer_plan
    from tools.measurement.artifacts import read_manifest

    plan = consumer_plan(report["profile"]["packages"], host_support=True)
    for row, consumer, (kind, spec) in zip(rows, report["consumers"], plan, strict=True):
        build = directory / (row["name"] + " build")
        resolved = build / "nexus/generated/resolved.json"
        configuration = load_json(resolved)
        database = build / "compile_commands.json"
        regular_file(database)
        field = {"base": "base_image", "services": "service_image",
                 "selected": "selected_image", "at24c02": "eeprom_image"}[kind]
        image = consumer.get(field)
        if not image or {k for k in consumer if k.endswith("_image")} != {field}:
            raise ValueError("missing or conflicting SDK evidence " + row["name"])
        if kind == "services":
            check_service_retention(spec, configuration, image["retention"])
        inputs = image.get("inputs", image)
        sdk_product(resolved, inputs["resolved"])
        if "compile_commands" in inputs or kind == "base":
            sdk_product(database, inputs["compile_commands"])
        if kind in {"base", "at24c02"}:
            if set(image.get("images", {})) != {"c", "cpp"}:
                raise ValueError("missing SDK language " + row["name"])
            products = [image["images"][lang] for lang in ("c", "cpp")]
        else:
            products = [image]
        observed = set()
        for index, product in enumerate(products):
            files = product.get("artifacts", product.get("inputs", product))
            elf = build / "bin" / PureWindowsPath(files["elf"]["path"]).name
            if kind == "base":
                suffix = "" if row["scope"] == "native_executed" else ".elf"
                if elf.name != ("installed_c", "installed_cpp")[index] + suffix:
                    raise ValueError("wrong SDK base language " + elf.name)
            sdk_product(elf, files["elf"])
            retention = product.get("retention")
            if retention:
                sdk_product(build / PureWindowsPath(retention["path"]).name, retention)
            if elf in observed:
                raise ValueError("repeated SDK product")
            observed.add(elf)
            if row["scope"] == "native_executed":
                continue
            manifest = read_manifest(elf.with_suffix(".manifest.json"))
            if (manifest["configuration_sha256"] != configuration["configuration_sha256"] or
                    manifest["image_sha256"] != configuration["image_sha256"]):
                raise ValueError("different SDK configuration")
            sdk_product(resolved, manifest["resolved"])
            sdk_arm_outputs(product, manifest["artifacts"])
            for key, suffix in (("elf", ".elf"), ("binary", ".bin"), ("map", ".map"),
                                ("resources", ".resources.json")):
                sdk_product(elf.with_suffix(suffix), manifest["artifacts"][key])


def check_sdk(directory, source, report, *, window=None):
    if (report.get("source_revision") != source["head"] or
            report.get("source_tree") != source.get("tree") or not report.get("consumers") or
            report.get("scope") != "full-consumers"):
        raise ValueError("wrong or incomplete SDK identity")
    from tools.maintenance.consumer_profiles import consumer_rows

    manifest = directory / "source-sdk-manifest.json"
    if digest(manifest) != report["manifest"]["sha256"]:
        raise ValueError("SDK manifest mismatch")
    sdk = load_json(manifest, max_bytes=64 << 20)
    if (sdk.get("source_revision") != source["head"] or sdk.get("source_tree") != source["tree"] or
            sdk.get("publishable") is not True or sdk.get("source_dirty") is not False):
        raise ValueError("wrong SDK source or publication status")
    sha256_value(sdk["snapshot_sha256"])
    sdk_products(directory, report, consumer_rows(report, sdk))
    sdk_commands(directory, report, window=window)
    archive = report["archive"]
    if digest(directory / Path(archive["path"]).name) != archive["sha256"]:
        raise ValueError("SDK archive mismatch")
    return archive, sdk["snapshot_sha256"]


def check_robot(directory, source, report, package, wheel, *, window=None):
    from scripts.ci.robot_consumer import MODELS, node_names, verify_evidence

    if (not package or report.get("scope") != "external-robot" or
            report.get("physical_status") != "not_executed" or
            report.get("source_revision") != source["head"] or
            report.get("source_tree") != source.get("tree") or
            report.get("snapshot_sha256") != package[1] or
            any(report["sdk"][k] != package[0][k] for k in ("size", "sha256")) or
            [item["name"] for item in report["nodes"]] != node_names()):
        raise ValueError("wrong robot SDK or node inventory")
    verify_evidence(directory, report, wheel)
    robot_commands(directory, report, window=window)
    for item in report["nodes"]:
        robot_commands(directory, item, window=window)
        board = item["name"].split("-")[-1]
        if (item.get("part") != MODELS[board] or item.get("status") != "passed" or
                item.get("physical_status") != "not_executed" or
                item.get("runtime_executed") != (board == "native")):
            raise ValueError("incomplete node " + item["name"])


def check_hosted(root, source, path, report):
    """Bind the hosted worker to this revision, input assembly and actual images."""
    from scripts.ci.esp_budget import check_budget, hosted_policy, summarize
    from scripts.ci.esp_hosted import ARTIFACTS, expected_owners
    from tools.evidence.identity import canonical_digest
    build = path.parent
    target = build.parent.name
    assembly = root / "boards/espressif" / target / (build.name + ".toml")
    lock = load_json(root / "dependencies/esp-idf.lock.json")
    provenance = report.get("provenance")
    if (not isinstance(provenance, dict) or provenance.get("dirty") is not False
            or provenance.get("commit") != source["checkout"] or provenance.get("tree") != source["tree"]
            or provenance.get("root") != str(root)):
        raise ValueError("unbound hosted source checkout")
    memory = report.get("memory")
    if (report.get("target") != target or report.get("source") != source["checkout"]
            or report.get("source_tree") != source["tree"] or report.get("dirty") is not False
            or report.get("sdk_commit") != lock["commit"]
            or report.get("physical_qualification") != "not_executed"
            or not isinstance(memory, dict) or not memory
            or any(type(n) is not int or n <= 0 for n in memory.values())):
        raise ValueError("incorrect IDF build identity or memory report")
    psram = (target, build.name) == ("esp32s3", "psram")
    for name in ("boot", "app"):
        product = report.get(name)
        if (not isinstance(product, dict) or type(product.get("units")) is not int
                or product["units"] < 1 or product.get("owners") != expected_owners(name == "boot", psram)
                or sha256_value(product.get("compiler")) != report["boot"]["compiler"]):
            raise ValueError("incomplete or inconsistent IDF owner proof")
    artifacts = report.get("artifacts")
    if not isinstance(artifacts, dict) or set(artifacts) != set(ARTIFACTS):
        raise ValueError("incomplete hosted evidence")
    for name, item in artifacts.items():
        member = regular_file(build / name)
        if item != {"bytes": member.stat().st_size, "sha256": digest(member)}:
            raise ValueError("IDF artifact changed: " + name)
    resolved = load_json(build / "esp-idf/nexus/bindings/resolved.json")
    if (resolved["target"] != target or resolved["assembly_sha256"] != digest(assembly)
            or resolved["board_sha256"] != digest(assembly.with_name("board.json"))
            or resolved["soc_sha256"] != digest(root / "soc/espressif/facts" / (target + ".json"))
            or resolved["sdkconfig_sha256"] != artifacts["config/sdkconfig.json"]["sha256"]):
        raise ValueError("stale IDF assembly or SDK configuration")
    budget = build / "memory.json"
    if not report.get("budget_sha256") or report["budget_sha256"] != digest(budget):
        raise ValueError("unbound hosted budget")
    receipt = load_json(budget)
    label, policy = hosted_policy(root, assembly)
    if (receipt.get("units") != "bytes" or receipt.get("budgets_checked") != [label]
            or receipt.get("assembly_sha256") != resolved["assembly_sha256"]
            or canonical_digest(receipt.get("ceilings")) != canonical_digest(policy["ceilings"])
            or not isinstance(receipt.get("records"), dict) or set(receipt["records"]) != {label}):
        raise ValueError("wrong hosted budget or workload")
    # Reconstruct the charge from the independent ELF layout and actual BIN.
    sizes = summarize(memory, artifacts["hosted_check.bin"]["bytes"])
    expected = dict(profile="full", target=target, tool=report["app"]["compiler"],
                    config=resolved["sdkconfig_sha256"], idf=lock["tag"],
                    cores=load_json(build / "config/sdkconfig.json")["FREERTOS_NUMBER_OF_CORES"],
                    files={name: item["sha256"] for name, item in artifacts.items()
                           if name.startswith("hosted_check.")},
                    sections=memory, sizes=sizes, physical_qualification="not_executed")
    observed = receipt["records"][label]
    if (not isinstance(observed, dict) or not sizes["iram"] or not sizes["internal_static"]
            or canonical_digest({k: observed.get(k) for k in expected}) != canonical_digest(expected)):
        raise ValueError("hosted memory evidence does not match the application")
    check_budget(label, expected, policy)
    tools = build.parents[1] / "tools-esp-idf.json"
    if not report.get("tool_report_sha256") or report["tool_report_sha256"] != digest(tools):
        raise ValueError("unbound hosted tool report")
    check_suite(tools.name, load_json(tools))
