"""Bind wheel resources to the existing compatibility and configuration inputs."""
import hashlib
import json
from pathlib import Path
import shutil
import sys

from setuptools.command.build_py import build_py

# PEP 517 build hooks do not require the project root on sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
try:
    from tools.configure import dependencies, metadata
    from tools.maintenance.source_catalogue import ALL_DEPENDENCIES
finally:
    sys.path.pop(0)


POLICY = metadata.load_policy()
VERSION = POLICY["semantic_version"]
SCHEMAS = ("tools/configure/assembly.schema.json", "tools/configure/soc-package.schema.json")


def inputs():
    common = {name for scope in ("platform", "runtime")
              for name in dependencies.source_names(scope, None, sdk=True)
              if name.endswith(".py")}
    common.update({"tools/dev/dev.py", "tools/dev/build_lock.py", "tools/dev/process.py",
                   "tools/dev/presets.py", "tools/dev/provenance.py", "scripts/validation/junit.py",
                   "tools/measurement/resources.py", "tools/measurement/elf.py",
                   "tools/measurement/artifacts.py", "tools/measurement/build_profile.py",
                   "tools/measurement/build_resources.py",
                   "tools/evidence/common.py", "tools/evidence/identity.py"})
    paired = {"tools/maintenance/" + item.paired_driver_checker + ".py"
              for item in ALL_DEPENDENCIES if item.paired_driver_checker}
    return common | {metadata.POLICY, *SCHEMAS}, paired


class BuildPy(build_py):
    """Ship only the host package and evidence for matching SDK engines."""
    def get_source_files(self):
        common, paired = inputs()
        return [*super().get_source_files(), *sorted(common | paired),
                str(Path(__file__).relative_to(Path.cwd()))]

    def run(self):
        super().run()
        destination = Path(self.build_lib) / "nexus_tooling"
        for schema in SCHEMAS:
            shutil.copyfile(schema, destination / Path(schema).name)
        common, paired = inputs()
        identity = {
            "source_sdk_manifest": POLICY["schemas"]["source_sdk_manifest"],
            "files": {name: hashlib.sha256(Path(name).read_bytes()).hexdigest()
                      for name in sorted(common | paired)},
            "optional": sorted(paired),
        }
        (destination / "sdk-inputs.json").write_text(json.dumps(identity, sort_keys=True))
