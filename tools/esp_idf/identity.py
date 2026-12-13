"""Offline checks of the IDF checkout, nested pins and build host."""

import argparse
import hashlib
import importlib.metadata
import json
import os
from pathlib import Path
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "dependencies/esp-idf.lock.json"
PYTHON = ROOT / "dependencies/esp-idf-linux-cp312.txt"


def verify_revision(lock, head, lines):
    children = {}
    for line in lines:
        if not line.startswith(" "):
            raise ValueError("ESP-IDF submodule not at expected revision")
        revision, path, *_ = line.split()
        if path in children:
            raise ValueError("Duplicate ESP-IDF submodule")
        children[path] = revision
    if head != lock["commit"] or children != lock["submodules"]:
        raise ValueError("ESP-IDF revision or submodule selection mismatch")


def command(*args):
    return subprocess.check_output(args, text=True, timeout=120)


def verify_tools(compiler, expected):
    """Compare the driver and subordinate executables with archive member bytes."""
    root = compiler.parent.parent
    if compiler.relative_to(root).as_posix() not in expected:
        raise ValueError("Compiler outside the reviewed binary set")
    for relative, required in expected.items():
        path = root / relative
        if not path.is_file() or not path.resolve().is_relative_to(root.resolve()):
            raise ValueError(f"Missing or foreign IDF tool: {relative}")
        with path.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != required:
                raise ValueError(f"Installed IDF tool differs from archive: {relative}")


def verify(sdk, compiler, archives=False):
    lock = json.loads(LOCK.read_bytes())
    git = ("git", "-C", sdk)
    head = command(*git, "rev-parse", "HEAD").strip()
    status = command(*git, "submodule", "status", "--recursive")
    verify_revision(lock, head, status.splitlines())
    if command(*git, "status", "--porcelain", "--ignore-submodules=none"):
        raise ValueError("Dirty ESP-IDF checkout")
    if command(*git, "rev-list", "-1", "refs/tags/" + lock["tag"]).strip() != head:
        raise ValueError("Incorrect ESP-IDF tag")
    driver = compiler.name.removesuffix("-gcc")
    if driver in {"xtensa-esp32s3-elf", "xtensa-esp32-elf"}:
        driver = "xtensa-esp-elf"
    if driver not in lock["tools"]:
        raise ValueError("Unreviewed IDF compiler")
    verify_tools(compiler, lock["tools"][driver]["binaries"])
    version = lock["tools"][driver]["version"].removeprefix("esp-")
    if version not in command(compiler, "--version"):
        raise ValueError("ESP toolchain version mismatch")
    if archives:
        host = {"system": platform.system(), "machine": platform.machine(),
                "cmake": command("cmake", "--version").split()[2],
                "ninja": command("ninja", "--version").strip(),
                "python": ".".join(map(str, sys.version_info[:2]))}
        if host != lock["host"]:
            raise ValueError(f"Build host mismatch: {host}")
        for line in PYTHON.read_text().splitlines():
            name, version = line.split("==")
            if importlib.metadata.version(name) != version:
                raise ValueError(f"IDF Python version mismatch for {name}")
        for tool in lock["tools"].values():
            path = Path(os.environ["IDF_TOOLS_PATH"]) / "dist" / Path(tool["url"]).name
            with path.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            if path.stat().st_size != tool["size"] or digest != tool["sha256"]:
                raise ValueError(f"IDF tool archive mismatch: {path}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--archives", action="store_true")
    args = parser.parse_args()
    verify(args.sdk, args.compiler, args.archives)
