"""Bind resolved ABI policy to the actual enabled compilers and object probes."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shlex
import shutil
import sys
import tempfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.evidence.common import EvidenceError, atomic_json, file_identity, load_json, run_adapter

ROOT = Path(__file__).resolve().parents[2]
ABI = re.compile(r"-m(?:cpu|arch|fpu|float-abi|abi)=.*|"
                 r"-m(?:thumb|arm|cmse|no-cmse)|-f(?:no-)?short-enums")


def verify_abi_options(argv, expected):
    """A second, competing CPU setting is invalid even when ld accepts it."""
    if sorted(x for x in argv if ABI.fullmatch(x)) != sorted(expected):
        raise EvidenceError("Actual object has competing or missing CPU ABI options")


def query(*command):
    return run_adapter(list(command), 30).decode().strip()


def probe_source(cpu, language, abi):
    arm = cpu["arch"] != "native"
    source = (
        f'#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_{abi["byte_order"]}__\n'
        '#error Incompatible object byte order\n#endif\n')
    if arm:
        hard = int(cpu["float_abi"] == "hard")
        source += (
            f'#if !defined({cpu["arch_macro"]}) || !defined(__thumb__)\n'
            '#error Incompatible ARM instruction set\n#endif\n'
            f'#if defined(__ARM_PCS_VFP) != {hard}\n'
            '#error Incompatible floating-point calling convention\n#endif\n')
    if language == "ASM":
        return source + ".text\n"
    width = "1" if arm else "sizeof(int)"
    return source + (
        f'typedef char nx_pointer_size[sizeof(void *) == {abi["pointer_bytes"]} ? 1 : -1];\n'
        'enum nx_abi_probe { NX_ABI_MIN, NX_ABI_MAX };\n'
        f'typedef char nx_enum_width[sizeof(enum nx_abi_probe) == {width} ? 1 : -1];\n')


def attributes(readelf, objects):
    """Read the object attributes in one invocation. LTO objects may omit tags."""
    output = run_adapter([readelf, "-A", *objects], 30, output_limit=8 << 20).decode()
    # Windows readelf emits CRLF. Preserve all whitespace within attribute values.
    records = re.split(r"^File: .*\n", output.replace("\r\n", "\n"), flags=re.MULTILINE)
    if len(objects) > 1:
        records = records[1:]
    if len(records) != len(objects):
        raise EvidenceError("Incomplete ARM object attribute output")
    return [dict(re.findall(r"^  (Tag_\w+): (.+)$", record, re.MULTILINE))
            for record in records]


def compile_probe(cpu, output, language, compiler, family, flags, tools, abi):
    suffix = {"C": "c", "CXX": "cpp", "ASM": "S"}[language]
    artifact = output.parent / (language + ".probe")
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        source = Path(directory) / ("abi." + suffix)
        obj = source.with_suffix(".o")
        source.write_text(probe_source(cpu, language, abi), encoding="ascii")
        args = [compiler, *shlex.split(flags), *cpu["compile_options"]]
        if family == "MSVC":
            query(*args, "/nologo", "/c", str(source), "/Fo" + str(obj))
        else:
            # Debug paths must not let a temporary probe directory change
            # the profile on an otherwise identical reconfiguration.
            query(*args, "-g0", "-c", str(source), "-o", str(obj))
        os.replace(obj, artifact)
    result = {"family": family, "compiler": file_identity(Path(compiler).resolve()),
              "argv": args, "object": file_identity(artifact)}
    if family != "MSVC":
        result.update(version=query(compiler, "--version").splitlines()[0],
                      target=query(compiler, "-dumpmachine"))
    if cpu["arch"] != "native":
        attrs, = attributes(tools["READELF"]["path"], [str(artifact)])
        if not attrs.get("Tag_CPU_arch"):
            raise EvidenceError("Missing ARM architecture attributes")
        if language != "ASM":
            hard = attrs.get("Tag_ABI_VFP_args") == "VFP registers"
            if (attrs.get("Tag_ABI_enum_size") != "small" or
                    hard != (cpu["float_abi"] == "hard")):
                raise EvidenceError("Object enum or floating-point ABI differs")
        result["attributes"] = attrs
    return result


def inspect_toolchain(cpu, languages, tools, backend):
    """Record installed bytes separately from the expected distribution lock."""
    result = {"tools": tools, "runtime": {}, "lock": file_identity(
        ROOT / "dependencies/toolchains.lock.json")}
    driver = languages["C"]
    if driver["family"] == "MSVC":
        return result
    args = [driver["argv"][0], *cpu["compile_options"]]
    arm = cpu["arch"] != "native"
    if arm and {item["target"] for item in languages.values()} != {"arm-none-eabi"}:
        raise EvidenceError("Incompatible enabled ARM driver targets")
    if driver["family"] == "GNU":
        result["sysroot"] = query(*args, "-print-sysroot")
        result["multilib"] = query(*args, "-print-multi-directory")
        programs = ["as", "ld", "cc1", "collect2", "lto-wrapper", "liblto_plugin.so"]
        if "CXX" in languages:
            programs.append("cc1plus")
        for program in programs:
            driver = languages["CXX"]["argv"][0] if program == "cc1plus" else args[0]
            path = query(driver, *args[1:], "-print-prog-name=" + program)
            resolved = shutil.which(path) or path
            if Path(resolved).is_file():
                tools[program] = file_identity(Path(resolved).resolve())
    if arm:
        for name in ("libgcc.a", "libc_nano.a", "libnosys.a", "nano.specs", "nosys.specs"):
            path = Path(query(*args, "-print-file-name=" + name))
            if not path.is_absolute():
                if backend == "application-runtime":
                    continue
                raise EvidenceError(f"Missing selected runtime input {name}")
            result["runtime"][name] = file_identity(path.resolve())
    return result


def ownership(backend, cpu):
    if backend == "application-runtime":
        return dict.fromkeys(("startup", "vectors", "clock", "provider", "layout",
                              "link", "postprocess"), "application")
    if cpu["arch"] == "native":
        return {"startup": "host", "layout": "host", "provider": "test-model"}
    return {"startup": "provider", "vectors": "provider", "clock": "provider",
            "provider": "nexus", "layout": "resolved", "link": "nexus", "postprocess": "nexus"}


def record(args):
    resolved = load_json(args.resolved, max_bytes=64 << 20)
    cpu = resolved["cpu_profile"]
    owner = args.tree / ".nexus-build-owner.json"
    tools = {key.removeprefix("CMAKE_"): file_identity(Path(path).resolve())
             for key, path in args.tool}
    drivers = {name: str(Path(path).resolve()) for name, path, _ in args.language}
    selection = {"source_root": str(ROOT), "assembly": str(args.assembly.resolve()),
                 "backend": args.backend,
                 "compilers": drivers, "toolchain": tools.get("TOOLCHAIN_FILE", {}).get("path")}
    # C-only consumers need not provision a C++ driver. Later enabling CXX
    # can add a checked language, but never replace a previously seen driver.
    previous = load_json(owner) if owner.exists() else {}
    known = previous.get("compilers", {})
    bound = {**selection, "compilers": {**known, **drivers}}
    if previous and {**bound, "compilers": known} != previous:
        raise EvidenceError("Use a separate build tree for another assembly or toolchain")
    if any(drivers[key] != known[key] for key in drivers.keys() & known.keys()):
        raise EvidenceError("Use a separate build tree for another compiler")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    abi = {"pointer_bytes": args.pointer_bytes, "byte_order": args.byte_order}
    if cpu["arch"] != "native" and abi != {"pointer_bytes": 4, "byte_order": "LITTLE_ENDIAN"}:
        raise EvidenceError("The Cortex-M build requires little-endian 32-bit pointers")
    languages = {}
    for (name, compiler, family), flags in zip(args.language, args.flags, strict=True):
        try:
            languages[name] = compile_probe(cpu, args.output, name, compiler, family,
                                            flags, tools, abi)
        except (OSError, ValueError, KeyError) as error:
            raise EvidenceError(f"ABI probe failed for {name}: {error}") from error
    toolchain = inspect_toolchain(cpu, languages, tools, args.backend)
    profile = {"schema_version": 1, "kind": "build_profile", **selection,
               "cpu": cpu, "languages": languages, "toolchain": toolchain,
               "abi": abi, "ownership": ownership(args.backend, cpu),
               "owned_diagnostics": args.diagnostics, "lto": args.lto,
               "optimization": resolved["optimization"], "sanitizer": args.sanitizer}
    if previous != bound:
        atomic_json(owner, bound)
    if not args.output.exists() or load_json(args.output) != profile:
        atomic_json(args.output, profile)
    inputs = [*tools.values(), toolchain["lock"], *toolchain["runtime"].values(),
              *(language["compiler"] for language in languages.values())]
    print(";".join(sorted({item["path"] for item in inputs})))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--backend", choices=("nexus-platform", "application-runtime"), required=True)
    for name in ("tree", "assembly", "resolved", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--language", action="append", nargs=3, required=True)
    parser.add_argument("--flags", action="append", required=True)
    parser.add_argument("--tool", action="append", nargs=2, required=True)
    parser.add_argument("--sanitizer", default="none")
    parser.add_argument("--diagnostics", required=True)
    parser.add_argument("--lto", action="store_true")
    parser.add_argument("--pointer-bytes", type=int, required=True)
    parser.add_argument("--byte-order", choices=("LITTLE_ENDIAN", "BIG_ENDIAN"), required=True)
    try:
        record(parser.parse_args(argv))
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, str(error) + "\n")


if __name__ == "__main__":
    main()
