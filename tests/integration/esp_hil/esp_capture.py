"""Archive NXH1 bytes before decoding. Replay never opens a serial port."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import time


LIMIT = 1024 * 1024
FIELDS = ("us", "free", "largest", "dma_largest", "stack_unused", "cores", "core", "status")
PHASES = ("READY", "ATTACH", "DETACH")


def parse(raw, config, digest):
    """Validate a single boot cycle, preserving failed cleanup attempts."""
    rows = []
    for line in raw.split(b"\n")[:-1]:
        if b"NXH" not in line:
            continue
        words = line.removesuffix(b"\r").split(b" ")
        index = len(rows)
        phase = PHASES[index] if index < len(PHASES) else "RETRY"
        if phase == "RETRY" and not rows[-1]["status"]:
            raise ValueError("Unexpected record after successful detach")
        header = [b"NXH1", digest.encode(), config["IDF_TARGET"].encode(), phase.encode()]
        if words[:4] != header or len(words) != 4 + len(FIELDS):
            raise ValueError(f"Expected NXH1 {phase} for the selected image")
        if not all(word.isdigit() and len(word) <= 20 for word in words[4:]):
            raise ValueError("Invalid unsigned sample")
        values = list(map(int, words[4:]))
        if values[0] >= 2**64 or max(values[1:]) >= 2**32:
            raise ValueError("Sample exceeds target width")
        row = dict(zip(FIELDS, values, strict=True), phase=phase)
        if (row["cores"] != config["FREERTOS_NUMBER_OF_CORES"]
                or row["core"] >= row["cores"]
                or row["stack_unused"] > config["ESP_MAIN_TASK_STACK_SIZE"]
                or (not rows and row["status"])
                or (rows and (row["us"] < rows[-1]["us"] or row["core"] != rows[-1]["core"]))):
            raise ValueError("Invalid owner, clock, status or stack observation")
        rows.append(row)
    if len(rows) < len(PHASES) or b"NXH" in raw.rsplit(b"\n", 1)[-1]:
        raise ValueError("Incomplete NXH1 cycle")
    return rows


def save(stream, dest, *, live=False):
    """Bound the capture window. Retain even malformed or interrupted data."""
    dest.mkdir(mode=0o700)
    deadline = time.monotonic() + 30
    with (dest / "serial.bin").open("xb") as output:
        while not live or time.monotonic() < deadline:
            block = stream.read(min(4096, LIMIT + 1 - output.tell()))
            if not block and not live:
                break
            output.write(block)
            if output.tell() > LIMIT:
                raise ValueError("Exceeded 1 MiB capture limit")


def identify(build):
    """Match the unsigned IDF app descriptor to the local ELF and configuration."""
    artifacts = ("nexus_hil.elf", "nexus_hil.bin", "config/sdkconfig.json",
                 "esp-idf/nexus/bindings/resolved.json")
    elf, image, settings, plan = [(build / name).read_bytes() for name in artifacts]
    config, resolved = json.loads(settings), json.loads(plan)
    if (image[32:36] != bytes.fromhex("3254cdab")
            or image[176:208] != sha256(elf).digest()
            or image[-32:] != sha256(image[:-32]).digest()):
        raise ValueError("Image descriptor, checksum or ELF mismatch")
    if (resolved["target"] != config["IDF_TARGET"]
            or resolved["runtime"]["cores"] != config["FREERTOS_NUMBER_OF_CORES"]
            or resolved["sdkconfig_sha256"] != sha256(settings).hexdigest()):
        raise ValueError("Mismatched assembly and SDK configuration")
    hashes = dict(zip(artifacts, (sha256(data).hexdigest() for data in
                                  (elf, image, settings, plan)), strict=True))
    return config, hashes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--replay", type=Path)
    source.add_argument("--execute-serial", metavar="PORT")
    args = parser.parse_args()
    config, hashes = identify(args.build)
    if args.output.exists():
        raise FileExistsError(args.output)
    if args.replay is not None:
        if not args.replay.is_file():
            parser.error("--replay requires an existing regular file")
        with args.replay.open("rb") as stream:
            save(stream, args.output)
        mode = "replay"
    else:
        import serial

        with serial.Serial(args.execute_serial, config["ESP_CONSOLE_UART_BAUDRATE"],
                           timeout=0.25) as stream:
            save(stream, args.output, live=True)
        mode = "serial"
    raw = (args.output / "serial.bin").read_bytes()
    rows = parse(raw, config, hashes["nexus_hil.elf"])
    report = {
        "mode": mode,
        "physical_qualification": "not_executed" if mode == "replay" else "executed_unqualified",
        "target": config["IDF_TARGET"],
        "sha256": {**hashes, "serial.bin": sha256(raw).hexdigest()},
        "samples": rows,
    }
    with (args.output / "observations.json").open("x", encoding="utf-8") as output:
        json.dump(report, output, indent=2)
        output.write("\n")
    if any(row["status"] for row in rows):
        raise SystemExit("Lifecycle failure recorded. Inspect observations.json")


if __name__ == "__main__":
    main()
