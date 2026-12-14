"""Resolve assembly inputs to approved sources for preparation, impact and SDK export."""
from pathlib import Path

from tools.maintenance import source_catalogue


def runtime_selection(family, *, backend, components=(), test_support=False,
                      package=None, root=None, catalog=None):
    """Select reviewed sources without preparing dormant catalogue inventory.

    CMake continues to own translation units and transitive target links.
    """
    root = Path(__file__).resolve().parents[2] if root is None else Path(root)
    native = family == "native"
    if native:
        if not test_support or package is not None or backend not in {
                "native", "threadx"}:
            raise ValueError("Native applications require explicit test support")
        from tools.configure.providers.descriptor import maintained
        dependencies = maintained("native", test_support=True,
                                  root=root).git_modules
    else:
        from tools.configure.packages import discover
        if package is None:
            packages = [item for item in discover(root) if item.family == family]
            if len(packages) != 1:
                raise ValueError("Unsupported production family/backend dependency selection")
            package = packages[0]
        if package.family != family or backend not in {
                "baremetal", "freertos", "threadx"}:
            raise ValueError("Unsupported production family/backend dependency selection")
        dependencies = package.dependencies
    if components and catalog is None:
        from tools.configure import component_catalog
        catalog = component_catalog.load(root)
    if (not isinstance(components, (tuple, list)) or
            any(not isinstance(value, str) for value in components) or
            len(set(components)) != len(components) or
            any(value not in catalog for value in components)):
        raise ValueError("Unsupported component dependency selection")
    identifiers = {identifier for _, identifier in dependencies}
    entries = source_catalogue.ALL_SOURCE_DEPENDENCIES
    declared = {item.identifier: item for item in entries}
    if any(identifier not in declared or declared[identifier].scope != "runtime"
           for identifier in identifiers):
        raise ValueError("Package requires an unreviewed runtime dependency")
    if backend not in {"baremetal", "native"}:
        identifiers.add(backend)
    identifiers.update(item.identifier for item in entries
                       if set(item.component_profiles).intersection(components))
    if test_support and not native:
        identifiers.add("googletest")
    return tuple(item for item in entries if item.identifier in identifiers)
