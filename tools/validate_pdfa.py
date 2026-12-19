#!/usr/bin/env python3
"""Development-time PDF/A validation against a veraPDF CLI.

This script is *not* part of the runtime and adds no dependency to the build:
it shells out to an already extracted veraPDF distribution (the greenfield CLI
class directory) and validates generated PDFs. Without a veraPDF checkout the
script exits 77 (skipped), so CI without the oracle stays green.

Example:

    python libraries/quirewise-pdf/tools/validate_pdfa.py \
        --quirewise build/quirewise-cli/quirewise.exe \
        --work build/pdfa \
        --verapdf-classes verapdf-cli \
        --libraries-root libraries \
        --corpus-lock libraries/quirewise-cli/tests/conformance/corpus.lock.json

The inputs are corpus entries owned by the feature repositories. They are
resolved by entry id from the CLI corpus lock
(`quirewise-cli/tests/conformance/corpus.lock.json`), which records the owning
repository and repository-relative path for every entry (D07). Missing inputs
are failures, not skips; a missing veraPDF installation still exits 77 so that
CI without the oracle stays green.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import subprocess
import sys

CASES = [
    ("docx-01", "convert", "2b"),
    ("html-01", "convert", "2b"),
    ("pptx-01", "convert", "2b"),
    ("epub-01", "convert", "2b"),
    ("docx-01", "convert", "1b"),
    ("docx-01", "convert", "3b"),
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
    parser.add_argument("--libraries-root", required=True,
                        help="directory that contains the owner repositories (e.g. libraries)")
    parser.add_argument("--corpus-lock", required=True,
                        help="quirewise-cli tests/conformance/corpus.lock.json")
    args = parser.parse_args()

    classes = pathlib.Path(args.verapdf_classes)
    if not classes.is_dir():
        print("SKIP: no veraPDF class directory at %s" % classes)
        return 77
    work = pathlib.Path(args.work)
    work.mkdir(parents=True, exist_ok=True)
    libraries_root = pathlib.Path(args.libraries_root)
    try:
        lock = json.loads(pathlib.Path(args.corpus_lock).read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        print("FAIL: cannot read corpus lock %s: %s" % (args.corpus_lock, error))
        return 2
    entries = {entry["id"]: entry for entry in lock.get("entries", [])}
    failures = 0
    for entry_id, verb, flavour in CASES:
        entry = entries.get(entry_id)
        if entry is None:
            print("FAIL %s: entry missing from corpus lock" % entry_id)
            failures += 1
            continue
        source = libraries_root / entry["owner_repo"] / entry["path"]
        if not source.is_file():
            print("FAIL %s: fixture missing at %s" % (entry_id, source))
            failures += 1
            continue
        target = work / ("%s-%s-%s.pdf" % (
            entry_id, verb, flavour))
        build = run([args.quirewise, "convert", str(source), "--to", "pdf",
                     "--profile", "pdf/a-" + flavour, "-o", str(target),
                     "--overwrite"])
        if build.returncode != 0 or not target.is_file():
            print("FAIL build %s %s: %s" % (entry_id, flavour,
                                            build.stderr.strip()[:300]))
            failures += 1
            continue
        ok, messages = validate(str(classes), target, flavour)
        print("%s %s -> %s" % ("PASS" if ok else "FAIL", entry_id, flavour))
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
