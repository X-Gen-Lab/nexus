#!/usr/bin/env python3
"""Apply reviewed MPU port patches after checking exact upstream identities.

All firmware behavior is authored in explicit C/ASM diffs. Host Python selects
reviewed inputs, validates identities and publishes the derived build sources.
"""
import argparse
import hashlib
import importlib.util
from pathlib import Path

SPEC = importlib.util.spec_from_file_location(
    "nexus_reviewed_patch", Path(__file__).resolve().parents[2] / "reviewed_patch.py")
PATCH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PATCH)
PATCH_ROOT = Path(__file__).with_name("patches")

HASHES = {
    "ARM_CM3_MPU": "0e2ee7360ff19d01d015f6e06741036504e90a94d92a0efbd3c32b2e2f5222df",
    "ARM_CM4_MPU": "cd5ff09c117bd461c683936792c4fd8cfb2f3d304bd71fd2cad65e3f7ca6c209",
}
ORIGINAL = "portMPU_REGION_ATTRIBUTE_REG = ( portMPU_REGION_READ_WRITE | portMPU_REGION_EXECUTE_NEVER ) |"

PORT_V8_HASH = "0b417d63963e6a629123d46188e12953d0206e8801c551adaa37fe733a0070cc"
HASHES.update({name: PORT_V8_HASH for name in (
    "ARM_CM23_NTZ/non_secure", "ARM_CM33_NTZ/non_secure",
    "ARM_CM55_NTZ/non_secure", "ARM_CM85_NTZ/non_secure")})
ASSEMBLY_HASHES = {
    "ARM_CM23_NTZ/non_secure": "e1e3bd143b46c3aaa11466aa9e410a677ef5f01c1f2e6eb39e9e220838c7c83c",
    **{name: "c47fb9f364128fa56c37ee4e1a47266b581b2cae9f2daa4a472482c76d3e6338" for name in (
        "ARM_CM33_NTZ/non_secure", "ARM_CM55_NTZ/non_secure", "ARM_CM85_NTZ/non_secure")},
}


VENEER_HASHES = {
    "ARM_CM3_MPU": "9621f9ebafa7ae924816a2ab5e2e6db39ed5d716facb9ac41ecc1b4be311e139",
    "ARM_CM4_MPU": "9621f9ebafa7ae924816a2ab5e2e6db39ed5d716facb9ac41ecc1b4be311e139",
    "ARM_CM23_NTZ/non_secure": "e43399d18508627001cc4ccde52477c69a6896f02899503bb25672fd15df1e64",
    "ARM_CM33_NTZ/non_secure": "6d2ef0092c7c7dda12fa0678b48a2fd7f2fb2c868dee1541380052b491cbb40b",
    "ARM_CM55_NTZ/non_secure": "6d2ef0092c7c7dda12fa0678b48a2fd7f2fb2c868dee1541380052b491cbb40b",
    "ARM_CM85_NTZ/non_secure": "6d2ef0092c7c7dda12fa0678b48a2fd7f2fb2c868dee1541380052b491cbb40b",
}


NUMBERS_HASH = "6210156a842b8f0443de86b0077c02ff776c766b74d8a5d215301caaf20b1256"


def port_name(source: Path) -> str:
    """Identify only the exact maintained upstream port location."""
    name = source.parent.name
    return source.parent.parent.name + "/non_secure" if name == "non_secure" else name


def checked_text(source: Path, hashes: dict) -> str:
    """Reject unknown upstream bytes before touching any output."""
    content = source.read_bytes()
    if hashlib.sha256(content).hexdigest() != hashes.get(port_name(source)):
        raise ValueError("unreviewed or changed pinned MPU source")
    return content.decode("utf-8")


def unique_replace(text: str, original: str, replacement: str) -> str:
    """Retain the model harness's exact ISA-boundary substitution helper."""
    if text.count(original) != 1:
        raise ValueError("reviewed MPU transformation site changed or duplicated")
    return text.replace(original, replacement)


def publish(output: Path, text: str) -> None:
    """Only complete, validated transformations reach the build output."""
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(output.name + ".tmp")
    temporary.write_text(text, encoding="utf-8", newline="\n")
    temporary.replace(output)


def prepare(source: Path, output: Path) -> None:
    """Keep exact grants and the real port's single-use bootstrap lease."""
    text = checked_text(source, HASHES)
    name = port_name(source)
    patch = (name.lower() + "-port.patch" if name in
             {"ARM_CM3_MPU", "ARM_CM4_MPU"} else "v8-port.patch")
    publish(output, PATCH.apply_reviewed_patch(text, PATCH_ROOT / patch))


def prepare_assembly(source: Path, output: Path) -> None:
    """Preserve context assembly and attach special-SVC LR/origin explicitly."""
    text = checked_text(source, ASSEMBLY_HASHES)
    patch = ("v8-baseline-assembly.patch" if port_name(source) ==
             "ARM_CM23_NTZ/non_secure" else "v8-mainline-assembly.patch")
    publish(output, PATCH.apply_reviewed_patch(text, PATCH_ROOT / patch))


def prepare_numbers(source: Path, output: Path) -> None:
    """Keep exactly the seventy pinned syscall numbers."""
    content = source.read_bytes()
    if hashlib.sha256(content).hexdigest() != NUMBERS_HASH:
        raise ValueError("unreviewed or changed pinned syscall numbers")
    text = content.decode("utf-8")
    publish(output, text)


def prepare_veneers(source: Path, output: Path) -> None:
    """Retain the two pinned SVC bodies with no unreviewed service exports."""
    text = checked_text(source, VENEER_HASHES)
    name = port_name(source)
    profile = ("v7" if name in {"ARM_CM3_MPU", "ARM_CM4_MPU"} else
               "v8-baseline" if name == "ARM_CM23_NTZ/non_secure" else
               "v8-mainline")
    text = PATCH.apply_reviewed_patch(text, PATCH_ROOT / (profile + "-veneers.patch"))
    publish(output, text)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--veneers", action="store_true")
    modes.add_argument("--assembly", action="store_true")
    modes.add_argument("--numbers", action="store_true")
    arguments = parser.parse_args()
    try:
        (prepare_numbers if arguments.numbers else
         prepare_veneers if arguments.veneers else
         prepare_assembly if arguments.assembly else prepare)(
            arguments.source, arguments.output)
    except ValueError as error:
        parser.error(str(error))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
