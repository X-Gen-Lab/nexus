"""Shared Git context and local source checks for preparation and lock admission."""

from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess

from tools.configure.metadata import snapshot
from tools.evidence.common import EvidenceError, git_observation_environment
from tools.maintenance import source_catalogue


def git(root: Path, *arguments: str, check: bool = True,
        parent_index: bool = False):
    """Keep untrusted Git diagnostics and credential-bearing remotes private."""
    environment = git_observation_environment(parent_index=parent_index)
    environment.update({"GIT_CONFIG_NOSYSTEM": "1",
                        "GIT_CONFIG_GLOBAL": os.devnull,
                        "GIT_NO_REPLACE_OBJECTS": "1"})
    try:
        result = subprocess.run(["git", "-c", "core.fsmonitor=false", "-C",
                                 str(root), *arguments], env=environment,
                                capture_output=True, text=True, timeout=300,
                                check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise EvidenceError("dependency Git operation could not complete") from error
    if check and result.returncode:
        raise EvidenceError("dependency Git operation failed: " + arguments[0])
    return result


def require_safe_directory(path: Path):
    if (not path.is_absolute() or ".." in path.parts or
            any(part.is_symlink() for part in (path, *path.parents))):
        raise EvidenceError("dependency directory must be canonical and not symlinked")
    if path.exists() and not path.is_dir():
        raise EvidenceError("dependency directory collides with an existing file")


def require_clean_repository(path: Path):
    if (path / ".git").is_symlink():
        raise EvidenceError("dependency Git marker must not be symlinked")
    actual = git(path, "rev-parse", "--show-toplevel").stdout.strip()
    if actual != path.as_posix():
        raise EvidenceError("dependency directory is not its own Git root")
    if git(path, "diff", "--cached", "--quiet", "HEAD", check=False).returncode:
        raise EvidenceError("dependency index contains uncommitted changes")
    dirty = git(path, "status", "--porcelain", "--untracked-files=all",
                "--ignore-submodules=all").stdout
    if dirty:
        raise EvidenceError("dependency source contains uncommitted files")


def gitlinks(path: Path, parent: str | None, *, upstream: bool = False):
    declaration = git(path, "show", "HEAD:.gitmodules", check=False)
    expected = source_catalogue.children(parent)
    if declaration.returncode and expected:
        raise EvidenceError("dependency module declaration is missing")
    try:
        source_catalogue.declared_modules(declaration.stdout.encode(), parent,
                                         upstream=upstream)
    except ValueError as error:
        raise EvidenceError("dependency module declaration differs from catalogue") from error
    links = {}
    for entry in git(path, "ls-tree", "-rz", "HEAD").stdout.split("\0"):
        if entry:
            metadata, relative = entry.split("\t", 1)
            mode, kind, commit = metadata.split()
            if mode == "160000":
                if kind != "commit":
                    raise EvidenceError("dependency Gitlink has an invalid kind")
                links[relative] = commit
    try:
        return source_catalogue.verify_gitlinks(links, parent)
    except ValueError as error:
        raise EvidenceError("dependency Gitlinks differ from declared graph") from error


def check_origin(path: Path, item, *, migrating: bool):
    result = git(path, "config", "--get-all", "remote.origin.url", check=False)
    accepted = {item.fetch_url}
    if migrating:
        accepted.add(item.upstream_url)
    urls = result.stdout.splitlines()
    if result.returncode or len(urls) != 1 or urls[0] not in accepted:
        raise EvidenceError("dependency origin is not approved: " + item.path)
    check_transport(path, item)


def verify_selected_checkout(root: Path, source: Path, identifier: str,
                             commit: str, tree: str, *,
                             parent_index: bool = False,
                             development: bool = False) -> dict:
    """Read one catalogue-owned checkout and its explicit parent index link.

    Child observations always use the child's own Git context. Only the two
    owning-index reads may inherit a hook's GIT_INDEX_FILE when requested.
    Development permits an external location/official origin, never a changed
    selected revision, dirty source or unreviewed child dependency graph.
    """
    root, source = Path(root).absolute(), Path(source).absolute()
    require_safe_directory(root)
    require_safe_directory(source)
    try:
        item = source_catalogue.dependency(identifier)
    except ValueError as error:
        raise EvidenceError("selected source requires a catalogue identity") from error
    if item.parent is not None:
        raise EvidenceError("selected checkout must be a top-level source")
    if any(not isinstance(value, str) or
           re.fullmatch(r"[0-9a-f]{40}", value) is None
           for value in (commit, tree)):
        raise EvidenceError("selected source requires exact commit/tree identities")
    if not development and source != root / item.path:
        raise EvidenceError("selected source requires canonical placement")
    require_clean_repository(source)
    check_origin(source, item, migrating=development)
    if (git(source, "rev-parse", "HEAD").stdout.strip() != commit or
            git(source, "rev-parse", "HEAD^{tree}").stdout.strip() != tree):
        raise EvidenceError("selected source commit/tree differs: " + item.path)
    gitlinks(source, item.path)
    if not development:
        if git(root, "rev-parse", "--show-toplevel").stdout.strip() != root.as_posix():
            raise EvidenceError("selected source requires its owning checkout")
        declaration, observed = snapshot(root / ".gitmodules")
        indexed = git(root, "show", ":.gitmodules",
                      parent_index=parent_index).stdout.encode()
        if declaration != indexed:
            raise EvidenceError("source declaration differs from owning index")
        try:
            source_catalogue.declared_modules(declaration)
        except ValueError as error:
            raise EvidenceError("source declaration differs from catalogue") from error
        check_configured_source(root, item, migrating=False)
        selected = git(root, "ls-files", "--stage", "--", item.path,
                       parent_index=parent_index).stdout.strip()
        if selected != "160000 " + commit + " 0\t" + item.path:
            raise EvidenceError("selected source owning Gitlink differs")
        if snapshot(root / ".gitmodules")[1] != observed:
            raise EvidenceError("source declaration changed during observation")
    return {"path": item.path, "commit": commit, "tree": tree,
            "scope": ("explicit_development_only" if development else
                      "organization_gitlink")}


def check_configured_source(owner: Path, item, *, migrating: bool):
    key = "submodule." + source_catalogue.module_name(item) + ".url"
    result = git(owner, "config", "--get-all", key, check=False)
    if result.returncode == 1 and not result.stdout:
        return
    accepted = {item.fetch_url}
    if migrating:
        accepted.add(item.upstream_url)
    urls = result.stdout.splitlines()
    if result.returncode or len(urls) != 1 or urls[0] not in accepted:
        raise EvidenceError("cached dependency URL is not approved: " + item.path)


def check_transport(root: Path, item):
    effective = git(root, "ls-remote", "--get-url", item.fetch_url).stdout.strip()
    if effective != item.fetch_url:
        raise EvidenceError("dependency fetch URL must not be rewritten: " + item.path)
