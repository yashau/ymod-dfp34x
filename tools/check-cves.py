#!/usr/bin/env python3
"""Check the third-party C programs yMod ships for known CVEs.

    python3 tools/check-cves.py        (from anywhere in the repo)

Asks NVD (and, for a component on GitHub, the repo's security advisories) for
every component in fw/cve/components at the version fw/sources pins. A CVE
passes when fw/cve/accepted has it, not expired, or when a patch the build
applies fixes it: its first line names the CVE. See fw/README.md, "Known CVEs".

Exit 0: nothing open. 1: found: an open CVE, or a list to correct (an expired
entry, one that matches nothing, a component without a mapping). 3: could not
check: a service was down or gave an odd answer, so nothing is known about
that component. A newer upstream release is only a warning.

With GITHUB_STEP_SUMMARY set the result also goes there. GITHUB_TOKEN, if set,
is sent to api.github.com alone, and only once it refuses a request without.
"""

import datetime
import html
import http.client
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

NVD = "https://services.nvd.nist.gov/rest/json/cves/2.0"
NVD_INTERVAL = 6.5  # seconds: 5 requests per 30 s without a key
GITHUB = "https://api.github.com/"
ANITYA = "https://release-monitoring.org/api/v2/versions/?project_id="
BACKOFF = (10, 30, 60, 120)  # seconds between the tries of one request
MAX_BYTES = 64 << 20
GITHUB_PAGE = 100

# In toolchain.sources, but part of every program: static linking.
LINKED = ("musl",)
# Where the build takes patches from (bb_patch in fw/scripts/env.sh).
PATCHES = {"busybox": "fw/busybox"}

SOURCE = re.compile(r"([a-z][a-z0-9-]*?)-(\d[\w.]*?)\.(?:tar\.\w+|tgz)")
VERSION = re.compile(r"\d+(?:\.\d+)*(?:p\d+)?")
CVE = re.compile(r"CVE-\d{4}-\d{4,}")
GHSA = re.compile(r"GHSA(?:-[0-9a-z]{4}){3}")


class Unchecked(Exception):
    """The answer could not be had: not the same as "no CVE"."""


class BadAnswer(Exception):
    """An answer that is not what the service documents."""


class BadConfig(Exception):
    """A mistake in the repo's own files."""


def need(ok, what):
    if not ok:
        raise BadAnswer(what)


def clean(text, limit=160):
    """Outside text as one printable line."""
    text = " ".join("".join(c if c.isprintable() else " " for c in text).split())
    return text if len(text) <= limit else text[: limit - 3] + "..."


def version_key(version):
    return [int(n) for n in re.findall(r"\d+", version)]


# --- the network ---------------------------------------------------------


def http_get(url, token=None):
    request = urllib.request.Request(url, headers={"User-Agent": "check-cves", "Accept": "*/*"})
    if token:  # not sent on to wherever a redirect leads
        request.add_unredirected_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(request, timeout=60) as answer:
        body = answer.read(MAX_BYTES + 1)
    need(len(body) <= MAX_BYTES, "answer too large")
    return body


class Client:
    def __init__(self):
        self.nvd_next = 0.0
        self.github_token = None

    def fetch(self, url, parse):
        """parse(body) of the URL, retried with backoff when the request
        fails or parse() finds the answer odd."""
        for wait in (*BACKOFF, None):
            if url.startswith(NVD):
                time.sleep(max(0.0, self.nvd_next - time.monotonic()))
            try:
                return parse(http_get(url, self.github_token if url.startswith(GITHUB) else None))
            except urllib.error.HTTPError as e:
                error = f"HTTP {e.code}"
                if url.startswith(GITHUB) and e.code in (401, 403, 429):
                    # The rate limit without a token is per address, which CI
                    # runners share. A token that is refused is dropped again.
                    self.github_token = None if self.github_token else os.environ.get("GITHUB_TOKEN")
            except (OSError, ValueError, RecursionError, http.client.HTTPException, BadAnswer) as e:
                error = clean(str(e)) or type(e).__name__
            finally:
                if url.startswith(NVD):
                    self.nvd_next = time.monotonic() + NVD_INTERVAL
            if wait is None:
                raise Unchecked(f"{url}: {error}")
            print(f"  retry in {wait} s: {url}: {error}", file=sys.stderr)
            time.sleep(wait)


