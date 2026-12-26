#!/usr/bin/env python3
"""Tests of tools/check-cves.py without a network: a small repo of its own and
recorded, trimmed answers (tools/check-cves-answers/).

    python3 tools/test-check-cves.py
"""

import contextlib
import datetime
import importlib.util
import io
import json
import os
import tempfile
import unittest
import urllib.error
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location("check_cves", os.path.join(HERE, "check-cves.py"))
cc = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(cc)

TODAY = datetime.date(2026, 12, 26)
CPIO = "busybox | CVE-2023-39810 | 2036-12-31 | cpio is not built"
ASH = "busybox | CVE-2026-38755 | 2027-03-26 | only who runs a shell already"
NONE = {"format": "NVD_CVE", "resultsPerPage": 0, "startIndex": 0, "totalResults": 0, "vulnerabilities": []}


def recorded(name):
    with open(os.path.join(HERE, "check-cves-answers", name), "rb") as f:
        return f.read()


def http_error(code):
    return urllib.error.HTTPError("https://x.invalid", code, "refused", None, None)


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = tmp.name
        self.write("fw/sources", "# c\nbusybox-1.38.0.tar.bz2 0 https://x\nyash-2.62.tar.xz 0 https://x\n")
        self.write("fw/build/toolchain.sources", "gcc-9.4.0.tar.xz 0 https://x\nmusl-1.2.6.tar.gz 0 https://x\n")
        self.table = [
            "busybox busybox index:https://busybox.net/downloads/",
            "yash - github:magicant/yash",
            "musl musl anitya:11688",
        ]
        self.accepted = [CPIO, ASH]
        self.write("fw/busybox/ash.patch", "BusyBox ash: CVE-2026-38754, a read\n\nnot CVE-2026-38755\n")
        # URL part: the answer, an exception, or a list of them, one a request
        self.answers = {
            "busybox&": recorded("nvd-busybox.json"),
            "busybox:1.38.0": recorded("nvd-busybox.json"),
            "musl&": {**json.loads(recorded("nvd-busybox.json"))},
            "musl:1.2.6": NONE,
            "yash/security-advisories": [[]],
            "yash/releases/latest": recorded("github-release.json"),
            "release-monitoring.org": recorded("anitya-musl.json"),
            "busybox.net": recorded("index-busybox.html"),
        }
        self.requests = []

    def write(self, name, text):
        path = os.path.join(self.root, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)

    def http_get(self, url, token=None):
        self.requests.append((url, token))
        key = next(k for k in self.answers if k in url)
        answer = self.answers[key]
        if isinstance(answer, list):
            answer = answer.pop(0) if len(answer) > 1 else answer[0]
        if isinstance(answer, Exception):
            raise answer
        return answer if isinstance(answer, bytes) else json.dumps(answer).encode()

    def run_check(self, env=None):
        self.write("fw/cve/components", "\n".join(self.table) + "\n")
        self.write("fw/cve/accepted", "# c\n" + "\n".join(self.accepted) + "\n")
        self.sleeps = []
        with (
            mock.patch.object(cc, "http_get", self.http_get),
            mock.patch.object(cc.time, "sleep", self.sleeps.append),
            mock.patch.dict(os.environ, env or {}, clear=True),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            return cc.check(self.root, TODAY)

    def assert_clean(self, report):
        self.assertEqual((report.found, report.unchecked, report.status()), ([], [], 0))

    def assert_found(self, report, *parts):
        self.assertEqual(report.status(), 1)
        self.assertEqual((len(report.found), report.unchecked), (1, []), report.found)
        for part in parts:
            self.assertIn(part, report.found[0])

    def assert_unchecked(self, report, *parts):
        self.assertEqual((report.status(), report.found), (3, []))
        self.assertEqual(len(report.unchecked), 1, report.unchecked)
        for part in parts:
            self.assertIn(part, report.unchecked[0])
        self.assertIn("COULD NOT CHECK", report.text())

    def test_accepted_and_patched(self):
        report = self.run_check()
        self.assert_clean(report)
        self.assertIn("busybox 1.38.0: 3 listed, 2 accepted, 1 patched", report.ok)
        self.assertEqual(report.warnings, [])

    def test_found(self):
        self.accepted.remove(ASH)
        report = self.run_check()
        self.assert_found(report, "CVE-2026-38755", "(HIGH)", "evalcommand", "nvd.nist.gov/vuln/detail/CVE-2026-38755")

    def test_found_without_the_patch(self):
        os.remove(os.path.join(self.root, "fw/busybox/ash.patch"))
        self.assert_found(self.run_check(), "CVE-2026-38754")

    def test_expired(self):
        self.accepted[1] = ASH.replace("2027-03-26", "2026-12-25")
        self.assert_found(self.run_check(), "accepted only until 2026-12-25", "CVE-2026-38755")

    def test_last_day_still_accepted(self):
        self.accepted[1] = ASH.replace("2027-03-26", "2026-12-26")
        self.assert_clean(self.run_check())

    def test_stale(self):
        self.accepted.append("musl | CVE-2015-1817 | 2036-12-31 | fixed in 1.1.8")
        self.assert_found(self.run_check(), "CVE-2015-1817", "no longer listed", "remove")

    def test_accepted_though_patched(self):
        self.accepted.append("busybox | CVE-2026-38754 | 2036-12-31 | x")
        self.assert_found(self.run_check(), "fw/busybox/ash.patch fixes it")

    def test_accepted_for_another_component(self):
        self.accepted.append("zlib | CVE-2015-1817 | 2036-12-31 | x")
        self.assert_found(self.run_check(), "not shipped")

    def test_unmapped(self):
        self.table.pop(1)
        self.assert_found(self.run_check(), "yash: shipped, but has no line")

    def test_mapped_but_not_shipped(self):
        self.table.append("zlib zlib index:https://zlib.invalid/")
        self.assert_found(self.run_check(), "zlib", "not shipped")

    def test_bad_files(self):
        for lines, line in (
            (self.table, "zlib - index:https://zlib.invalid/"),
            (self.table, "yash - github:magicant/yash"),
            (self.accepted, ASH),
            (self.accepted, "busybox | CVE-2026-1 | 2036-12-31 | x"),
            (self.accepted, "busybox | CVE-2026-11111 | 2036-02-31 | x"),
            (self.accepted, "busybox | CVE-2026-11111 | 2036-12-31 |"),
        ):
            with self.subTest(line=line):
                lines.append(line)
                self.assert_found(self.run_check())
                lines.pop()

    def test_down(self):
        self.answers["busybox:1.38.0"] = urllib.error.URLError("no route")
        self.assert_unchecked(self.run_check(), "busybox 1.38.0: CVEs", "no route")
        self.assertEqual([s for s in self.sleeps if s in cc.BACKOFF], list(cc.BACKOFF))

    def test_down_and_found(self):
        self.accepted.remove(ASH)
        self.answers["yash/security-advisories"] = http_error(503)
        report = self.run_check()
        self.assertEqual((report.status(), len(report.found), len(report.unchecked)), (1, 1, 1))
        self.assertIn("COULD NOT BE CHECKED", report.text())

    def test_rate_limited_then_answered(self):
        self.answers["busybox:1.38.0"] = [http_error(429), recorded("nvd-busybox.json")]
        self.assert_clean(self.run_check())

    def test_nvd_rate(self):
        self.run_check()
        self.assertGreater(max(self.sleeps), 5)

    def test_malformed(self):
        good = json.loads(recorded("nvd-busybox.json"))
        entry = good["vulnerabilities"][0]
        for name, bad in {
            "not JSON": b"<html>busy</html>",
            "not an object": b"[]",
            "no entries": {"format": "NVD_CVE"},
            "count": {**good, "resultsPerPage": 2},
            "empty page": {**NONE, "totalResults": 3},
            "wrong page": {**good, "startIndex": 1},
            "no id": {**good, "vulnerabilities": [{"cve": {}}] * 3},
            "twice": {**good, "vulnerabilities": [entry] * 3},
        }.items():
            with self.subTest(name):
                self.answers["busybox:1.38.0"] = bad
                self.assert_unchecked(self.run_check(), "busybox 1.38.0: CVEs")

    def test_product_unknown_to_nvd(self):
        self.answers["musl&"] = NONE
        self.assert_unchecked(self.run_check(), "wrong product")

    def test_pages(self):
        good = json.loads(recorded("nvd-busybox.json"))
        pages = [good["vulnerabilities"][:2], good["vulnerabilities"][2:]]
        self.answers = {
            "busybox:1.38.0&startIndex=0": {**good, "resultsPerPage": 2, "vulnerabilities": pages[0]},
            "busybox:1.38.0&startIndex=2": {
                **good,
                "startIndex": 2,
                "resultsPerPage": 1,
                "vulnerabilities": pages[1],
            },
            **self.answers,
        }
        report = self.run_check()
        self.assert_clean(report)
        self.assertIn("busybox 1.38.0: 3 listed, 2 accepted, 1 patched", report.ok)

    def test_github_advisory(self):
        self.answers["yash/security-advisories"] = recorded("github-advisories.json")
        ghsa = json.loads(recorded("github-advisories.json"))[0]["ghsa_id"]
        self.assert_found(self.run_check(), "yash 2.62", ghsa, "github.com/magicant/yash/security/advisories/")
        self.accepted.append(f"yash | {ghsa} | 2036-12-31 | x")
        self.assert_clean(self.run_check())

    def test_github_malformed(self):
        for bad in ({"message": "?"}, [[{"ghsa_id": "x"}]], [[{}] * cc.GITHUB_PAGE]):
            with self.subTest(bad=str(bad)[:40]):
                self.answers["yash/security-advisories"] = bad
                self.assert_unchecked(self.run_check(), "yash 2.62: CVEs")

    def test_github_token(self):
        self.answers["yash/security-advisories"] = [http_error(403), []]
        self.assert_clean(self.run_check({"GITHUB_TOKEN": "t"}))
        with_token = [url for url, token in self.requests if token]
        self.assertTrue(with_token)
        self.assertTrue(all(url.startswith("https://api.github.com/") for url in with_token), with_token)
        self.assertIsNone(next(t for url, t in self.requests if "api.github.com" in url))

    def test_newer_release(self):
        self.answers["busybox.net"] = recorded("index-busybox.html") + b'<a href="busybox-1.100.0.tar.bz2">'
        report = self.run_check()
        self.assert_clean(report)
        self.assertEqual(len(report.warnings), 1)
        self.assertIn("busybox 1.38.0: 1.100.0 is out: https://busybox.net/downloads/", report.warnings[0])

    def test_release_page_odd(self):
        for bad in (b"<html></html>", b"busybox-1.37.0.tar.bz2"):
            with self.subTest(bad=bad):
                self.answers["busybox.net"] = bad
                self.assert_unchecked(self.run_check(), "newest release")

    def test_outside_text_stays_text(self):
        good = json.loads(recorded("nvd-busybox.json"))
        good["vulnerabilities"][2]["cve"]["descriptions"][0]["value"] = "a\n::error::b\x1b[1m <img> [x](y)"
        self.answers["busybox:1.38.0"] = good
        self.accepted = []
        report = self.run_check()
        self.assertNotIn("\n::error", report.text())
        self.assertNotIn("\x1b", report.text())
        self.assertNotIn("<img>", report.markdown())
        self.assertNotIn("[x](y)", report.markdown())


if __name__ == "__main__":
    unittest.main()
