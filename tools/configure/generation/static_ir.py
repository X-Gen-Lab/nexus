"""Finite static C declarations and IRQ connections for instance assembly.

Hardware behavior remains in ordinary C. These immutable nodes describe only
constant initialization and fixed calls; the target compiler owns C layout and
type checking. Expressions, statements and runtime initializer calls are absent.
"""
from __future__ import annotations
from dataclasses import dataclass

# Keep the existing static scalar imports available to recipe consumers.
from tools.configure.generation.calls import (
    Address, ArrayElementAddress, ConstantMacro, DirectCall, Flags,
    PointerMemberAddress, ScalarValue, Signed32, Symbol, Unsigned64, is_scalar,
    ordered_values, render_value)


def _value(value):
    if type(value) not in (Record, Array) and not is_scalar(value):
        raise ValueError("Static initialization requires typed constants or references")


@dataclass(frozen=True)
class Record:
    """Ordered designated fields; an empty record is C11 zero initialization."""

    fields: tuple[tuple[str, StaticValue], ...]

    def __post_init__(self):
        fields = []
        names = set()
        for item in ordered_values(self.fields, "Record fields"):
            if not isinstance(item, (tuple, list)) or len(item) != 2:
                raise ValueError("Record fields require name/value pairs")
            name, value = item
            Symbol(name)
            if name in names:
                raise ValueError("Static record fields must be unique")
            _value(value)
            fields.append((name, value))
            names.add(name)
        object.__setattr__(self, "fields", tuple(fields))

    def render(self):
        if not self.fields:
            return "{0}"
        return "{ " + ", ".join("." + name + " = " + render_value(value)
                                 for name, value in self.fields) + " }"


@dataclass(frozen=True)
class Array:
    """Nonempty fixed-order initialization; omitted tail elements remain zero."""

    values: tuple[StaticValue, ...]

    def __post_init__(self):
        values = ordered_values(self.values, "Array elements")
        if not values:
            raise ValueError("Static arrays require at least one element")
        for value in values:
            _value(value)
        object.__setattr__(self, "values", values)

    def render(self):
        return "{ " + ", ".join(render_value(value) for value in self.values) + " }"


StaticValue = ScalarValue | Record | Array


@dataclass(frozen=True)
class Declaration:
    """One static typedef-based object with optional count and C11 alignment.

    C type definitions and operations remain in the selected driver's headers.
    A missing initializer produces zero storage, without a runtime constructor.
    """

    type_name: str
    name: str
    initializer: StaticValue = None
    const: bool = False
    count: int | None = None
    alignment: int | None = None
    static: bool = True
    pointer: bool = False
    pointee_const: bool = False
    extern: bool = False
    owner_role: tuple[str, str] | None = None

    def __post_init__(self):
        Symbol(self.type_name)
        Symbol(self.name)
        if self.owner_role is not None:
            if (not isinstance(self.owner_role, tuple) or len(self.owner_role) != 2
                    or not isinstance(self.owner_role[0], str) or not self.owner_role[0]):
                raise ValueError("Static role requires an explicit owner and role")
            Symbol(self.owner_role[1])
        _value(self.initializer)
        if any(type(value) is not bool for value in (
                self.const, self.static, self.pointer, self.pointee_const,
                self.extern)):
            raise ValueError("Static declaration qualifiers must be boolean")
        if self.pointee_const and not self.pointer:
            raise ValueError("Pointee const requires a pointer declaration")
        if self.extern and (self.static or self.initializer is not None or
                            self.alignment is not None):
            raise ValueError("External declaration has no definition or storage")
        if self.count is not None:
            if type(self.count) is not int or not 0 < self.count <= 0xffffffff:
                raise ValueError("Static declaration count must be positive uint32")
            if isinstance(self.initializer, Array):
                if len(self.initializer.values) > self.count:
                    raise ValueError("Static array initializer exceeds its count")
            elif self.initializer is not None:
                raise ValueError("Static array requires an Array initializer")
        elif isinstance(self.initializer, Array):
            raise ValueError("Static array declaration requires an explicit count")
        if self.alignment is not None and (
                type(self.alignment) is not int or
                not 0 < self.alignment <= 0x80000000 or
                self.alignment & (self.alignment - 1)):
            raise ValueError("Static alignment must be a positive power of two")

    def render(self):
        alignment = (f"_Alignas({self.alignment}) "
                     if self.alignment is not None else "")
        storage = "extern " if self.extern else "static " if self.static else ""
        if self.pointer:
            type_name = (("const " if self.pointee_const else "") +
                         self.type_name + "*" + (" const" if self.const else ""))
        else:
            type_name = ("const " if self.const else "") + self.type_name
        count = f"[{self.count}]" if self.count is not None else ""
        if self.extern:
            return [f"extern {type_name} {self.name}{count};"]
        initializer = ("{0}" if self.initializer is None
                       else render_value(self.initializer))
        return [f"{alignment}{storage}{type_name} {self.name}{count}"
                f" = {initializer};"]


@dataclass(frozen=True)
class IrqConnection:
    """A fixed external IRQ entry with an explicit final architectural barrier."""

    name: str
    calls: tuple[DirectCall, ...]
    exit_barrier: Symbol | None = None

    def __post_init__(self):
        Symbol(self.name)
        calls = ordered_values(self.calls, "IRQ connections")
        if not calls or any(not isinstance(call, DirectCall) for call in calls):
            raise ValueError("IRQ connection requires nonempty fixed direct calls")
        if self.exit_barrier is not None and not isinstance(
                self.exit_barrier, Symbol):
            raise ValueError("IRQ exit barrier requires an explicit C symbol")
        object.__setattr__(self, "calls", calls)

    def render(self):
        source = [r"/** \brief Fixed static IRQ connection. */",
                  f"void {self.name}(void) {{"]
        source += ["    " + call.render() + ";" for call in self.calls]
        if self.exit_barrier is not None:
            source.append("    " + self.exit_barrier.render() + "();")
        return source + ["}"]


@dataclass(frozen=True)
class ControllerPowerConnection:
    """Fixed suspend/resume overrides for one already assembled controller.

    The generic emitter owns indexed dispatch and acquisition-result syntax.
    Concrete C calls own all retention, drain and hardware behavior.
    """

    index: int
    suspend: DirectCall
    resume: DirectCall
    retain_on_failed_resume: bool

    def __post_init__(self):
        if type(self.index) is not int or not 0 <= self.index <= 0xffffffff:
            raise ValueError("Controller power connection requires a uint32 index")
        if not isinstance(self.suspend, DirectCall) or not isinstance(
                self.resume, DirectCall):
            raise ValueError("Controller power connection requires direct C calls")
        if type(self.retain_on_failed_resume) is not bool:
            raise ValueError("Controller power retention requires an explicit bool")