def nvd_page(body, start):
    """(CVEs, total) of one page: CVEs as {id: (severity, description)}."""
    page = json.loads(body)
    need(isinstance(page, dict) and page.get("format") == "NVD_CVE", "not an NVD answer")
    total, items = page.get("totalResults"), page.get("vulnerabilities")
    need(type(total) is int and total >= 0, "no totalResults")
    need(isinstance(items, list) and page.get("resultsPerPage") == len(items), "resultsPerPage is not the count")
    need(page.get("startIndex") == start and start + len(items) <= total, "not the page asked for")
    need(items or start == total, "an empty page before the end")
    cves = {}
    for item in items:
        cve = item.get("cve") if isinstance(item, dict) else None
        need(isinstance(cve, dict) and CVE.fullmatch(str(cve.get("id"))), "an entry without a CVE id")
        texts = cve.get("descriptions")
        need(isinstance(texts, list) and all(isinstance(t, dict) for t in texts), f"{cve['id']}: no descriptions")
        text = next((str(t.get("value")) for t in texts if t.get("lang") == "en"), "no description")
        cves[cve["id"]] = (nvd_severity(cve.get("metrics")), clean(text))
    return cves, total


def nvd_severity(metrics):
    """The highest rating by the newest CVSS version; for display only."""
    for name in ("cvssMetricV40", "cvssMetricV31", "cvssMetricV30", "cvssMetricV2"):
        rows = metrics.get(name) if isinstance(metrics, dict) else None
        ratings = []
        for row in rows if isinstance(rows, list) else ():
            data = row.get("cvssData") if isinstance(row, dict) else None
            if isinstance(data, dict) and isinstance(data.get("baseScore"), (int, float)):
                ratings.append((data["baseScore"], str(data.get("baseSeverity") or row.get("baseSeverity"))))
        if ratings:
            return clean(max(ratings)[1], 20)
    return "unrated"


def nvd_cves(client, product, version):
    # OpenSSH's p<n> is the CPE's update field. NVD matches less with it, not
    # more, so it stays out.
    match = f"cpe:2.3:a:*:{product}"
    # A product name NVD doesn't know gives an empty answer, not an error.
    url = f"{NVD}?virtualMatchString={match}&resultsPerPage=1"
    if client.fetch(url, lambda body: nvd_page(body, 0))[1] == 0:
        raise Unchecked(f"NVD has no CVE for any version of '{product}': wrong product in fw/cve/components?")
    match += ":" + re.sub(r"p\d+$", "", version)
    found, start = {}, 0
    while True:
        url = f"{NVD}?virtualMatchString={match}&startIndex={start}"
        cves, total = client.fetch(url, lambda body, start=start: nvd_page(body, start))
        found.update(cves)
        start += len(cves)
        if start >= total:
            break
    if len(found) != total:
        raise Unchecked(f"NVD: {len(found)} CVEs for {match} where it counts {total}")
    return {i: (sev, text, f"https://nvd.nist.gov/vuln/detail/{i}") for i, (sev, text) in found.items()}


def github_advisories(client, repo):
    """Every published advisory, whatever versions it names: that field is
    free text."""

    def parse(body):
        items = json.loads(body)
        need(isinstance(items, list), "not a list of advisories")
        need(len(items) < GITHUB_PAGE, "more advisories than one page")
        found = {}
        for item in items:
            need(isinstance(item, dict) and GHSA.fullmatch(str(item.get("ghsa_id"))), "an advisory without an id")
            i = item["ghsa_id"]
            found[i] = (
                clean(str(item.get("severity") or "unrated"), 20).upper(),
                clean(f"{item.get('cve_id') or 'no CVE'}: {item.get('summary')}"),
                f"https://github.com/{repo}/security/advisories/{i}",
            )
        return found

    return client.fetch(f"{GITHUB}repos/{repo}/security-advisories?per_page={GITHUB_PAGE}", parse)


