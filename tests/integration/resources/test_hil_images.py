"""Real ARM smoke images and synthetic stations. No device is ever operated."""

import copy
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tools.evidence.common import (
    EvidenceError, atomic_json, file_identity, load_json,
)
from tools.evidence.identity import canonical_digest
from tools.hil import acquire, admit, measure, prepare, workloads
from tools.testing.execution.test_hil_images import IMAGES, station_inputs


ROOT = Path(__file__).resolve().parents[3]


class ImageTests(unittest.TestCase):
    def build(self, profile, build):
        project = ROOT / "tests/integration/resources/hil_smoke"
        for command in (
                ["cmake", "-S", str(project), "-B", str(build), "-G", "Ninja",
                 f"-DNexus_DIR={ROOT}/cmake",
                 f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/arm-gcc.cmake",
                 f"-DNEXUS_ASSEMBLY_FILE={ROOT / profile['assembly']}"],
                ["cmake", "--build", str(build), "--target", "hil_smoke",
                 "--parallel", "1"]):
            result = subprocess.run(command, capture_output=True, text=True,
                                    timeout=240, check=False)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return (build / "bin/hil_smoke.elf", build / "nexus/generated/resolved.json",
                build / "bin/hil_smoke.resources.json")

    def test_profiles_bind_real_assembly_elf_and_inspection(self):
        for path in sorted(IMAGES.glob("*.json")):
            with self.subTest(profile=path.stem), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                profile = load_json(path)
                elf, resolved, report = self.build(profile, root / "smoke build")
                selected = load_json(resolved)
                plan = prepare.preparation_plan(profile, selected)
                self.assertEqual(plan["status"], "prepared_unbound")
                self.assertEqual(plan["image"], path.stem)
                self.assertEqual(plan["serial"], profile["serial"])
                protocol = workloads.workload_plan(profile, selected)["cases"][0]
                self.assertEqual(protocol["id"], "station_binding")
                serial = profile["serial"] is not None
                gpio = "status_gpio" in profile
                self.assertEqual("serial_capture" in protocol["instruments"], serial)
                self.assertEqual("logic_analyzer" in protocol["instruments"], gpio)

                station, review = station_inputs(
                    root, profile, file_identity(elf)["sha256"],
                    file_identity(resolved)["sha256"])
                station_path = root / "station.json"
                atomic_json(station_path, station)
                inputs = (station_path, path, elf, resolved, report)
                admission = admit.admit(*inputs)
                self.assertEqual(admission["status"], "ready")
                self.assertEqual(admission["physical_status"], "not_executed")
                self.assertEqual(admission["pcb_revision"], station["pcb_revision"])
                self.assertEqual(admission["image"], path.stem)
                binary = file_identity(elf.with_suffix(".bin"))
                for key in ("size", "sha256"):
                    self.assertEqual(admission["load_image"][key], binary[key])
                operations = ["identify", "flash", "verify_flash", "reset"]
                if gpio:
                    operations.append("gpio")
                if serial:
                    operations.append("serial")
                operations.append("cleanup")
                self.assertEqual(admit.operation_names(admission), operations)
                self.check_plan(root, station, admission, protocol, operations)

                for key in ("elf_sha256", "resolved_sha256"):
                    review_path = root / "review.json"
                    atomic_json(review_path, {**review, key: "0" * 64})
                    station["image_review"] = file_identity(review_path)
                    atomic_json(station_path, station)
                    with self.assertRaisesRegex(EvidenceError, "review"):
                        admit.admit(*inputs)

                if path.stem.startswith("eval_f403"):
                    other = ("eval_f403_led" if serial else "eval_f403_com0")
                    wrong = load_json(IMAGES / (other + ".json"))
                    for prepare_plan in (prepare.preparation_plan,
                                         measure.measurement_plan):
                        with self.assertRaises(EvidenceError):
                            prepare_plan(wrong, selected)
                edited = copy.deepcopy(selected)
                edited["backend"] = "native"
                with self.assertRaises(EvidenceError):
                    prepare.preparation_plan(profile, edited)

    def check_plan(self, root, station, admission, protocol, operations):
        """Check order and preflight. Only synthetic subprocesses may run."""
        tool = file_identity(Path(sys.executable).resolve())
        instrument = station["probe"]["tool"]
        case = {
            "id": "station_binding", "bindings": [],
            "stimulus": "synthetic validator input",
            "instruments": {key: instrument for key in protocol["instruments"]},
            "safety": {key: "synthetic test" for key in protocol["safety"]},
            "raw_observations": {key: "synthetic test" for key in
                                 protocol["raw_observations"]},
            "limits": {"identity_mismatches": {"unit": "count", "maximum": 0}},
        }
        workload = root / "workload.json"
        atomic_json(workload, {
            "schema_version": 1, "kind": "hil_workload",
            "board": admission["board"], "part": admission["part"],
            "cases": [case],
        })
        recipe = {
            "schema_version": 1, "kind": "hil_acquisition_recipe",
            "admission_sha256": canonical_digest(admission),
            "workload": file_identity(workload),
            "station_lock": str(root / "station.lock"),
            "operations": [{
                "name": name, "tool": tool, "inputs": [instrument],
                "arguments": ["{record}", "{session}", "{admission}", "{elf}"],
                "timeout_s": 30, "maximum_output_bytes": 65536,
            } for name in operations],
        }
        recipe_path = root / "recipe.json"
        admission_path = root / "admission.json"
        atomic_json(recipe_path, recipe)
        atomic_json(admission_path, admission)
        plan = acquire.acquisition_plan(recipe_path, admission_path)
        self.assertEqual(plan["physical_status"], "not_executed")
        if admission["image"] == "nucleo_f103rb":
            self.check_capture(root, admission, recipe_path, admission_path)
        recipe["operations"].pop(-2)
        atomic_json(recipe_path, recipe)
        with self.assertRaisesRegex(EvidenceError, "ordered"):
            acquire.acquisition_plan(recipe_path, admission_path)

    def check_capture(self, root, admission, recipe_path, admission_path):
        """Only temporary synthetic adapters run here. No equipment is used."""
        script = root / "synthetic.py"
        script.write_text("""
import hashlib
import json
from pathlib import Path
import sys

path, name, session, admission, elf = sys.argv[1:]
bound = json.loads(Path(admission).read_text())
station = json.loads(Path(bound["station"]["path"]).read_text())
assert station["station_id"] == "synthetic"

def sample(filename, data):
    output = Path(filename).absolute()
    output.write_bytes(data)
    return {"path": str(output), "sha256": hashlib.sha256(data).hexdigest(),
            "size": len(data)}

digest = hashlib.sha256(json.dumps(
    bound, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
facts = {"admission_sha256": digest,
         "trace": sample(name + ".trace", b"synthetic subprocess, no equipment")}
if name == "identify":
    facts.update(part=station["part"], chip_uid=station["chip_uid"],
                 pcb_revision=station["pcb_revision"],
                 probe_serial=station["probe"]["serial"])
if name == "flash":
    facts.update(elf_sha256=bound["elf"]["sha256"])
if name == "verify_flash":
    facts.update(origin=bound["load_image"]["origin"],
                 readback=sample("copy", Path(elf).with_suffix(".bin").read_bytes()))
if name == "reset":
    facts["metrics"] = {"startup_samples": {
        "value": 1, "unit": "count", "raw": facts["trace"]}}
if name == "gpio":
    facts.update(pin="PA5", idle_high=False,
                 edge_us=[100, 500100, 1000100, 1500100, 2000100])
if name == "serial":
    facts.update(status="captured", serial_path=station["serial"]["path"],
                 electrical_mode="ttl_3v3", events=facts["trace"],
                 tx=sample("tx", bytes(range(32))),
                 rx=sample("rx", bytes(range(32))))
if name == "cleanup":
    facts.update(outputs_disconnected=True)
Path(path).write_text(json.dumps({
    "schema_version": 1, "kind": "hil_adapter_observation", "operation": name,
    "session": session, "observations": facts}))
""")
        recipe = load_json(recipe_path)
        for step in recipe["operations"]:
            step["inputs"].append(file_identity(script))
            step["arguments"] = [str(script), "{record}", step["name"],
                                 "{session}", "{admission}", "{elf}"]
        atomic_json(recipe_path, recipe)
        output = root / "temporary synthetic attempt"
        capture = acquire.execute_acquisition(recipe_path, admission_path, output)
        self.assertEqual(capture["status"], "captured", capture)
        self.assertEqual(capture["physical_status"], "executed_unqualified")
        observations = {step["name"]: step["observation"]
                        for step in capture["operations"]}
        sources = {"probe_identity": "identify", "flash_readback": "verify_flash",
                   "reset": "reset", "gpio_level": "gpio", "uart_echo": "serial"}
        raw = {
            "schema_version": 1, "kind": "physical_hil", "status": "passed",
            "capture": file_identity(output / "capture.json"),
            "started_utc": capture["started_utc"],
            "finished_utc": capture["finished_utc"],
            **{key: admission[key] for key in ("station_id", "board", "part", "chip_uid")},
            "admission_sha256": canonical_digest(admission),
            "elf_sha256": admission["elf"]["sha256"],
            "resolved_sha256": admission["resolved"]["sha256"],
            "operations": [{"name": name, "status": "passed", "exit_code": 0,
                            "raw": record} for name, record in observations.items()],
            "tests": [{"name": name, "status": "passed", "executed_cases": 1,
                       "raw": observations[source]} for name, source in sources.items()],
            "metrics": {
                "identity_mismatches": {"value": 0, "unit": "count",
                                        "raw": observations["identify"]},
                "startup_samples": {"value": 1, "unit": "count",
                                    "raw": file_identity(output / "reset.trace")},
            },
        }
        result = admit.validate_raw(raw, admission)
        self.assertEqual(result["executed_tests"], 5)
        # Even byte-identical traces from earlier attempts are not our files.
        previous = root / "previous.trace"
        previous.write_bytes((output / "reset.trace").read_bytes())
        for metric, change in (
                ("startup_samples", {"raw": file_identity(previous)}),
                ("startup_samples", {"raw": observations["serial"]}),
                ("startup_samples", {"value": 2}),
                ("identity_mismatches", {"raw": observations["reset"]})):
            invalid = copy.deepcopy(raw)
            invalid["metrics"][metric].update(change)
            with self.subTest(metric=metric, change=change), self.assertRaisesRegex(
                    EvidenceError, "metric"):
                admit.validate_raw(invalid, admission)
        raw["tests"][0]["raw"] = observations["serial"]
        with self.assertRaisesRegex(EvidenceError, "observation"):
            admit.validate_raw(raw, admission)
