#!/usr/bin/env python3
"""READER-mode regression tests for the Scheme Pro interpreter.

Usage:  python tests/test_reader.py
Runs ./code.exe (or ./code) with a mode line followed by Scheme source, and
compares stdout byte-for-byte against the expected text.
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / ("code.exe" if sys.platform == "win32" else "code")

# (source, expected stdout)
CASES: list[tuple[str, str]] = [
    # --- atoms -----------------------------------------------------------
    ("42\n", "42\n"),
    ("#t\n#f\n", "#t\n#f\n"),
    ("#b1010\n#o17\n#d42\n#x2a\n", "10\n15\n42\n42\n"),
    ("-17\n+23\n3/4\n-3/4\n", "-17\n23\n3/4\n-3/4\n"),
    ("#x-ff\n#x1/2\n#b1010/10\n", "-255\n1/2\n10/2\n"),
    ("#\\a\n", "#\\a\n"),
    ('"hello"\n', '"hello"\n'),
    ('"one\\n two"\n', '"one\n two"\n'),
    # write() does not escape quotes inside strings, so the output is "quote: ""
    ('"quote: \\""\n', '"quote: ""\n'),
    # --- symbols ---------------------------------------------------------
    ("alpha.beta\n", "alpha.beta\n"),
    ("...\n", "...\n"),
    ("list? set! <= +\n", "list?\nset!\n<=\n+\n"),
    ("abc\nABC\n", "abc\nABC\n"),
    # --- pairs and lists -------------------------------------------------
    ("()\n", "()\n"),
    ("(a b c)\n", "(a b c)\n"),
    ("(a (b c))\n", "(a (b c))\n"),
    ("(a . b)\n", "(a . b)\n"),
    ("(a b . c)\n", "(a b . c)\n"),
    ("(a . (b))\n", "(a b)\n"),
    ("(alpha.beta)\n", "(alpha.beta)\n"),
    # --- quote and whitespace -------------------------------------------
    ("'(a b)\n", "(quote (a b))\n"),
    ("'x\n", "(quote x)\n"),
    ("'()\n", "(quote ())\n"),
    ("1 2 3\n", "1\n2\n3\n"),
    ("; comment\n42 ; trailing\n", "42\n"),
    ("(a ; inside\n b)\n", "(a b)\n"),
    # --- errors (the driver prints ERROR and stops) ----------------------
    ("12abc\n", "ERROR\n"),
    ("1/0\n", "ERROR\n"),
    ("(a . b c)\n", "ERROR\n"),
    ("(a . b . c)\n", "ERROR\n"),
    ("(. a)\n", "ERROR\n"),
    ("(a .)\n", "ERROR\n"),
    ('"abc\n', "ERROR\n"),
    ("#\\", "ERROR\n"),  # '#\' at EOF: no character follows
    ("#tx\n", "ERROR\n"),
    (".5\n", "ERROR\n"),
    ("+-\n", "ERROR\n"),
    (")\n", "ERROR\n"),
    ("#b2\n", "ERROR\n"),
    ("(a b\n", "ERROR\n"),
    ('"bad \\q escape"\n', "ERROR\n"),
    ("\n\n   \n", "ERROR\n"),  # no datum at all
]


def run(source: str) -> bytes:
    completed = subprocess.run(
        [str(EXE)],
        input=("READER\n" + source).encode(),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=str(ROOT),
        timeout=20,
    )
    return completed.stdout


def main() -> int:
    if not EXE.exists():
        print(f"missing executable: {EXE}", file=sys.stderr)
        return 2
    failures = 0
    for source, expected in CASES:
        # stdout is text mode on Windows; compare logical lines only
        actual = run(source).decode("utf-8", "replace").replace("\r\n", "\n")
        if actual != expected:
            failures += 1
            print(f"FAIL  input={source!r}")
            print(f"      expected={expected!r}")
            print(f"      actual  ={actual!r}")
    print(f"{len(CASES) - failures}/{len(CASES)} passed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
