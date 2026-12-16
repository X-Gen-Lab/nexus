"""Derive only the Native fixture's reviewed FreeRTOS POSIX task marker."""
import hashlib
from pathlib import Path
import runpy
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
SOURCE = "c0c679f69a755a7f94a3ffe9b8b2bcd9e150ed4156ed974a2997ea985fb3d0b7"
RESULT = "1d9c6b145949aad7b68eefb882d9957801ab5eb93a4554d78e8036ec7a99d87c"


def derive(raw, patch):
    """Accept only the pinned source and the exact reviewed result."""
    if hashlib.sha256(raw).hexdigest() != SOURCE:
        raise ValueError("Unreviewed FreeRTOS POSIX input")
    apply = runpy.run_path(str(ROOT / "os/reviewed_patch.py"))["apply_reviewed_patch"]
    data = apply(raw.decode("utf-8"), patch).encode("utf-8")
    if hashlib.sha256(data).hexdigest() != RESULT:
        raise ValueError("Unreviewed FreeRTOS POSIX output")
    return data


def prepare(source, output):
    """Publish a complete file in the binary tree without touching the checkout."""
    data = derive(source.read_bytes(), HERE / "patches/thread-identity.patch")
    if output.is_symlink() or output.parent.is_symlink():
        raise ValueError("Unexpected POSIX output link")
    if output.exists():
        if output.read_bytes() != data:
            raise ValueError("Unexpected contents in the POSIX build directory")
        return
    with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as stream:
        temporary = Path(stream.name)
        stream.write(data)
    try:
        temporary.replace(output)
    finally:
        temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    prepare(Path(sys.argv[1]), Path(sys.argv[2]))
