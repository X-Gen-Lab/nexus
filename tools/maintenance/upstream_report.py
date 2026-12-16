"""Observe public release tags, mirror pins and Cube pairings at HEAD."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import json
from pathlib import Path
import re

from tools.maintenance import source_catalogue as catalogue
from tools.maintenance import source_checkout as checkout


ROOT = Path(__file__).resolve().parents[2]
RELEASE = r"[vV]?[0-9]+\.[0-9]+(?:\.[0-9]+)?"
SERIES = {
    # Bare 5.x tags in CMSIS-DSP describe the old aggregate CMSIS pack.
    "cmsis_dsp": r"v[0-9]+\.[0-9]+\.[0-9]+",
    "mbedtls": r"mbedtls-[0-9]+\.[0-9]+\.[0-9]+",
    "threadx": r"v[0-9]+\.[0-9]+\.[0-9]+\.[0-9]{6}[a-z]?_rel",
    "fatfs": r"r[0-9]+\.[0-9]+_stm32cube_[0-9]{8}",
    "lwip": r"STABLE-[0-9]+_[0-9]+_[0-9]+_RELEASE",
}


def latest(identifier, names):
    """Rank only recognized release forms, including ThreadX hotfix letters."""
    rule = SERIES.get(identifier, RELEASE)
    candidates = (name for name in names if re.fullmatch(rule, name))
    return max(candidates, default=None, key=lambda name: (
        tuple(map(int, re.findall(r"[0-9]+", name))), name))


def tags(output):
    """Resolve annotated tags by their peeled object, in either line order."""
    direct, peeled = {}, {}
    for line in output.splitlines():
        match = re.fullmatch(r"([a-f0-9]{40})\trefs/tags/([^\s^]+)(\^\{\})?", line)
        if not match:
            raise ValueError("Unexpected Git tag advertisement")
        target = peeled if match[3] else direct
        if match[2] in target:
            raise ValueError("Duplicate Git tag")
        target[match[2]] = match[1]
    if peeled.keys() - direct.keys():
        raise ValueError("Missing annotated tag")
    return direct | peeled


def remote(url):
    try:
        result = checkout.git(ROOT, "-c", "credential.interactive=never",
                              "ls-remote", "--tags", url)
        return tags(result.stdout)
    except ValueError:
        # Preserve every other observation, without exporting Git diagnostics.
        return None


def status(refs, tag, commit):
    if not tag:
        return None
    if refs is None:
        return "unavailable"
    if tag not in refs:
        return "missing"
    return "match" if refs[tag] == commit else "mismatch"


def identity(item, pin, revision, mirror):
    return {
        "path": item.path, "gitlink": pin,
        "upstream": item.upstream_url, "mirror": item.fetch_url,
        "pin_status": status(mirror, "nexus/pins/" + pin, pin),
        "revision": revision, "revision_status": status(mirror, revision, pin),
    }


def observe(item, pin, revision, remotes):
    upstream, mirror = remotes[item.upstream_url], remotes[item.fetch_url]
    name = latest(item.identifier, upstream or {})
    commit = upstream[name] if name else None
    return {
        **identity(item, pin, revision, mirror),
        "latest_tag": name, "latest_commit": commit,
        "upstream_status": ("unavailable" if upstream is None else
                            "no_release" if not name else
                            "match" if pin == commit else "different"),
        "mirror_status": status(mirror, name, commit),
    }


def read(base, path):
    return json.loads(checkout.git(ROOT, "show", base + ":" + path).stdout)


def tls(base, forks):
    """Observe the nested mirrors once each from the selected TLS lock."""
    parent = catalogue.dependency("mbedtls")
    selected = read(base, parent.source_lock)["repositories"]
    result = {}
    for item in catalogue.children(parent.path):
        key = item.identifier
        revision = forks[key]["tag"] if key in forks else None
        result[key] = identity(item, selected[key]["commit"], revision,
                               remote(item.fetch_url))
    return result


def cubes(base):
    """Read each ST suite from its committed driver and USB source locks."""
    result = {}
    for item in catalogue.ALL_SOURCE_DEPENDENCIES:
        if not re.fullmatch(r"stm32(?:[a-z][0-9]_hal|_usb_(device|host))",
                            item.identifier):
            continue
        pair = read(base, item.source_lock)["pairing"]
        if not re.fullmatch(r"https://github\.com/STMicroelectronics/"
                            r"STM32Cube[A-Z][0-9]\.git", pair["repository"]):
            raise ValueError("Unexpected Cube source")
        result[item.identifier] = pair
        if item.identifier.endswith("_hal"):
            device = catalogue.upstream_dependency(pair["cmsis_repository"])
            result[device.identifier] = pair
    return result


def collect(links, forks, suites):
    items = catalogue.ALL_SOURCE_DEPENDENCIES
    urls = {url for item in items for url in (item.upstream_url, item.fetch_url)}
    urls.update(pair["repository"] for pair in suites.values())
    with ThreadPoolExecutor(max_workers=6) as pool:
        remotes = dict(zip(urls, pool.map(remote, urls)))
    rows = {}
    for item in items:
        key = item.identifier
        revision = forks[key]["tag"] if key in forks else None
        row = observe(item, links[item.path], revision, remotes)
        if key in suites:
            pair = suites[key]
            refs = remotes[pair["repository"]]
            name = latest("cube", refs or {})
            row["cube"] = {**pair, "latest_tag": name,
                           "latest_commit": refs[name] if name else None,
                           "release_status": status(refs, pair["release"],
                                                    pair["commit"])}
        rows[key] = row
    return rows


def failures(rows):
    """Report absent new releases separately from broken existing pins."""
    return [key for key, row in rows.items()
            if row.get("upstream_status") == "unavailable"
            or row.get("mirror_status") == "mismatch"
            or row["pin_status"] != "match"
            or row["revision_status"] not in (None, "match")
            or ("cube" in row and row["cube"]["release_status"] != "match")]


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--online", action="store_true", required=True,
                        help="Read public tag references without fetching objects")
    parser.parse_args()
    base = checkout.git(ROOT, "rev-parse", "HEAD").stdout.strip()
    links = checkout.gitlinks(ROOT, None)
    if checkout.git(ROOT, "rev-parse", "HEAD").stdout.strip() != base:
        raise ValueError("Source revision changed while reading Gitlinks")
    forks = read(base, "dependencies/reviews/revisions.json")["forks"]
    rows = collect(links, forks, cubes(base))
    nested = tls(base, forks)
    failed = failures(rows | nested)
    print(json.dumps({"commit": base, "failures": failed, "sources": rows,
                      "nested": nested,
                      "observed_at": datetime.now(timezone.utc).isoformat()},
                     indent=2))
    return int(bool(failed))


if __name__ == "__main__":
    raise SystemExit(main())
