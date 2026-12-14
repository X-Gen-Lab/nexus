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


def check_arm(relative, report):
    kind = Path(relative).parent.name
    field = "kind" if kind == "os-threadx" else "scope"
    if (report.get(field) != ARM_SCOPES[kind] or not report.get("commands") or
            report.get("physical_status") != "not_executed"):
        raise ValueError("missing or mismatched ARM report " + relative)


def check_suite(relative, report):
    suite = ("documentation" if relative == "quality/docs-tests.json"
             else Path(relative).stem.removeprefix("tools-"))
    executed = report.get("executed")
    if (report.get("suite") != suite or report.get("scope") != "full-tool-domain" or
            type(executed) is not int or executed <= 0 or report.get("discovered") != executed or
            any(report.get(key) != 0 for key in ("skipped", "errors", "failures", "unexpected_successes"))):
        raise ValueError("incomplete tool suite " + relative)


def check_documentation(source, report):
    identity = report.get("source", {})
    if (report.get("mode") != "verify" or report.get("scope") != "all" or
            sorted(report.get("languages", [])) != ["en", "zh_CN"] or
            identity.get("commit") != source["checkout"] or identity.get("tree") != source.get("tree")
            or identity.get("dirty") is not False or not report.get("command_receipts")):
        raise ValueError("incomplete documentation or wrong checkout")


def check_native(directory, preset, report):
    ctest = report.get("ctest", {})
    suites = report.get("suites", [])
    for suite in [ctest, *suites]:
        cases = suite.get("cases", [])
        if (not cases or type(suite.get("passed")) is not int or
                suite.get("tests") != suite["passed"] or len(cases) != suite["passed"] or
                any(suite.get(k) != 0 for k in ("skipped", "failures", "errors")) or
                any(case.get("status") != "passed" or not case.get("name") for case in cases) or
                len({(c.get("classname"), c["name"]) for c in cases}) != len(cases)):
            raise ValueError("incomplete Native case list " + preset)
    registration = load_json(directory.parent / "google-contracts.json")
    binaries = [Path(name).name for name in registration["executables"]]
    plan = load_json(directory / "ctest-plan.txt", max_bytes=64 << 20)
    tests = [row["name"] for row in plan["tests"]]
    if (report.get("preset") != preset or type(report.get("passed")) is not int or
            not suites or report["passed"] != sum(s["passed"] for s in suites) or
            registration["schema"] != 1 or len(set(binaries)) != len(binaries) or
            sorted(binaries) != sorted(s["binary"] for s in suites) or
            len(set(tests)) != len(tests) or sorted(tests) != sorted(c["name"] for c in ctest["cases"])):
        raise ValueError("Native discovery and execution differ " + preset)
    from scripts.ci.native_contracts import discovered_cases

    for index, (binary, suite) in enumerate(zip(binaries, suites, strict=True)):
        discovery = directory / f"discovery-{index}.txt"
        expected = discovered_cases(regular_file(discovery).read_text(encoding="utf-8"))
        if suite["binary"] != binary or {(c["classname"], c["name"]) for c in suite["cases"]} != expected:
            raise ValueError("Native discovery mismatch " + binary)
    return sha256_value(report.get("build_schedule_sha256"))


def command_receipt(path, stage):
    record = load_json(path)
    if (record.get("stage") != stage or record.get("outcome") != "completed" or
            record.get("withdrawal_complete") is not True or record.get("withdrawal_stable") is not True or
            record.get("withdrawn_processes") != [] or record.get("exit_code") != 0 or
            record.get("child_returncode") != 0 or not record.get("command")):
        raise ValueError("unfinished command " + path.name)
    for name in ("stdout", "stderr"):
        output = regular_file(path.with_name(name + ".txt"), nonempty=False)
        with output.open("rb") as stream:
            if (record[name]["bytes"] != output.stat().st_size or
                    record[name]["sha256"] != stream_digest(stream)):
                raise ValueError("wrong transcript " + name)
    return record["command"]


