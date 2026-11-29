#!/usr/bin/env python3
"""Development-time PDF/A validation against a veraPDF CLI.

This script is *not* part of the runtime and adds no dependency to the build:
it shells out to an already extracted veraPDF distribution (the greenfield CLI
class directory) and validates generated PDFs. Without a veraPDF checkout the
script exits 77 (skipped), so CI without the oracle stays green.

Example:

    python libraries/quirewise-pdf/tools/validate_pdfa.py \
        --quirewise build/quirewise-cli/quirewise.exe \
        --work .tmp/pdfa \
        --verapdf-classes .tmp/verapdf-cli

The inputs are the conformance corpus entries shipped in
`libraries/quirewise-conformance/corpus/ci`.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

CASES = [
    ("docx/basic.docx", "convert", "2b"),
    ("html/basic.html", "convert", "2b"),
    ("pptx/basic.pptx", "convert", "2b"),
    ("epub/basic.epub", "convert", "2b"),
    ("docx/basic.docx", "convert", "1b"),
    ("docx/basic.docx", "convert", "3b"),
]


def run(command: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(command, capture_output=True, text=True,
                          encoding="utf-8", errors="replace")


def validate(verapdf_classes: str, path: pathlib.Path, flavour: str) -> tuple[bool, list[str]]:
    result = run([
        "java", "-cp", verapdf_classes,
        "org.verapdf.apps.GreenfieldCliWrapper",
        "--format", "xml", "--flavour", flavour, str(path),
    ])
    text = result.stdout
    if 'isCompliant="true"' in text:
        return True, []
    messages = []
    for match in re.finditer(
        r'<rule [^>]*clause="([^"]+)"[^>]*status="failed"[^>]*>(.*?)</rule>',
        text, re.S,
    ):
        details = re.findall(r"<errorMessage>(.*?)</errorMessage>", match.group(2), re.S)
        messages.append("%s: %s" % (match.group(1), details[0] if details else ""))
    if not messages:
        messages.append(result.stderr.strip()[:400] or "validator produced no report")
    return False, messages


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--quirewise", required=True)
    parser.add_argument("--work", required=True)
    parser.add_argument("--verapdf-classes", required=True)
    parser.add_argument("--corpus", default="libraries/quirewise-conformance/corpus/ci")
    args = parser.parse_args()

    classes = pathlib.Path(args.verapdf_classes)
    if not classes.is_dir():
        print("SKIP: no veraPDF class directory at %s" % classes)
        return 77
    work = pathlib.Path(args.work)
    work.mkdir(parents=True, exist_ok=True)
    corpus = pathlib.Path(args.corpus)
    failures = 0
    for relative, verb, flavour in CASES:
        source = corpus / relative
        if not source.is_file():
            print("SKIP %s: fixture missing" % relative)
            continue
        target = work / ("%s-%s-%s.pdf" % (
            relative.replace("/", "-").replace(".", "-"), verb, flavour))
        build = run([args.quirewise, "convert", str(source), "--to", "pdf",
                     "--profile", "pdf/a-" + flavour, "-o", str(target),
                     "--overwrite"])
        if build.returncode != 0 or not target.is_file():
            print("FAIL build %s %s: %s" % (relative, flavour,
                                            build.stderr.strip()[:300]))
            failures += 1
            continue
        ok, messages = validate(str(classes), target, flavour)
        print("%s %s -> %s" % ("PASS" if ok else "FAIL", relative, flavour))
        if not ok:
            failures += 1
            for message in messages[:4]:
                print("   " + message[:300])
    if failures:
        print("%d PDF/A case(s) failed" % failures)
        return 1
    print("all PDF/A cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
