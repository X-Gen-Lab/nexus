"""Verify only explicitly selected locked ST USB middleware sources."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.configure.metadata import fields, parse_json  # noqa: E402
from tools.maintenance import cmsis_device_lock, source_catalogue  # noqa: E402

REVIEWED = {
    "device": ("2.11.6", "2df324bd60d4b0bb27404fd70b1c089b467f0e09",
               "6493612a277fec5adc045e1577a805737fcca09a",
               "52b96a3a6e297db29d3d4cb1b404af361c052c3ef75d43419e9ee76218ee94cb"),
    "host": ("3.5.5", "d013fac0f8b97e8316a79ef946a7dbab4ef4431d",
             "615336756bb71ccffce3f9ab3d70e42f01c07b80",
             "716b0f75179da09f61e4b2eeeaee6a19570375a65e4a78e730829240c112916b"),
}


def read_lock(root, role):
    """Read one already locked source declaration."""
    return parse_json(cmsis_device_lock.stable_snapshot(
        Path(root) / ("dependencies/stm32-usb-" + role + ".lock.json"))[0])


def verify(root, role, *, source_sdk=False):
    """Return the selected exact source identity after full byte admission."""
    if role not in REVIEWED:
        raise ValueError("ST USB requires an exact device or host role")
    root = Path(root).resolve()
    item = source_catalogue.dependency("stm32_usb_" + role)
    source = root / item.path
    version, commit, tree, mapping_hash = REVIEWED[role]
    lock = read_lock(root, role)
    fields(lock, {"schema", "name", "version", "commit", "tree", "upstream_url",
                  "fetch_url", "path", "license", "admission", "pairing", "files"},
           "ST USB source lock")
    if (type(lock["schema"]) is not int or lock["schema"] != 1 or
            lock["name"] != item.identifier or lock["version"] != version or
            lock["commit"] != commit or lock["tree"] != tree or
            lock["upstream_url"] != item.upstream_url or
            lock["fetch_url"] != item.fetch_url or lock["path"] != item.path or
            lock["license"] != "LicenseRef-ST-SLA0044" or
            lock["admission"] != "organization_gitlink"):
        raise ValueError("ST USB requires its exact reviewed source identity")
    mapping = json.dumps(lock["files"], sort_keys=True, separators=(",", ":"))
    if hashlib.sha256(mapping.encode()).hexdigest() != mapping_hash:
        raise ValueError("ST USB source file map differs from the reviewed lock")
    hal_lock = root / "dependencies/stm32f4-hal.lock.json"
    hal, hal_identity = cmsis_device_lock.stable_snapshot(hal_lock)
    if lock["pairing"] != parse_json(hal)["pairing"]:
        raise ValueError("ST USB requires its exact official CubeF4 pairing")
    if source.is_symlink() or source.resolve() != source or not source.is_dir():
        raise ValueError("ST USB sources require a canonical regular directory")
    if source_sdk:
        if (source / ".git").exists() or (source / ".git").is_symlink():
            raise ValueError("Packaged ST USB cannot contain Git metadata")
    else:
        cmsis_device_lock.verify_git(source, {"commit": commit},
                                      {"origin": item.upstream_url})
    inputs = [str(root / item.source_lock), str(hal_lock), str(Path(__file__).resolve())]
    identities = [(hal_lock, hal_identity)]
    for name, expected in sorted(lock["files"].items()):
        path = source / name
        raw, identity = cmsis_device_lock.stable_snapshot(path)
        if hashlib.sha256(raw).hexdigest() != expected:
            raise ValueError("ST USB source bytes differ from lock: " + name)
        identities.append((path, identity))
        inputs.append(str(path))
    if not source_sdk:
        cmsis_device_lock.verify_git(source, {"commit": commit},
                                      {"origin": item.upstream_url})
    for path, before in identities:
        _, after = cmsis_device_lock.stable_snapshot(path)
        if before != after:
            raise ValueError("ST USB source changed during admission")
    return {"role": role, "version": version, "commit": commit, "tree": tree,
            "configure_inputs": inputs}


def main(argv=None, *, verify_sdk):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--role", choices=tuple(REVIEWED), required=True)
    arguments = parser.parse_args(argv)
    try:
        manifest_path = arguments.root / ".nexus-source-sdk.json"
        packaged = manifest_path.exists() or manifest_path.is_symlink()
        if packaged:
            manifest = verify_sdk(arguments.root)
            path = "vendors/st/usb_" + arguments.role
            records = [record for record in manifest["dependencies"]
                       if record["path"] == path]
            if len(records) != 1 or (records[0]["commit"], records[0]["tree"]) != (
                    REVIEWED[arguments.role][1], REVIEWED[arguments.role][2]):
                raise ValueError("Source SDK lacks the selected exact ST USB source")
        result = verify(arguments.root, arguments.role, source_sdk=packaged)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    from tools.configure.sdk import verify_sdk_package
    raise SystemExit(main(verify_sdk=verify_sdk_package))
