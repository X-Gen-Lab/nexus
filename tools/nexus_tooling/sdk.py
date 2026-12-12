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


def verify(source):
    verifier = source / "cmake/package/package_source_sdk.py"
    return subprocess.run([sys.executable, "-I", "-B", verifier, "--verify", source]).returncode


def configure(source, assembly, *, output=None, diagnostics_json=False):
    """Both resolver modes perform the SDK's complete byte verification."""
    arguments = [sys.executable, "-I", "-B", source / "tools/configure/configure.py",
                 "check" if output is None else "generate",
                 "--source-root", source, "--assembly", assembly]
    if output is not None:
        arguments.extend(("--output", output))
    if diagnostics_json:
        arguments.append("--diagnostics-json")
    return subprocess.run(arguments).returncode
