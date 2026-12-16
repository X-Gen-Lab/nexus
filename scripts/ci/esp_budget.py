"""Measure linked ESP-IDF profiles without borrowing an earlier success report."""
import argparse
import hashlib
from pathlib import Path
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.evidence.common import atomic_json, digest, fields, load_json, sha256_value


def summarize(sections, image_bytes):
    """Return projections in bytes. Linker dummy ranges are address aliases."""
    def size(*names):
        return sum(sections.get(name, 0) for name in names)

    data = size(".dram0.data", ".dram0.sdata")
    bss = size(".dram0.bss", ".dram0.sbss")
    noinit = size(".noinit", ".dram0.noinit")
    return dict(flash_image=image_bytes, data=data, bss=bss, noinit=noinit,
                internal_static=data + bss + noinit,
                external_static=size(".ext_ram.bss", ".ext_ram.data", ".ext_ram.noinit",
                                     ".ext_ram_noinit"),
                iram=size(".iram0.vectors", ".iram0.text", ".iram0.text_end",
                          ".iram0.data", ".iram0.bss"),
                rodata=size(".flash.rodata"), flash_text=size(".flash.text"))


def compare(before, after):
    """Subtract like-for-like runs only; changing sdkconfig is a different workload."""
    if before["config"] != after["config"]:
        raise ValueError("Unmatched config")
    return _difference(before, after)


def _difference(before, after):
    for key in ("target", "tool", "idf"):
        if before[key] != after[key]:
            raise ValueError("Unmatched " + key)
    if before["sizes"].keys() != after["sizes"].keys():
        raise ValueError("Incompatible memory dimensions")
    return {key: value - before["sizes"][key] for key, value in after["sizes"].items()}


def selection_delta(before, after, left, right):
    """Report whole-project growth including the changed Kconfig closure."""
    return dict(delta=_difference(before, after),
                changed=sorted(k for k in left.keys() & right.keys() if left[k] != right[k]),
                removed=sorted(left.keys() - right.keys()), new=sorted(right.keys() - left.keys()))


def check_limits(values, limits):
    if not limits:
        raise ValueError("Missing limits")
    for key, ceiling in limits.items():
        if (key not in values or type(ceiling) is not int or ceiling < 0
                or type(values[key]) is not int or not 0 <= values[key] <= ceiling):
            raise ValueError(f"Rejected {key}: {values.get(key)} with ceiling {ceiling}")


def check_budget(label, observed, row):
    for field in ("profile", "target", "cores", "idf", "tool", "config"):
        if type(observed[field]) is not type(row[field]) or observed[field] != row[field]:
            raise ValueError(f"{label}: budget is for a different {field}")
    check_limits(observed["sizes"], row["ceilings"])


def hosted_policy(root, assembly):
    """IDF configurations may be shared across distinct board workloads."""
    target = assembly.parent.name
    label = target if assembly.stem == "example" else f"{target}-{assembly.stem}"
    policies = load_json(root / "tests/integration/esp_budget" / (label + ".json"))
    fields(policies, {label})
    policy = policies[label]
    fields(policy, {"profile", "target", "cores", "idf", "tool", "config", "ceilings"})
    fields(policy["ceilings"], {"flash_image", "iram", "internal_static", "external_static"})
    sha256_value(policy["tool"])
    sha256_value(policy["config"])
    if (policy["target"] != target or policy["profile"] != "full"
            or type(policy["cores"]) is not int or policy["cores"] < 1):
        raise ValueError(f"{label}: wrong hosted budget identity")
    return label, policy


def hosted_budget(root, assembly, image):
    label, policy = hosted_policy(root, assembly)
    observed = measure("full", image)
    check_budget(label, observed, policy)
    return dict(units="bytes", records={label: observed}, budgets_checked=[label],
                ceilings=policy["ceilings"], assembly_sha256=digest(assembly))


PROFILES = {
    "baseline": (),
    "hosted_idle": (),
    "scalar": ("nx_crc_update", "nx_crc_finish"),
    "os": ("nx_notify_init", "nx_notify_destroy", "nx_os_now_us"),
    "gpio": ("nx_esp_gpio_init", "nx_gpio_port_read", "nx_esp_gpio_stop"),
    "assembly": ("nx_idf_attach", "nx_idf_detach", "nx_idf_snapshot"),
    "socket": ("nx_esp_socket_stream",),
    "full": ("nx_idf_attach", "nx_idf_detach", "nx_idf_task_start_pinned",
             "nx_task_join_until", "nx_esp_socket_stream", "nx_esp_adc_open"),
    "wireless": ("esp_wifi_connect", "ble_gatts_notify_custom", "nx_esp_socket_stream"),
}


