"""Verify installed source SDK bytes at each public resolver boundary."""
from functools import lru_cache
import importlib.util
from pathlib import Path
import sys


MANIFEST = ".nexus-source-sdk.json"


def installed(root):
    path = Path(root) / MANIFEST
    return path.exists() or path.is_symlink()


def verify(root, *, snapshots=None):
    """Return a completely verified manifest; never cache a byte proof."""
    if not installed(root):
        return None
    root = Path(root)
    if snapshots is None:
        return verify_sdk_package(root)

    # Publish only an input observed unchanged across this verification.
    from tools.configure.metadata import snapshot
    manifest = root / MANIFEST

    def stamp():
        info = manifest.stat()
        return (info.st_dev, info.st_ino, info.st_mode, info.st_size,
                info.st_mtime_ns, info.st_ctime_ns)

    before = stamp()
    data, _ = snapshot(manifest)
    identity = verify_sdk_package(root)
    current, _ = snapshot(manifest)
    if data != current or before != stamp():
        raise ValueError("Source SDK manifest changed during verification")
    snapshots[manifest] = data
    return identity


@lru_cache(maxsize=1)
def _source_sdk_validator(script: Path, source: bytes):
    """Reuse only the exact owned script bytes, independent of bytecode timestamps."""
    spec = importlib.util.spec_from_file_location("nexus_source_sdk_validator", script)
    if spec is None or spec.loader is None:
        from tools.evidence.common import EvidenceError
        raise EvidenceError("owned source SDK validator unavailable")
    module = importlib.util.module_from_spec(spec)
    exec(compile(source, str(script), "exec", dont_inherit=True), module.__dict__)
    return module


def verify_sdk_package(root: Path) -> dict:
    """Reuse the single package verifier without a competing SDK engine."""
    bytecode = sys.dont_write_bytecode
    import_path = sys.path[:]
    try:
        # Verification imports checked SDK helpers. Their bytecode must never
        # enter the immutable package, even in an ordinary Python invocation.
        sys.dont_write_bytecode = True
        script = Path(__file__).resolve().parents[2] / "cmake/package/package_source_sdk.py"
        return _source_sdk_validator(script, script.read_bytes()).verify(root)
    finally:
        sys.dont_write_bytecode = bytecode
        sys.path[:] = import_path
