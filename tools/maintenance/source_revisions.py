"""Check maintenance-only fork and port reviews without preparing any supplier."""
import hashlib
from pathlib import Path
import re

from tools.configure.metadata import fields, read_json, snapshot
from tools.maintenance.source_catalogue import dependency
from tools.maintenance.source_checkout import git

REVIEW = "dependencies/reviews/revisions.json"
PORTS = {
    "freertos/m7-integer": "os/freertos/patches",
    "freertos/mpu": "os/freertos/mpu/patches",
    "freertos/posix": "tests/integration/kernels/os_freertos_runtime/patches",
    "threadx/linux": "os/threadx/patches",
}


def port_digest(folder, group, revision, source):
    """Bind exact patch bytes and paths to this kernel and port revision."""
    digest = hashlib.sha256(f"{group}/r{revision}\n{source}\n".encode())
    patches = sorted(folder.glob("*.patch"))
    if not patches:
        raise ValueError("Missing port patches: " + group)
    for patch in patches:
        digest.update(patch.name.encode() + b"\0")
        digest.update(bytes.fromhex(snapshot(patch)[1]["sha256"]))
    return digest.hexdigest()


def _record(record, keys):
    common = {"owner", "purpose", "retire_when"}
    fields(record, common | keys, "source revision")
    for key in common:
        if not isinstance(record[key], str) or not record[key].strip():
            raise ValueError("Missing source revision " + key)


def _bases(root):
    """Derive the expected labels from the reviewed sources, including shallow clones."""
    def lock(name):
        return read_json(root / dependency(name).source_lock)

    tls = lock("mbedtls")["repositories"]
    header = "include/task.h"
    data, identity = snapshot(root / dependency("freertos").path / header)
    version = re.search(rb'^#define tskKERNEL_VERSION_NUMBER +"(V[0-9.]+)"', data, re.M)
    if not version or identity["sha256"] != lock("freertos")["files"][header]:
        raise ValueError("Expected a reviewed FreeRTOS kernel version")
    shell = dependency("letter_shell")
    commit = git(root / shell.path, "cat-file", "commit",
                 lock(shell.identifier)["commit"]).stdout.partition("\n\n")[0]
    parent, = re.findall(r"^parent ([0-9a-f]{40})$", commit, re.M)
    return {
        "coremqtt": "v" + lock("coremqtt")["version"],
        "freertos": version[1].decode(),
        "googletest": "v" + lock("googletest")["version"],
        "letter_shell": "snapshot/" + parent,
        "lwip": "STABLE-" + lock("lwip")["version"].replace(".", "_") + "_RELEASE",
        "mbedtls": "mbedtls-" + tls["mbedtls"]["version"],
        "mcuboot": "v" + lock("mcuboot")["version"],
        "tf_psa_crypto": "tf-psa-crypto-" + tls["tf_psa_crypto"]["version"],
    }


def verify(root, review):
    """Keep version selection in existing source locks and gitlinks."""
    fields(review, {"forks", "ports"}, "revision register")
    fields(review["ports"], PORTS, "port groups")
    bases = _bases(root)
    fields(review["forks"], bases, "fork revisions")
    for name, record in review["forks"].items():
        _record(record, {"tag"})
        tag = record["tag"]
        pattern = r"nexus/" + re.escape(bases[name]) + r"/r[1-9][0-9]*"
        if not isinstance(tag, str) or not re.fullmatch(pattern, tag):
            raise ValueError("Invalid fork revision: " + name)
    for group, folder in PORTS.items():
        record = review["ports"][group]
        _record(record, {"revision", "sha256"})
        revision = record["revision"]
        if type(revision) is not int or revision < 1:
            raise ValueError("Invalid port revision: " + group)
        kernel = dependency(group.split("/")[0])
        commit = read_json(root / kernel.source_lock)["commit"]
        expected = port_digest(root / folder, group, revision, commit)
        if record["sha256"] != expected:
            raise ValueError(f"Review {group}/r{revision} against {commit}: {expected}")


if __name__ == "__main__":
    checkout = Path(__file__).resolve().parents[2]
    verify(checkout, read_json(checkout / REVIEW))
