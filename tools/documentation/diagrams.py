"""Verify registered DOT sources, rendered SVGs and localized labels."""

import csv
from pathlib import Path
import re

from tools.documentation import diagram_localization
from tools.documentation.diagram_assets import (
    FORBIDDEN, LABEL, SVG_NAMESPACE, XLINK_NAMESPACE, regular_file, render,
    validate_source, validate_svg,
)


def _registry(folder):
    path = regular_file(folder / "diagram-index.csv")
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream)
        if not {"diagram_id", "source_dot", "rendered_svg"}.issubset(
                reader.fieldnames or ()):
            raise ValueError("diagram registry fields missing")
        rows = list(reader)
    if not rows:
        raise ValueError("diagram registry cannot be empty")
    identities, sources = set(), set()
    for row in rows:
        identity = row["diagram_id"]
        if not re.fullmatch(r"FIG-[0-9]{2}", identity) or identity in identities:
            raise ValueError("diagram registry identity invalid or duplicated")
        identities.add(identity)
        dot, svg = row["source_dot"], row["rendered_svg"]
        if (not dot or not svg or Path(dot).name != dot or Path(svg).name != svg
                or Path(dot).suffix != ".dot" or Path(svg).suffix != ".svg"
                or Path(dot).stem != Path(svg).stem or dot in sources):
            raise ValueError("diagram registry source/output path invalid")
        sources.add(dot)
    return rows


def check(root, *, env=None, full=False):
    """Verify the exact registered source/output set without changing any file.

    Fast checks use no renderer. Full checks additionally compare canonical
    output from the supplied tools with each checked-in SVG, and reject stale
    bytes. Neither mode claims independent semantic or physical acceptance.
    """
    folder = Path(root).absolute() / "docs/assets/diagrams"
    errors, checked = [], 0
    try:
        rows = _registry(folder)
    except ValueError as error:
        return {"status": "failed", "diagrams": 0, "errors": [str(error)]}
    declared = {row["source_dot"] for row in rows}
    present = {path.name for path in folder.glob("*.dot")}
    if declared != present:
        errors.append("diagram registry differs from canonical sources")
    for name in sorted(declared | present):
        source = folder / name
        output = source.with_suffix(".svg")
        try:
            regular_file(source)
            validate_source(source.read_text(encoding="utf-8"))
            if not output.is_file():
                raise ValueError("missing SVG pair: " + output.name)
            regular_file(output)
            actual = output.read_bytes()
            validate_svg(actual)
            if full and render(source, env) != actual:
                raise ValueError("stale SVG differs from DOT/tool output: "
                                 + output.name)
            checked += 1
        except (ValueError, OSError, UnicodeError) as error:
            errors.append(name + ": " + str(error))
    for output in folder.glob("*.svg"):
        if not output.with_suffix(".dot").is_file():
            errors.append("missing DOT pair: " + output.name)
    localized = diagram_localization.check(folder, env=env, full=full)
    errors.extend(localized["errors"])
    return {"status": "failed" if errors else "passed", "diagrams": checked,
            "localized_diagrams": localized["localized_diagrams"],
            "errors": errors, "render_check": bool(full)}
