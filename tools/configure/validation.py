"""Exact input records, identifiers and contextual configuration diagnostics."""
from collections.abc import Mapping
from contextlib import contextmanager
import re


C11_KEYWORDS = frozenset("""
auto break case char const continue default do double else enum extern float
for goto if inline int long register restrict return short signed sizeof static
struct switch typedef union unsigned void volatile while _Alignas _Alignof
_Atomic _Bool _Complex _Generic _Imaginary _Noreturn _Static_assert _Thread_local
""".split())
IDENTIFIER = re.compile(r"[A-Za-z][A-Za-z0-9_-]{0,63}")
C_KEYWORDS = C11_KEYWORDS | {"main"}
UINT32_MAX = (1 << 32) - 1


class ConfigurationError(ValueError):
    """A rejected input has no usable bundle; details describe the rejection."""

    def __init__(self, message, *, code="invalid_configuration", **details):
        super().__init__(message)
        self.details = {"code": code, **details}

    def diagnostic(self, source=None):
        """Keep machine-readable evidence beside the original human message."""
        result = {**self.details, "message": str(self)}
        if source is not None:
            result.setdefault("source", str(source))
        return result


def fail(message, **details):
    raise ConfigurationError(message, **details)


def integer(value, minimum=0, maximum=UINT32_MAX, context="integer"):
    if type(value) is not int or not minimum <= value <= maximum:
        fail(f"{context}: integer required in [{minimum}, {maximum}]")
    return value


@contextmanager
def error_context(context):
    """Attach the authored instance while retaining the precise field failure."""
    try:
        yield
    except ConfigurationError as error:
        details = {**error.details,
                   "contexts": [*error.details.get("contexts", ()), context]}
        raise ConfigurationError(f"{context}: {error}", **details) from error


def c_identity(value):
    identifier = c_id(value)
    if identifier.upper() == "COUNT":
        fail(f"Reserved factory identifier: {value}")
    if identifier in C_KEYWORDS:
        fail(f"Reserved C identifier: {value}")
    return identifier


def obj(value, required, optional=(), context="object"):
    if not isinstance(value, Mapping):
        fail(f"{context}: expected object")
    missing = set(required) - value.keys()
    unknown = value.keys() - set(required) - set(optional)
    if missing or unknown:
        fail(f"{context}: missing {sorted(missing)}, unknown {sorted(unknown)}",
             code="unknown_or_missing_key", context=context,
             missing=sorted(missing), unknown=sorted(unknown))
    return value


def text(value, context, empty=False):
    if not isinstance(value, str) or (not empty and not value):
        fail(f"{context}: expected nonempty string")
    if "\0" in value:
        fail(f"{context}: NUL is forbidden")
    return value


def board_reference(data):
    """Validate the shared selector without opening a Board or loading the IR."""
    if ("board" in data) == ("board_package" in data):
        fail("Select exactly one Board id or explicit board_package")
    if "board_package" in data:
        return None, text(data["board_package"], "Board package")
    name = text(data["board"], "Board id")
    if "/" in name or "\\" in name or ":" in name or name in {".", ".."}:
        fail("Board id cannot be a path; use explicit board_package")
    return name, None


def identity(value, context):
    text(value, context)
    if not IDENTIFIER.fullmatch(value):
        fail(f"{context}: invalid identifier {value!r}")
    return value


def unique(items, context):
    if len(set(items)) != len(items):
        fail(f"{context}: duplicate values")



def c_id(value):
    return value.replace("-", "_")
