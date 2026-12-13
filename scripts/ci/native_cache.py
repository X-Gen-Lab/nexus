"""Identify the Native object cache and measure only this attempt's compiler calls."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.dev.cache import compiler_namespace
from tools.evidence.common import atomic_json, load_json, parse_json


POLICY = (
    ".github/actions/native-cache/action.yml", "scripts/ci/native_cache.py",
    "dependencies/ccache.lock.json", "dependencies/platform-compatibility.json",
    "dependencies/toolchains.lock.json", "tools/dev/cache.py",
    "cmake/platform/Options.cmake", "cmake/platform/TargetPolicy.cmake",
    "cmake/presets/base.json", "cmake/presets/native.json",
    "tests/support/native/assemblies/native.toml",
)


def namespace(preset, tools, sysroot, policies):
    """Bind the remote archive to compiler passes and the CMake ABI policy.

    Each individual object still requires a matching ccache command and
    preprocessor input, including the actual generated and sysroot headers.
    """
    return compiler_namespace(tools[0], [preset, sysroot], [*tools[1:], *policies])


def program(name):
    path = shutil.which(name)
    if path is None:
        raise ValueError(f"Missing Native compiler tool: {name}")
    return Path(path).resolve(strict=True)


def execution(preset):
    return {"preset": preset, "commit": os.environ["GITHUB_SHA"],
            "run": os.environ["GITHUB_RUN_ID"], "attempt": os.environ["GITHUB_RUN_ATTEMPT"]}


def key(preset, directory):
    def query(driver, option):
        return subprocess.check_output([driver, option], text=True, timeout=30).strip()

    cc, cxx = program(os.getenv("CC", "cc")), program(os.getenv("CXX", "c++"))
    tools = [cc, cxx, program(query(cc, "-print-prog-name=cc1")),
             program(query(cxx, "-print-prog-name=cc1plus")),
             program(query(cc, "-print-prog-name=as"))]
    sysroot = query(cc, "-print-sysroot") or "/"
    if (query(cxx, "-print-sysroot") or "/") != sysroot:
        raise ValueError("Native C and C++ sysroots differ")
    value = namespace(preset, tools, sysroot, [ROOT / path for path in POLICY])
    # Never append an attempt to a stale log or reuse a report from an old job.
    directory.mkdir(parents=True)
    atomic_json(directory / "identity.json", {
        **execution(preset), "namespace": value, "sysroot": sysroot,
        "tools": [str(path) for path in tools],
    })
    print(value)


def measurement(before, counters):
    def count(data, name):
        value = data.get(name)
        if type(value) is not int or value < 0:
            raise ValueError(f"Invalid ccache counter: {name}")
        return value

    files = count(before, "files_in_cache")
    if count(counters, "direct_cache_hit"):
        raise ValueError("Native PR cache requires preprocessing on every lookup")
    hits = count(counters, "preprocessed_cache_hit")
    calls = hits + count(counters, "cache_miss")
    if not calls:
        raise ValueError("No cacheable Native compiler calls observed")
    return {"cache_state": "warm" if files else "cold",
            "cacheable_calls": calls, "hit_rate": hits / calls}


def report(directory):
    """The archive's cumulative hit counters cannot prove this run's hit rate."""
    identity = load_json(directory / "identity.json")
    if any(identity.get(k) != v for k, v in execution(directory.parent.name).items()):
        raise ValueError("Cache measurement identity differs from this execution")
    before = load_json(directory / "before.json")
    counters = parse_json(subprocess.check_output(
        ["ccache", "--print-log-stats", "--format=json"], timeout=30,
        env={**os.environ, "CCACHE_STATSLOG": str(directory / "calls.log")}))
    result = measurement(before, counters)
    atomic_json(directory / "report.json", {
        "schema_version": 1, "qualification": False, "identity": identity,
        "counters": counters, **result})
    print(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=("key", "report"))
    parser.add_argument("--preset", required=True, choices=(
        "native-debug", "native-release", "native-asan", "native-tsan"))
    args = parser.parse_args()
    directory = ROOT / "build" / args.preset / "ccache"
    if args.operation == "key":
        key(args.preset, directory)
    else:
        report(directory)


if __name__ == "__main__":
    main()
