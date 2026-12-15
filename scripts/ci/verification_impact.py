"""Conservative Git ownership and shadow impact for observed build contexts."""

import os
from pathlib import PurePosixPath
import re
import subprocess

from tools.dev.change_paths import ci_scope, codeql_scope, path_role
from tools.evidence.common import git_observation_environment


def git(root, *args):
    return subprocess.check_output(
        ["git", "--no-replace-objects", *args], cwd=root, timeout=45,
        stderr=subprocess.PIPE, env=git_observation_environment())


def tree(root, revision):
    entries = {}
    for line in git(root, "ls-tree", "-rz", revision).split(b"\0"):
        if line:
            info, path = line.split(b"\t", 1)
            entries[os.fsdecode(path)] = info.decode().split()
    return entries


def owner(path, files):
    """Resolve ownership in that revision, including inputs deleted from HEAD."""
    if path not in files:
        return None
    for parent in PurePosixPath(path).parents:
        if parent == PurePosixPath("."):
            break
        if any((parent / marker).as_posix() in files
               for marker in ("CMakeLists.txt", "package.json", "board.json")):
            return parent.as_posix()
    role = path_role(path)
    return role if role != "unknown" else "unowned"


def differences(root, before, after):
    old, new = tree(root, before), tree(root, after)
    return [dict(path=name, old=owner(name, old), new=owner(name, new),
                 before=old.get(name), after=new.get(name))
            for name in sorted(old.keys() | new.keys()) if old.get(name) != new.get(name)]


def select(root, base, head, checkout, event):
    """Union the tested merge and the contribution. A shadow result never narrows CI."""
    changes, reasons = [], []
    mode = "full"
    history_verified = False
    try:
        if (not re.fullmatch("[0-9a-f]{40}", base or "") or base == "0" * 40 or
                event not in ("push", "pull_request")):
            raise ValueError("full event or unknown baseline")
        changes = differences(root, base, checkout)
        if event == "pull_request":
            parents = git(root, "rev-list", "--parents", "-n", "1", checkout).decode().split()
            if parents != [checkout, base, head]:
                raise ValueError("checkout does not match both event parents")
            ancestor, = git(root, "merge-base", "--all", base, head).decode().split()
            changes.extend(row for row in differences(root, ancestor, head) if row not in changes)
        else:
            if head != checkout:
                raise ValueError("push head differs from checkout")
            git(root, "merge-base", "--is-ancestor", base, checkout)
        if not changes:
            raise ValueError("empty change set")
        history_verified = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        reasons.append(str(error) if isinstance(error, ValueError) else "Git history unavailable")
    scope = ci_scope(row["path"] for row in changes)
    if history_verified:
        if not scope["code"] and codeql_scope(root, event, base, head, checkout)["skip_cpp"]:
            mode = "prose"
        elif all(path_role(row["path"]) == "behavior-test" and
                 all(row[key] and row[key][0] == "100644" for key in ("before", "after")) and
                 PurePosixPath(row["path"]).suffix.lower() in (".c", ".cpp", ".cc", ".cxx")
                 for row in changes):
            mode = "behavior-test"
        else:
            reasons.append("unobserved profiles or shared inputs require full matrix")
    if mode == "full":
        scope.update(code=True, tooling=True)
    return scope, dict(mode=mode, changes=changes, fallbacks=reasons, shadow=True,
                       history_verified=history_verified)


def compare(full, affected, *, expected_full=None, expected_affected=None):
    """A missed failure forces expansion. Retain both sets and unequal outcomes."""
    missed = sorted(k for k in full.keys() - affected.keys() if full[k] == "failed")
    changed = sorted(k for k in full.keys() & affected.keys() if full[k] != affected[k])
    extra = sorted(affected.keys() - full.keys())
    incomplete = sorted({key for observed in (full, affected)
                         for key, status in observed.items() if status not in ("passed", "failed")})
    membership = {}
    for name, expected, observed in (("full", expected_full, full),
                                     ("affected", expected_affected, affected)):
        if expected is not None:
            membership["missing_" + name] = sorted(set(expected) - observed.keys())
            membership["unexpected_" + name] = sorted(observed.keys() - set(expected))
    return dict(missed_failures=missed, disagreements=changed, unknown=extra,
                full=sorted(full), affected=sorted(affected), incomplete=incomplete,
                force_full=bool(missed or changed or extra or incomplete or not affected
                                or any(membership.values())), **membership)