def newest_release(client, component, releases):
    """(version, link) of the newest release."""
    kind, _, where = releases.partition(":")

    def index(body):
        names = re.findall(re.escape(component) + r"-([\w.]+?)\.(?:tar\.\w+|tgz)\b", body.decode("utf-8", "replace"))
        versions = [v for v in names if VERSION.fullmatch(v)]
        need(versions, f"no {component} release on the page")
        return max(versions, key=version_key), where

    def github(body):
        tag = json.loads(body)
        tag = tag.get("tag_name") if isinstance(tag, dict) else None
        need(isinstance(tag, str) and VERSION.fullmatch(tag.removeprefix("v")), "no version in tag_name")
        return tag.removeprefix("v"), f"https://github.com/{where}/releases/tag/{tag}"

    def anitya(body):
        versions = json.loads(body)
        versions = versions.get("stable_versions") if isinstance(versions, dict) else None
        need(isinstance(versions, list), "no stable_versions")
        versions = [v for v in versions if isinstance(v, str) and VERSION.fullmatch(v)]
        need(versions, "no version in stable_versions")
        return max(versions, key=version_key), f"https://release-monitoring.org/project/{where}/"

    if kind == "index":
        return client.fetch(where, index)
    if kind == "github":
        return client.fetch(f"{GITHUB}repos/{where}/releases/latest", github)
    return client.fetch(ANITYA + where, anitya)


# --- the repo's files ----------------------------------------------------