def sdk_commands(directory, report):
    receipts = set()
    for command in report["commands"]:
        path = directory / command["receipt"]
        if (path in receipts or path.parents[2] != directory or path.name != "receipt.json" or
                path.parents[1].name != Path(command["log"]).stem + ".attempts" or
                command_receipt(path, "source-sdk-consumer") != command["argv"]):
            raise ValueError("missing, repeated or mismatched SDK command")
        receipts.add(path)
    if not receipts or receipts != set(directory.glob("command-*.attempts/*/receipt.json")):
        raise ValueError("incomplete SDK command inventory")


def robot_commands(directory, item):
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
        command_receipt(path, "external-robot")
    if name != "workspace":
        nested, = (root / "developer-commands").rglob("receipt.json")
        argv = command_receipt(nested, "development")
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
        image = consumer.get("service_image") or consumer.get("selected_image") or consumer.get("eeprom_image")
        if kind == "services" and spec.arm:
            check_service_retention(spec, configuration, image["retention"])
        if image:
            inputs = image.get("inputs", image)
            sdk_product(resolved, inputs["resolved"])
            if "compile_commands" in inputs:
                sdk_product(database, inputs["compile_commands"])
            products = list(image["images"].values()) if "images" in image else [image]
        else:
            products = [None, None]  # The base reference always builds both C and C++.
        observed = set()
        for index, product in enumerate(products):
            if product:
                files = product.get("artifacts", product.get("inputs", product))
                elf = build / "bin" / PureWindowsPath(files["elf"]["path"]).name
                sdk_product(elf, files["elf"])
                retention = product.get("retention")
                if retention:
                    sdk_product(build / PureWindowsPath(retention["path"]).name, retention)
            else:
                suffix = "" if row["scope"] == "native_executed" else ".elf"
                elf = build / "bin" / (("installed_c", "installed_cpp")[index] + suffix)
                regular_file(elf)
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
            if product:
                sdk_arm_outputs(product, manifest["artifacts"])
            for key, suffix in (("elf", ".elf"), ("binary", ".bin"), ("map", ".map"),
                                ("resources", ".resources.json")):
                sdk_product(elf.with_suffix(suffix), manifest["artifacts"][key])


def check_sdk(directory, source, report):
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
    sdk_commands(directory, report)
    archive = report["archive"]
    if digest(directory / Path(archive["path"]).name) != archive["sha256"]:
        raise ValueError("SDK archive mismatch")
    return archive, sdk["snapshot_sha256"]


def check_robot(directory, source, report, package, wheel):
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
    robot_commands(directory, report)
    for item in report["nodes"]:
        robot_commands(directory, item)
        board = item["name"].split("-")[-1]
        if (item.get("part") != MODELS[board] or item.get("status") != "passed" or
                item.get("physical_status") != "not_executed" or
                item.get("runtime_executed") != (board == "native")):
            raise ValueError("incomplete node " + item["name"])


def check_hosted(root, source, path, report):
    """Bind the hosted worker to this revision, input assembly and actual images."""
    from scripts.ci.esp_hosted import ARTIFACTS, expected_owners
    build = path.parent
    target = build.parent.name
    assembly = root / "boards/espressif" / target / (build.name + ".toml")
    pin = load_json(root / "dependencies/esp-idf.lock.json")["commit"]
    provenance = report.get("provenance")
    if (not isinstance(provenance, dict) or provenance.get("dirty") is not False
            or provenance.get("commit") != source["checkout"] or provenance.get("tree") != source["tree"]
            or provenance.get("root") != str(root)):
        raise ValueError("unbound hosted source checkout")
    memory = report.get("memory")
    if (report.get("target") != target or report.get("source") != source["checkout"]
            or report.get("source_tree") != source["tree"] or report.get("dirty") is not False
            or report.get("sdk_commit") != pin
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
