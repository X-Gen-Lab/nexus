"""Selected immutable data providers and the explicit Native host fixture."""
from importlib import import_module
from pathlib import Path
from types import MappingProxyType

from tools.configure.providers.common import context_provider, fail


def maintained(family, *, test_support=False, root=None):
    """Load one explicit package through the shared, sealed data protocol."""
    if family == "native" and test_support:
        return import_module("tests.support.native.configure")
    from tools.configure import packages
    from tools.configure.data_provider import DataProvider
    root = Path(__file__).resolve().parents[3] if root is None else Path(root)
    read = packages.FactReader()
    package = packages.find(root, family, read=read)
    if package is None or package.scope != "production":
        fail(f"Unmaintained SoC integration provider: {family}")
    if "bindings" not in package.facts:
        fail("Production SoC package requires declarative software bindings")
    return DataProvider.from_package(package, packages.read_soc(package, read=read),
                                     read(package.fact("bindings")), read=read)


def for_selection(selection):
    """Reuse a resolved owner or handle an explicit family-only query."""
    if getattr(selection, "provider_context", None) is not None:
        return context_provider(selection)
    family = getattr(selection, "soc_family", None)
    return maintained(selection.provider if family is None else family)


def controller_constructions(result):
    """Project ordinary owners once for both static storage and typed lookup.

    Shared PWM members have one separate physical constructor, not one per ID.
    """
    provider = result.selected_provider
    shared = {member.id for owner in result.pwm_shared_owners for member in owner.members}
    return MappingProxyType({
        item.id: provider.constructor(item, result, result.board_bindings,
                                      result.routes, result.devices)
        for item in result.controllers if item.id not in shared})
