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
    if snapshots is not None:
        from tools.configure.metadata import snapshot
        manifest = Path(root) / MANIFEST
        snapshots[manifest] = snapshot(manifest)[0]
    return verify_sdk_package(Path(root))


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
