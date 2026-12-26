#!/usr/bin/env python3
"""Check that every relative link in the repo's Markdown resolves, and every
doc named in another file.

For each tracked *.md file: every inline link `[text](target)` and every
reference definition `[label]: target` that is not a URL (http:, https:,
mailto:) must name a tracked file or directory, relative to the linking
file, and a `#anchor` on a Markdown target (or on the file itself) must be
one of that file's headings, slugged as GitHub does. An empty target fails.
Code spans and fenced code blocks are skipped.

For each other tracked text file (sources, scripts, patches, workflows, the
MIB): a path to a Markdown file under docs/, in a comment or a string, must
name a tracked file.

    python3 tools/check-links.py        (from anywhere in the repo)

Exit 0 when every link and path resolves, 1 otherwise (one line for each
broken one).
"""

import os
import re
import subprocess
import sys

FENCE = re.compile(r"^\s*(```|~~~)")
HEADING = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
CODE_SPAN = re.compile(r"(?<!`)(`+)(?!`)(.+?)(?<!`)\1(?!`)", re.S)
INLINE = re.compile(r"!?\[(?:[^\[\]]|\[[^\[\]]*\])*\]\(\s*<?([^)\s>]*)>?(?:\s+\"[^\"]*\")?\s*\)")
REFDEF = re.compile(r"^\s{0,3}\[[^\]]+\]:\s*<?(\S+?)>?(?:\s+.*)?$")
DOC_PATH = re.compile(r"(?<![\w-])docs/[\w./-]*?\.md\b")
EXTERNAL = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*:")


def slug(text):
    """GitHub's heading anchor: drop markup, lowercase, keep letters, digits,
    '_', '-' and spaces, spaces to '-'."""
    text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)  # links: their text
    text = text.replace("`", "")
    text = re.sub(r"<[^>]+>", "", text)
    text = text.lower()
    text = "".join(c for c in text if c.isalnum() or c in "_- ")
    return text.replace(" ", "-")


def scan(path):
    """The file's anchors and its links (line, target), code excluded. A link
    or a code span may wrap onto the next line, but not past a blank one."""
    anchors, links, seen = set(), [], {}
    fenced = False
    para = []

    def end_para(last):
        text = CODE_SPAN.sub(lambda m: "\n" * m.group().count("\n"), "".join(para))
        first = last - len(para) + 1
        links.extend((first + text.count("\n", 0, m.start(1)), m.group(1))
                     for m in INLINE.finditer(text))
        para.clear()

    n = 0
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            if FENCE.match(line):
                fenced = not fenced
                end_para(n - 1)
                continue
            if fenced:
                continue
            if not line.strip():
                end_para(n - 1)
                continue
            para.append(line)
            m = HEADING.match(line)
            if m:
                base = slug(m.group(2))
                k = seen.get(base, 0)
                seen[base] = k + 1
                anchors.add(base if k == 0 else f"{base}-{k}")
            for a in re.findall(r"<a\s+(?:name|id)=\"([^\"]+)\"", line):
                anchors.add(a)
            text = CODE_SPAN.sub("", line)
            m = REFDEF.match(text)
            if m:
                links.append((n, m.group(1)))
    end_para(n)
    return anchors, sorted(links)


def doc_paths(path):
    """The docs/ Markdown files a text file names (line, path)."""
    try:
        with open(path, encoding="utf-8") as f:
            return [(n, p) for n, line in enumerate(f, 1) for p in DOC_PATH.findall(line)]
    except UnicodeDecodeError:  # a binary: fuzz seeds
        return []


def main():
    root = subprocess.run(["git", "rev-parse", "--show-toplevel"], check=True,
                          capture_output=True, text=True).stdout.strip()
    os.chdir(root)
    files = subprocess.run(["git", "ls-files", "-z"], check=True,
                           capture_output=True, text=True).stdout.split("\0")
    tracked = {f for f in files if f}
    dirs = set()
    for f in tracked:
        d = os.path.dirname(f)
        while d and d not in dirs:
            dirs.add(d)
            d = os.path.dirname(d)
    md = sorted(f for f in tracked if f.endswith(".md") and os.path.isfile(f))

    cache = {}

    def anchors_of(path):
        if path not in cache:
            cache[path] = scan(path)
        return cache[path][0]

    bad = 0
    count = 0
    for src in md:
        anchors_of(src)
        for n, target in cache[src][1]:
            if EXTERNAL.match(target):
                continue
            count += 1
            if not target:
                print(f"{src}:{n}: a link without a target")
                bad += 1
                continue
            ref, _, anchor = target.partition("#")
            if ref:
                dest = os.path.normpath(os.path.join(os.path.dirname(src), ref))
                if dest not in tracked and dest not in dirs:
                    print(f"{src}:{n}: {target}: no such file in the repo")
                    bad += 1
                    continue
            else:
                dest = src
            if anchor and dest.endswith(".md") and dest in tracked:
                if anchor not in anchors_of(dest):
                    print(f"{src}:{n}: {target}: no heading #{anchor} in {dest}")
                    bad += 1
    named = 0
    for src in sorted(tracked - set(md)):
        if not os.path.isfile(src):
            continue
        for n, target in doc_paths(src):
            named += 1
            if target not in tracked:
                print(f"{src}:{n}: {target}: no such file in the repo")
                bad += 1
    if bad:
        print(f"check-links: {bad} broken of {count} relative links and {named} doc paths",
              file=sys.stderr)
        return 1
    print(f"check-links: {count} relative links in {len(md)} files and {named} doc paths ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
