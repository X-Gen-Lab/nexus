"""The optional version review reads public tags without changing a checkout."""
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

import yaml

from tools.maintenance import source_catalogue as catalogue


ROOT = Path(__file__).resolve().parents[3]
SHA = "a" * 40
OTHER = "b" * 40


class UpstreamReportTests(unittest.TestCase):
    def test_network_requires_an_explicit_opt_in(self):
        result = subprocess.run(
            [sys.executable, "-B", "-m", "tools.maintenance.upstream_report"],
            cwd=ROOT, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("--online", result.stderr)
        self.assertFalse(result.stdout)

    def test_abbreviations_do_not_enable_network_access(self):
        from tools.maintenance import upstream_report as report

        with patch.object(sys, "argv", ["review", "--on"]), \
                patch.object(report.checkout, "git") as git, \
                patch.object(sys, "stderr"):
            with self.assertRaises(SystemExit) as error:
                report.main()
            self.assertEqual(error.exception.code, 2)
            git.assert_not_called()

    def test_only_manual_and_monthly_read_only_events(self):
        path = ROOT / ".github/workflows/dependency-review.yml"
        self.assertTrue(path.is_file(), "Missing monthly source observation")
        data = yaml.load(path.read_bytes(), Loader=yaml.BaseLoader)
        self.assertEqual(set(data["on"]), {"workflow_dispatch", "schedule"})
        self.assertRegex(data["on"]["schedule"][0]["cron"],
                         r"^\d+ \d+ 1 \* \*$")
        self.assertEqual(data["permissions"], {"contents": "read"})
        job, = data["jobs"].values()
        self.assertNotIn("permissions", job)
        steps = job["steps"]
        run, = [s["run"] for s in steps if "run" in s]
        self.assertIn("tools.maintenance.upstream_report --online", run)
        self.assertEqual(steps[0]["with"]["persist-credentials"], "false")
        self.assertIn("actions/upload-artifact@", steps[-1]["uses"])

    def test_compare_release_lines_by_number_not_display_order(self):
        from tools.maintenance import upstream_report as report

        cases = {
            "freertos": ("V11.10.0", "V11.9.0", "V202110.00-SMP"),
            "canopen": ("v4.1", "v1.3", "v5.0-rc1"),
            "cmsis_dsp": ("v1.18.0", "5.9.0", "v1.19.0-dev"),
            "mbedtls": ("mbedtls-4.3.0", "mbedos-2016q1-oob3", "v9.0.0"),
            "threadx": ("v6.5.2.202603b_rel", "v6.5.2.202603_rel",
                        "v6.5.2.202603a_rel", "v6.5.3.202604_pre"),
            "lwip": ("STABLE-2_2_1_RELEASE", "STABLE-2_3_0_RC1"),
            "fatfs": ("r0.16_stm32cube_20261120", "r0.16_stm32cube_20260904"),
            "mcuboot": ("v2.5.0", "zephyr-v3.3.0-snapshot", "v2.5.0-rc2"),
        }
        for identifier, names in cases.items():
            with self.subTest(identifier):
                self.assertEqual(report.latest(identifier, names), names[0])
        self.assertIsNone(report.latest("tomlc99", []))
        self.assertIsNone(report.latest("cmsis_core", ["v6.4.1-dev"]))

    def test_peel_annotated_tags_and_reject_broken_advertisements(self):
        from tools.maintenance import upstream_report as report

        raw = OTHER + "\trefs/tags/v1.0\n"
        peeled = SHA + "\trefs/tags/v1.0^{}\n"
        self.assertEqual(report.tags(peeled + raw), {"v1.0": SHA})
        self.assertEqual(report.tags(raw), {"v1.0": OTHER})
        for data in (raw + raw, peeled, "?\trefs/tags/v1.0\n"):
            with self.subTest(data), self.assertRaises(ValueError):
                report.tags(data)

    def test_mirror_drift_and_approved_revisions_are_distinct(self):
        from tools.maintenance import upstream_report as report

        item = catalogue.dependency("googletest")
        tag = "nexus/v1.18.0/r1"
        mirror = {"nexus/pins/" + SHA: SHA, tag: SHA}
        remotes = {item.upstream_url: {"v1.18.0": OTHER},
                   item.fetch_url: mirror}
        row = report.observe(item, SHA, tag, remotes)
        self.assertEqual(row["latest_commit"], OTHER)
        self.assertEqual(row["mirror_status"], "missing")
        self.assertEqual(row["pin_status"], "match")
        self.assertEqual(row["revision_status"], "match")
        mirror.update({"v1.18.0": SHA, tag: OTHER})
        row = report.observe(item, SHA, tag, remotes)
        self.assertEqual(row["mirror_status"], "mismatch")
        self.assertEqual(row["revision_status"], "mismatch")
        del mirror["nexus/pins/" + SHA]
        self.assertEqual(report.observe(item, SHA, tag, remotes)["pin_status"],
                         "missing")

    def test_absent_release_and_failed_network_are_distinct(self):
        from tools.maintenance import upstream_report as report

        item = catalogue.dependency("tomlc99")
        empty = {item.upstream_url: {}, item.fetch_url: {}}
        row = report.observe(item, SHA, None, empty)
        self.assertIsNone(row["latest_tag"])
        self.assertEqual(row["upstream_status"], "no_release")
        empty[item.upstream_url] = None
        self.assertEqual(report.observe(item, SHA, None, empty)
                         ["upstream_status"], "unavailable")

    def test_covers_only_actual_gitlinks_including_suite_pairings(self):
        from tools.maintenance import upstream_report as report

        entries = catalogue.ALL_SOURCE_DEPENDENCIES
        links = {item.path: SHA for item in entries}
        urls = {url for item in entries
                for url in (item.upstream_url, item.fetch_url)}
        with patch.object(report, "remote", return_value={
                "nexus/pins/" + SHA: SHA, "v1.0.0": OTHER}) as query:
            data = report.collect(links, {}, report.cubes("HEAD"))
        self.assertEqual(set(data), {item.identifier for item in entries})
        self.assertTrue(urls.issubset({call.args[0] for call in query.call_args_list}))
        self.assertEqual(data["stm32f4_cmsis"]["cube"],
                         data["stm32_usb_host"]["cube"])
        self.assertEqual(data["stm32f4_hal"]["cube"]["latest_tag"], "v1.0.0")
        self.assertNotIn("cube", data["cmsis_core"])

    def test_tls_mirrors_are_checked_without_an_alias_or_local_clone(self):
        from tools.maintenance import upstream_report as report

        tag = "nexus/tf-psa-crypto-1.3.0/r1"
        lock = {"repositories": {"tf_psa_crypto": {"commit": SHA},
                                 "mbedtls_framework": {"commit": OTHER}}}
        with patch.object(report, "read", return_value=lock), \
                patch.object(report, "remote", return_value={
                    "nexus/pins/" + SHA: SHA, tag: OTHER}) as query:
            rows = report.tls("HEAD", {"tf_psa_crypto": {"tag": tag}})
        self.assertEqual(query.call_count, 2)
        self.assertEqual(rows["tf_psa_crypto"]["pin_status"], "match")
        self.assertEqual(rows["tf_psa_crypto"]["revision_status"], "mismatch")
        self.assertEqual(rows["mbedtls_framework"]["pin_status"], "missing")
        self.assertCountEqual(report.failures(rows),
                              ["tf_psa_crypto", "mbedtls_framework"])

    def test_missing_suite_identity_is_never_a_match(self):
        from tools.maintenance import upstream_report as report

        rows = {"device": {"pin_status": "match", "revision_status": None,
                           "cube": {"release_status": None}}}
        self.assertEqual(report.failures(rows), ["device"])