def measure(profile, path):
    """Inspect one linked, unsigned IDF6 test fixture with its adjacent inputs."""
    from elftools.elf.elffile import ELFFile

    metadata = load_json(path.parent / "project_description.json")
    config = path.parent / "config/sdkconfig.json"
    options = load_json(config)
    image = path.with_suffix(".bin")
    binary = image.read_bytes()
    elf_hash = digest(path)
    if (metadata["app_elf"] != path.name or metadata["app_bin"] != image.name
            or metadata["target"] != options["IDF_TARGET"]
            or binary[176:208].hex() != elf_hash
            or binary[23] != 1 or hashlib.sha256(binary[:-32]).digest() != binary[-32:]):
        raise ValueError(f"{path}: mismatched image or metadata")
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        sections = {s.name: s.data_size for s in elf.iter_sections()
                    if s["sh_flags"] & 2 and s.data_size}
        names, objects = set(), {}
        for symbol in elf.get_section_by_name(".symtab").iter_symbols():
            if symbol["st_shndx"] == "SHN_UNDEF":
                continue
            names.add(symbol.name)
            if symbol["st_info"]["type"] == "STT_OBJECT" and symbol["st_size"]:
                objects.setdefault(symbol.name, []).append(symbol["st_size"])
    retained = sorted(name for name in names if name.startswith("nx_"))
    if not set(PROFILES[profile]) <= names or (not PROFILES[profile] and retained):
        raise ValueError(f"{path}: unexpected link retention for {profile}")
    if profile == "scalar" and any(not name.startswith("nx_crc") for name in retained):
        raise ValueError("Algorithm-only consumer retained a platform dependency")
    instances = {
        "full": ("peer", "peer_stack", "host", "gpio", "spi", "uart", "i2c",
                 "timer", "pwm", "exti", "watchdog"),
        "assembly": ("host", "gpio", "spi", "uart", "i2c", "timer", "pwm", "exti", "watchdog"),
        "os": ("event",), "gpio": ("pin",),
    }.get(profile, ())
    stacks = {name: options[name] for name in (
        "ESP_MAIN_TASK_STACK_SIZE", "BT_NIMBLE_HOST_TASK_STACK_SIZE",
        "FREERTOS_IDLE_TASK_STACKSIZE", "ESP_TIMER_TASK_STACK_SIZE") if name in options}
    if profile == "full":
        stacks["peer_stack"], = objects["peer_stack"]
    sizes = summarize(sections, len(binary))
    if not sizes["iram"] or not sizes["internal_static"]:
        raise ValueError("Unrecognized memory layout")
    return dict(profile=profile, target=metadata["target"], idf=metadata["git_revision"],
                tool=digest(Path(metadata["c_compiler"])), config=digest(config),
                cores=options["FREERTOS_NUMBER_OF_CORES"], sizes=sizes, sections=sections,
                files={f.name: digest(f) for f in (path, image, path.with_suffix(".map"))},
                stacks=stacks, instances={n: objects[n] for n in instances if n in objects},
                retained=retained, runtime_heap_peak=None, stack_high_water=None,
                physical_qualification="not_executed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", nargs=3, metavar=("LABEL", "PROFILE", "ELF"),
                        action="append", required=True)
    parser.add_argument("--compare", nargs=2, metavar=("BEFORE", "AFTER"),
                        action="append", default=[])
    parser.add_argument("--selection", nargs=2, metavar=("BEFORE", "AFTER"),
                        action="append", default=[])
    parser.add_argument("--limits", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    records, configs = {}, {}
    for label, profile, path in args.image:
        if label in records or profile not in PROFILES:
            parser.error("Repeated label or unknown profile")
        records[label] = measure(profile, Path(path))
        config = Path(path).parent / "config/sdkconfig.json"
        configs[label] = load_json(config)
        if digest(config) != records[label]["config"]:
            raise ValueError("Configuration changed during measurement")
    deltas = [{"before": before, "after": after,
               "delta": compare(records[before], records[after])}
              for before, after in args.compare]
    selections = [{"before": before, "after": after,
                   **selection_delta(records[before], records[after],
                                     configs[before], configs[after])}
                  for before, after in args.selection]
    limits = load_json(args.limits) if args.limits else {}
    if args.limits:
        if not limits:
            parser.error("No budgets")
        for label, row in limits.items():
            check_budget(label, records[label], row)
    atomic_json(args.output, {"units": "bytes", "records": records, "deltas": deltas,
                              "selection_deltas": selections, "budgets_checked": sorted(limits)})


if __name__ == "__main__":
    main()