def lines(root, name):
    with open(os.path.join(root, name), encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            if line.strip() and not line.startswith("#"):
                yield f"{name}:{number}", line.strip()


def read_versions(root):
    """{component: version} of what the image ships."""
    versions = {}
    for name, only in (("fw/sources", None), ("fw/build/toolchain.sources", LINKED)):
        for where, line in lines(root, name):
            m = SOURCE.fullmatch(line.split()[0])
            if only is not None and not (m and m[1] in only):
                continue
            if not m or not VERSION.fullmatch(m[2]):
                raise BadConfig(f"{where}: no component and version in '{line.split()[0]}'")
            if m[1] in versions:
                raise BadConfig(f"{where}: {m[1]} is listed twice")
            versions[m[1]] = m[2]
    for name in LINKED:
        if name not in versions:
            raise BadConfig(f"fw/build/toolchain.sources: no {name}")
    return versions


def read_components(root):
    """{component: (NVD product or None, releases)}"""
    table = {}
    for where, line in lines(root, "fw/cve/components"):
        fields = line.split()
        if len(fields) != 3:
            raise BadConfig(f"{where}: not <component> <NVD product> <releases>")
        name, product, releases = fields
        if name in table:
            raise BadConfig(f"{where}: {name} is listed twice")
        if not re.fullmatch(r"index:https://\S+|github:[\w.-]+/[\w.-]+|anitya:\d+", releases):
            raise BadConfig(f"{where}: unknown releases '{releases}'")
        if product == "-" and not releases.startswith("github:"):
            raise BadConfig(f"{where}: {name} has neither an NVD product nor a GitHub repo: nothing would check it")
        if not re.fullmatch(r"-|[a-z0-9_]+", product):
            raise BadConfig(f"{where}: bad NVD product '{product}'")
        table[name] = (None if product == "-" else product, releases)
    return table


def read_accepted(root):
    """{(component, id): (last day, reason, where)}"""
    accepted = {}
    for where, line in lines(root, "fw/cve/accepted"):
        fields = [f.strip() for f in line.split("|", 3)]
        if len(fields) != 4 or not all(fields):
            raise BadConfig(f"{where}: not <component> | <id> | <expiry> | <reason>")
        name, cve, expiry, reason = fields
        if not (CVE.fullmatch(cve) or GHSA.fullmatch(cve)):
            raise BadConfig(f"{where}: bad id '{cve}'")
        try:
            day = datetime.datetime.strptime(expiry, "%Y-%m-%d").date()
        except ValueError:
            raise BadConfig(f"{where}: bad date '{expiry}'") from None
        if (name, cve) in accepted:
            raise BadConfig(f"{where}: {name} {cve} is listed twice")
        accepted[name, cve] = (day, reason, where)
    return accepted


def read_patched(root):
    """{(component, id): patch} for the CVEs the first lines of patches name."""
    patched = {}
    for component, directory in PATCHES.items():
        for name in sorted(os.listdir(os.path.join(root, directory))):
            if name.endswith(".patch"):
                with open(os.path.join(root, directory, name), encoding="utf-8") as f:
                    for cve in CVE.findall(f.readline()):
                        patched[component, cve] = f"{directory}/{name}"
    return patched


# --- the check -----------------------------------------------------------


class Report:
    def __init__(self):
        self.found, self.unchecked, self.warnings, self.ok = [], [], [], []

    def status(self):
        return 1 if self.found else 3 if self.unchecked else 0

    def sections(self):
        verdict = {
            0: "nothing open",
            1: "FOUND" + (" (and part COULD NOT BE CHECKED)" if self.unchecked else ""),
            3: "COULD NOT CHECK (this is not a finding, nor a pass)",
        }[self.status()]
        yield f"Known CVEs: {verdict}", []
        yield "Found", self.found
        yield "Could not check", self.unchecked
        yield "Newer releases (a warning)", self.warnings
        yield "Checked", self.ok

    def text(self):
        out = []
        for title, rows in self.sections():
            if rows or not out:
                out += ["", title, *("  - " + r for r in rows)] if out else [title]
        return "\n".join(out) + "\n"

    def markdown(self):
        out = []
        for title, rows in self.sections():
            if rows or not out:
                out += [("### " if out else "## ") + title, ""]
                out += ["- " + re.sub(r"([\\`*_\[\]|~])", r"\\\1", html.escape(r, quote=False)) for r in rows] + [""]
        return "\n".join(out)


def check(root, today):
    report = Report()
    try:
        versions, table = read_versions(root), read_components(root)
        accepted, patched = read_accepted(root), read_patched(root)
    except BadConfig as e:
        report.found.append(str(e))
        return report
    for name in sorted(versions.keys() - table.keys()):
        report.found.append(f"{name}: shipped, but has no line in fw/cve/components")
    for name in sorted(table.keys() - versions.keys()):
        report.found.append(f"{name}: in fw/cve/components, but not shipped: remove it")
    for (name, cve), (_, _, where) in accepted.items():
        if name not in versions:
            report.found.append(f"{where}: {name} {cve}: accepted for a component that is not shipped: remove it")

    client = Client()
    for name, version in versions.items():
        if name not in table:
            continue
        product, releases = table[name]
        print(f"{name} {version}", file=sys.stderr)
        try:
            cves = nvd_cves(client, product, version) if product else {}
            if releases.startswith("github:"):
                cves.update(github_advisories(client, releases.partition(":")[2]))
        except Unchecked as e:
            report.unchecked.append(f"{name} {version}: CVEs: {e}")
        else:
            judge(report, name, version, cves, accepted, patched, today)
        try:
            newest, link = newest_release(client, name, releases)
            if version_key(newest) < version_key(version):
                raise Unchecked(f"{link}: newest is {newest}, older than ours")
        except Unchecked as e:
            report.unchecked.append(f"{name} {version}: newest release: {e}")
        else:
            if version_key(newest) > version_key(version):
                report.warnings.append(f"{name} {version}: {newest} is out: {link}")
    return report


def judge(report, name, version, cves, accepted, patched, today):
    counts = {"accepted": 0, "patched": 0}
    for cve, (severity, text, link) in sorted(cves.items()):
        what = f"{name} {version}: {cve} ({severity}): {text} {link}"
        entry = accepted.get((name, cve))
        if (name, cve) in patched:
            counts["patched"] += 1
            if entry:
                report.found.append(f"{entry[2]}: {name} {cve}: {patched[name, cve]} fixes it: remove the entry")
        elif not entry:
            report.found.append(what)
        elif today > entry[0]:
            report.found.append(f"{entry[2]}: accepted only until {entry[0]} ({entry[1]}): {what}")
        else:
            counts["accepted"] += 1
    for (component, cve), (_, _, where) in accepted.items():
        if component == name and cve not in cves:
            report.found.append(f"{where}: {name} {cve}: no longer listed for {version}: remove the entry")
    report.ok.append(f"{name} {version}: {len(cves)} listed, {counts['accepted']} accepted, {counts['patched']} patched")


def main():
    if len(sys.argv) != 1:
        print("usage: check-cves.py", file=sys.stderr)
        return 2
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    report = check(root, datetime.datetime.now(datetime.timezone.utc).date())
    print(report.text(), end="")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write(report.markdown())
    return report.status()


if __name__ == "__main__":
    sys.exit(main())
