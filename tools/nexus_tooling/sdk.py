"""Admit a matching SDK engine, leaving all package checks to that engine."""
import hashlib
from importlib.resources import files
import json
from pathlib import Path
import subprocess
import sys


def select(prefix, *, expected_revision=None, allow_fixture=False):
    """Check wheel/SDK compatibility before loading any SDK Python module."""
    source = Path(prefix).absolute() / "share/nexus/src"
    if any(part.is_symlink() for part in (source, *source.parents)):
        raise ValueError("SDK prefix must not follow symlinks")
    source = source.resolve(strict=True)
    manifest_path = source / ".nexus-source-sdk.json"
    if not manifest_path.is_file() or manifest_path.is_symlink():
        raise ValueError("Missing installed Source SDK manifest")
    identity = json.loads(files(__package__).joinpath("sdk-inputs.json").read_bytes())
    manifest = json.loads(manifest_path.read_bytes())
    if (not isinstance(manifest, dict) or
            manifest.get("kind") != "nexus-installed-source-sdk" or
            type(manifest.get("schema")) is not int or
            manifest["schema"] != identity["source_sdk_manifest"]):
        raise ValueError("Unsupported Source SDK kind or schema")
    if expected_revision is not None and manifest.get("source_revision") != expected_revision:
        raise ValueError("Source SDK revision differs from the requested revision")
    if not allow_fixture and manifest.get("publishable") is not True:
        raise ValueError("Development SDK fixtures are not publishable")
    for name, expected in identity["files"].items():
        path = source / name
        if name in identity["optional"] and not path.exists():
            continue
        # Resolving a linked script changes the configuration engine's root.
        if (not path.is_file() or path.resolve() != path or
                hashlib.sha256(path.read_bytes()).hexdigest() != expected):
            raise ValueError("Source SDK differs from the installed tool: " + name)
    return source


def run(source, script, *arguments):
    return subprocess.run([sys.executable, "-I", "-B", source / script, *arguments]).returncode


def from_checkout(args):
    """Keep network admission on the explicit source preparation operation."""
    root = args.checkout.resolve(strict=True)
    if not (root / ".git").exists() or (root / ".nexus-source-sdk.json").exists():
        raise ValueError("Preparation and export require an explicit Nexus checkout")
    if args.action == "prepare":
        options = ["prepare", "--scope", "assembly", "--assembly", args.assembly]
        if args.report:
            options.extend(("--report", args.report))
        if args.allow_network:
            options.append("--allow-network")
        return run(root, "tools/dev/dependencies.py", *options)
    options = ["--source", root, "--output", args.output]
    if args.development_fixture:
        options.append("--development-fixture")
    if args.host_support:
        options.append("--host-support")
    if args.backend:
        options.extend(("--backend", args.backend))
    for name in ("component", "package"):
        for value in getattr(args, name):
            options.extend(("--" + name, value))
    return run(root, "cmake/package/package_source_sdk.py", *options)


def consume(source, args):
    """Verify before running any other SDK entry, including a no-op build."""
    verifier = source / "cmake/package/package_source_sdk.py"
    result = subprocess.run([sys.executable, "-I", "-B", verifier, "--verify", source],
                            stdout=subprocess.PIPE, text=True)
    if result.returncode:
        return result.returncode
    summary = json.loads(result.stdout)
    if args.expected_revision and summary["source_revision"] != args.expected_revision:
        raise ValueError("Verified SDK revision differs from the requested revision")
    if not args.allow_development_fixture and summary["publishable"] is not True:
        raise ValueError("Development SDK fixtures are not publishable")
    if args.action == "verify":
        sys.stdout.write(result.stdout)
        return 0
    if args.action == "artifact":
        if args.manifest:
            return run(source, "tools/measurement/artifacts.py", "--verify", args.manifest,
                       "--source-root", source)
        return run(source, "tools/measurement/resources.py", "--require-cpu", "--source", source,
                   "--elf", args.elf, "--resolved", args.resolved,
                   "--budget", args.budget, "--report", args.report)
    options = [args.action]
    if args.action == "doctor":
        options.extend(("--target", args.target))
    else:
        options.extend(("--external-build", args.build_dir.absolute()))
        if args.action == "build" and args.target:
            options.extend(("--target", args.target))
    return run(source, "tools/dev/dev.py", *options)


def configure(source, args):
    """Each read or write enters the SDK resolver with full input verification."""
    arguments = [sys.executable, "-I", "-B", source / "tools/configure/configure.py",
                 args.action, "--source-root", source, "--assembly", args.assembly]
    if args.action == "generate":
        arguments.extend(("--output", args.output))
    if args.action == "diff":
        arguments.extend(("--against", args.against))
    if getattr(args, "json", False):
        arguments.append("--json")
    if args.diagnostics_json:
        arguments.append("--diagnostics-json")
    return subprocess.run(arguments).returncode
