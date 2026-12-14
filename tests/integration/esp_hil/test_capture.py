"""Protocol tests using synthetic input, without hardware access."""

from hashlib import sha256
import io
import json
import tempfile
import unittest
from pathlib import Path

if __package__:
    from . import esp_capture as capture
else:
    import esp_capture as capture


DIGEST = "5" * 64
CONFIG = dict(IDF_TARGET="esp32c3", FREERTOS_NUMBER_OF_CORES=1, ESP_MAIN_TASK_STACK_SIZE=3584)


def frame(phase, time, status=0):
    return f"NXH1 {DIGEST} esp32c3 {phase} {time} 9876 1234 123 200 1 0 {status}\r\n".encode()


START = frame("READY", 1) + frame("ATTACH", 8)
END = frame("DETACH", 9)


class CaptureTests(unittest.TestCase):
    def test_ignore_binary_boot_log(self):
        rows = capture.parse(b"\xff\x00\r\n" + START + END, CONFIG, DIGEST)
        self.assertEqual(rows[1]["stack_unused"], 200)
        self.assertEqual(rows[2]["us"], 9)

    def test_corruption_or_mismatched_context(self):
        for end in (b"", END + END, END[:-1], frame("DETACH", 3),
                    frame("ATTACH", 8) + END, END.replace(b"200 ", b"5000 "),
                    END.replace(b"123 ", b"-1 "), END.replace(b" 1 0 ", b" 1 1 "),
                    END.replace(b"esp32c3", b"esp32"), END.replace(b"555", b"444"),
                    END + frame("RETRY", 10)):
            with self.subTest(end=end), self.assertRaises(ValueError):
                capture.parse(START + end, CONFIG, DIGEST)

    def test_cleanup_recovery_keeps_first_error(self):
        raw = START + frame("DETACH", 10, 7) + frame("RETRY", 100)
        rows = capture.parse(raw, CONFIG, DIGEST)
        self.assertEqual([row["status"] for row in rows], [0, 0, 7, 0])

    def test_preserve_raw_bytes_before_parsing_and_never_overwrite(self):
        with tempfile.TemporaryDirectory() as temp:
            dest = Path(temp) / "trial"
            capture.save(io.BytesIO(b"bad\x00"), dest)
            with self.assertRaises(FileExistsError):
                capture.save(io.BytesIO(START), dest)
            self.assertEqual((dest / "serial.bin").read_bytes(), b"bad\x00")

    def test_bounded_capture(self):
        with tempfile.TemporaryDirectory() as temp:
            dest = Path(temp) / "trial"
            with self.assertRaises(ValueError):
                capture.save(io.BytesIO(b"x" * (capture.LIMIT + 1)), dest)

    def test_image_and_configuration_must_match(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            elf = b"model ELF"
            image = bytearray(208)
            image[32:36] = bytes.fromhex("3254cdab")
            image[176:208] = sha256(elf).digest()
            image.extend(sha256(image).digest())
            (build / "nexus_hil.elf").write_bytes(elf)
            (build / "nexus_hil.bin").write_bytes(image)
            config = build / "config/sdkconfig.json"
            config.parent.mkdir()
            config.write_text(json.dumps(CONFIG))
            plan = build / "esp-idf/nexus/bindings/resolved.json"
            plan.parent.mkdir(parents=True)
            plan.write_text(json.dumps(dict(target="esp32c3", runtime=dict(cores=1),
                                            sdkconfig_sha256=sha256(config.read_bytes()).hexdigest())))
            self.assertEqual(capture.identify(build)[0], CONFIG)
            for path in (config, build / "nexus_hil.elf", build / "nexus_hil.bin"):
                original = path.read_bytes()
                path.write_bytes(original + b" ")
                with self.subTest(path=path), self.assertRaises(ValueError):
                    capture.identify(build)
                path.write_bytes(original)
