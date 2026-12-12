"""Fixed C calls and static references, never arbitrary C expression fragments.

These immutable scalar values also initialize typed static objects. They do
not add firmware metadata, dispatch tables, runtime lookup or a C interpreter.
The C compiler still establishes actual declarations and parameter types.
"""
from __future__ import annotations
from dataclasses import dataclass
import re
from typing import get_args


_IDENTIFIER = r"[A-Za-z_][A-Za-z0-9_]*"
C_KEYWORDS = frozenset("""
auto break case char const continue default do double else enum extern float
for goto if inline int long register restrict return short signed sizeof static
struct switch typedef union unsigned void volatile while _Alignas _Alignof
_Atomic _Bool _Complex _Generic _Imaginary _Noreturn _Static_assert _Thread_local
""".split())


def _name(value, pattern, purpose):
    if (not isinstance(value, str) or re.fullmatch(pattern, value) is None or
            any(part in C_KEYWORDS for part in value.split("."))):
        raise ValueError(f"{purpose} requires an explicit C identifier")


@dataclass(frozen=True)
class Symbol:
    """A declared static array, object or enum name used without dereference."""

    name: str

    def __post_init__(self):
        _name(self.name, _IDENTIFIER, "Static symbol")

    def render(self):
        return self.name


@dataclass(frozen=True)
class Address:
    """Address of one static object or its fixed member path."""

    name: str

    def __post_init__(self):
        _name(self.name, _IDENTIFIER + r"(?:\." + _IDENTIFIER + r")*",
              "Static object address")

    def render(self):
        return "&" + self.name


def ordered_values(values, purpose):
    if not isinstance(values, (tuple, list)):
        raise ValueError(f"{purpose} requires an ordered sequence")
    return tuple(values)


def render_value(value):
    """Render an already validated static value or fixed call."""
    if value is None:
        return "NULL"
    if type(value) is bool:
        return "true" if value else "false"
    if type(value) is int:
        return str(value) + "u"
    return value.render()


@dataclass(frozen=True)
class PointerMemberAddress:
    """Address of one named member through a declared static pointer symbol."""

    base: Symbol
    member: str

    def __post_init__(self):
        if not isinstance(self.base, Symbol):
            raise ValueError("Static pointer member requires a Symbol base")
        Symbol(self.member)

    def render(self):
        return "&" + self.base.render() + "->" + self.member


@dataclass(frozen=True)
class ArrayElementAddress:
    """Address of one static array element at a nonnegative constant index."""

    array: Symbol
    index: int

    def __post_init__(self):
        if not isinstance(self.array, Symbol):
            raise ValueError("Static array element requires a Symbol array")
        if type(self.index) is not int or not 0 <= self.index <= 0xffffffff:
            raise ValueError("Static array element requires a uint32 index")

    def render(self):
        return "&" + self.array.render() + "[" + str(self.index) + "u]"


@dataclass(frozen=True)
class Flags:
    """A constant OR of reviewed enum symbols, without executable expressions."""

    values: tuple[Symbol, ...]

    def __post_init__(self):
        values = ordered_values(self.values, "Static flags")
        if (not values or any(not isinstance(value, Symbol) for value in values)
                or len(set(values)) != len(values)):
            raise ValueError("Static flags require unique ordered enum symbols")
        object.__setattr__(self, "values", values)

    def render(self):
        return " | ".join(value.render() for value in self.values)


@dataclass(frozen=True)
class Unsigned64:
    """An explicit unsigned 64-bit literal checked before C11 rendering."""

    value: int

    def __post_init__(self):
        if type(self.value) is not int or not 0 <= self.value <= 0xffffffffffffffff:
            raise ValueError("Wide static constant requires a uint64 value")

    def render(self):
        return "UINT64_C(" + str(self.value) + ")"


@dataclass(frozen=True)
class Signed32:
    """An explicit signed 32-bit literal, including private IRQ sentinels."""

    value: int

    def __post_init__(self):
        if type(self.value) is not int or not -(2**31) <= self.value < 2**31:
            raise ValueError("Signed static constant requires an int32 value")

    def render(self):
        return "INT32_C(" + str(self.value) + ")"


@dataclass(frozen=True)
class ConstantMacro:
    """One reviewed C constant encoder applied to finite static values.

    Selected C headers own the encoding; the target compiler checks that the
    resulting initializer is constant. This node cannot contain source text,
    runtime calls, aggregate values or configuration expressions.
    """

    symbol: Symbol
    arguments: tuple[ScalarValue, ...]

    def __post_init__(self):
        if not isinstance(self.symbol, Symbol):
            raise ValueError("Static macro requires a Symbol name")
        arguments = ordered_values(self.arguments, "Static macro arguments")
        for value in arguments:
            if not is_scalar(value):
                raise ValueError("Static macro requires scalar arguments")
        object.__setattr__(self, "arguments", arguments)

    def render(self):
        return self.symbol.render() + "(" + ", ".join(
            render_value(value) for value in self.arguments) + ")"


ScalarValue = (bool | int | None | Symbol | Address | PointerMemberAddress |
               ArrayElementAddress | Flags | Signed32 | Unsigned64 | ConstantMacro)
_SCALAR_TYPES = get_args(ScalarValue)


def is_scalar(value):
    """Only exact finite nodes can render C. Raw integers are uint32."""
    if type(value) is int:
        return 0 <= value <= 0xffffffff
    return type(value) in _SCALAR_TYPES


@dataclass(frozen=True)
class DirectCall:
    """Call an explicit C symbol with references, constants or direct calls.

    Raw integers are unsigned32; explicit signed/wide nodes retain their type.
    Bool and None emit true/false and NULL.
    A nested call preserves explicit runtime argument evaluation, such as
    forming an absolute deadline at startup. No branch, assignment, cast,
    operator, string literal or function-pointer expression is accepted.
    """

    function: str
    arguments: tuple[ScalarValue | DirectCall, ...] = ()

    def __post_init__(self):
        _name(self.function, _IDENTIFIER, "Direct call")
        if not isinstance(self.arguments, (tuple, list)):
            raise ValueError("Direct call requires an ordered argument sequence")
        arguments = tuple(self.arguments)
        for argument in arguments:
            if type(argument) is not DirectCall and not is_scalar(argument):
                raise ValueError("Direct call requires typed references or constants")
        object.__setattr__(self, "arguments", arguments)

    def render(self):
        return self.function + "(" + ", ".join(map(render_value, self.arguments)) + ")"


@dataclass(frozen=True)
class InitializeSequence:
    """Fixed lifecycle call order with a standard NX_SUCCESS short circuit.

    This emits assembly glue only. Every hardware step remains a named direct
    call to concrete C; callers cannot supply a statement or predicate.
    """

    function: str
    calls: tuple[DirectCall, ...]

    def __post_init__(self):
        _name(self.function, _IDENTIFIER, "Initialization sequence")
        if not isinstance(self.calls, (tuple, list)) or not self.calls:
            raise ValueError("Initialization sequence requires ordered direct calls")
        calls = tuple(self.calls)
        if any(not isinstance(call, DirectCall) for call in calls):
            raise ValueError("Initialization sequence requires explicit direct calls")
        object.__setattr__(self, "calls", calls)

    def render(self):
        result = [f"static nx_result_t {self.function}(void) {{"]
        if len(self.calls) > 1:
            result.append("    nx_result_t status;")
        for call in self.calls[:-1]:
            result += ["    status = " + call.render() + ";",
                       "    if (status != NX_SUCCESS) { return status; }"]
        return result + ["    return " + self.calls[-1].render() + ";", "}"]
