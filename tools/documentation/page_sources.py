"""Read authored page identities and enumerate current Markdown sources."""

import re

EXCLUDED = {"locale", "_build", "_output", ".doctrees"}
PAGE_TYPES = {"tutorial", "how-to", "reference", "explanation"}
OWNED_MARKDOWN_ROOTS = ("arch", "boards", "cmake", "components", "core", "docs",
                        "drivers", "io", "os", "platform", "scripts", "soc", "tests", "tools")
ROOT_MARKDOWN = ("README.md", "README_CN.md")


def metadata(contents):
    """Read only the small authored metadata fields, not another config DSL."""
    if not contents.startswith("---\n"):
        raise ValueError("page metadata requires id, type, audience and source_language")
    block, separator, _ = contents[4:].partition("\n---")
    if not separator:
        raise ValueError("unterminated page metadata")
    result = {}
    for line in block.splitlines():
        match = re.fullmatch(r"([a-z_]+):\s*(.*?)\s*", line)
        if match and match[1] in {"id", "type", "audience", "source_language"}:
            if match[1] in result:
                raise ValueError("duplicate metadata field: " + match[1])
            result[match[1]] = match[2].strip('"\'')
    for name in ("id", "type", "audience", "source_language"):
        if not result.get(name):
            raise ValueError("missing/nonempty page metadata: " + name)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", result["id"]):
        raise ValueError("invalid page id")
    if result["type"] not in PAGE_TYPES:
        raise ValueError("unsupported page type")
    if result["source_language"] not in {"en", "zh_CN"}:
        raise ValueError("unsupported source_language")
    return result


def is_source(root, path):
    docs = root / "docs"
    if not path.is_relative_to(docs):
        return False
    return (path.suffix == ".md"
            and not EXCLUDED.intersection(path.relative_to(docs).parts))


def sources(root):
    return sorted(path for path in (root / "docs").rglob("*") if is_source(root, path))


def is_adjacent_source(root, path):
    """Current repository guides also need valid links outside the site graph."""
    if not path.is_relative_to(root) or path.suffix != ".md":
        return False
    relative = path.relative_to(root)
    if relative.as_posix() in ROOT_MARKDOWN:
        return True
    return (relative.parts[0] in OWNED_MARKDOWN_ROOTS
            and not EXCLUDED.intersection(relative.parts)
            and not path.is_relative_to(root / "tests/evidence")
            and not is_source(root, path))


def adjacent_sources(root):
    """Keep imported dependencies, frozen evidence and build output untouched."""
    paths = {root / name for name in ROOT_MARKDOWN if (root / name).is_file()}
    for directory in OWNED_MARKDOWN_ROOTS:
        paths.update(path for path in (root / directory).rglob("*.md")
                     if is_adjacent_source(root, path))
    return sorted(paths)
