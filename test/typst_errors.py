#!/usr/bin/env python3
"""List imported Typst tests that Typst accepts but this grammar does not.

A test in test/corpus/typst.scm comes from Typst's own suite.  When it
has no "// Error:" annotation, Typst parses it without error, so an
ERROR or MISSING node in our parse is a bug in the grammar.

    test/typst_errors.py            names of such tests
    test/typst_errors.py -v         with each one's source and parse
    test/typst_errors.py NAME...    only these tests (substring match)
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLI = ["npx", "-y", "tree-sitter-cli@0.24.7"]
ENTRY = re.compile(
    r"^={3,}\n(?P<name>[^\n]+)\n={3,}\n(?P<src>.*?)\n-{3,}\n",
    re.S | re.M,
)


def entries():
    text = (ROOT / "test/corpus/typst.scm").read_text()
    for m in ENTRY.finditer(text):
        yield m["name"], m["src"]


def main(argv):
    verbose = "-v" in argv
    pats = [a for a in argv if a != "-v"]
    tests = [
        (n, s) for n, s in entries()
        if "// Error" not in s and (not pats or any(p in n for p in pats))
    ]
    bad = []
    with tempfile.TemporaryDirectory() as d:
        paths = []
        for i, (name, src) in enumerate(tests):
            p = Path(d) / f"{i}.typ"
            p.write_text(src)
            paths.append(str(p))
        # Rebuild once: the build cache is shared by every checkout.
        subprocess.run(CLI + ["parse", "-q", "-r", paths[0]], cwd=ROOT, capture_output=True)
        out = subprocess.run(
            CLI + ["parse", "-q", *paths],
            cwd=ROOT, capture_output=True, text=True,
        ).stdout
        failed = {int(m) for m in re.findall(r"/(\d+)\.typ", out)}
        for i in sorted(failed):
            bad.append(tests[i])
            if verbose:
                tree = subprocess.run(
                    CLI + ["parse", paths[i]],
                    cwd=ROOT, capture_output=True, text=True,
                ).stdout
                tree = re.sub(r" \[\d+, \d+\] - \[\d+, \d+\]", "", tree)
                print(f"#### {tests[i][0]}\n{tests[i][1].strip()}\n\n{tree}")
    for name, _ in bad:
        print(name)
    print(f"{len(bad)} of {len(tests)} error-free Typst tests parse with errors",
          file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv[1:])
