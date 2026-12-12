"""Verify installed source SDK bytes at each public resolver boundary."""
from pathlib import Path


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
    from tools.evidence.identity import verify_sdk_package
    return verify_sdk_package(Path(root))
