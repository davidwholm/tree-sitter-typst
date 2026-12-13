#!/usr/bin/env python3
"""Import Typst's own test suite into test/corpus/typst.scm.

    test/import_typst_tests.py PATH/TO/typst

PATH/TO/typst is a checkout of https://github.com/typst/typst at a
release tag (only tests/suite is needed).  Each test becomes a corpus
entry named typst/<file>/<test>, and its expected tree is a snapshot of
what this grammar parses now, ERROR nodes included (many of Typst's
tests are about errors), so the corpus catches changes in parsing; it
does not say what is right.  For that, see test/typst_errors.py.

Run it again after a grammar change to accept the new trees.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLI = ["npx", "-y", "tree-sitter-cli@0.24.7"]
# A test starts at a line "--- name attr... ---" and runs to the next one.
HEADER = re.compile(r"^--- ([A-Za-z0-9-]+)(?: [^\n]*?)? ---$", re.M)


def tests(suite):
    for path in sorted(suite.glob("**/*.typ")):
        text = path.read_text()
        heads = list(HEADER.finditer(text))
        for head, nxt in zip(heads, heads[1:] + [None]):
            body = text[head.end():nxt.start() if nxt else len(text)]
            yield f"typst/{path.stem}/{head[1]}", body.strip("\n")


def parse_all(sources):
    """The tree of each source, as `tree-sitter test` writes trees."""
    with tempfile.TemporaryDirectory() as d:
        paths = []
        for i, src in enumerate(sources):
            p = Path(d) / f"{i}.typ"
            # As in the corpus: the source ends with one newline.
            p.write_text(src + "\n")
            paths.append(str(p))
        out = subprocess.run(CLI + ["parse", *paths], cwd=ROOT,
                             capture_output=True, text=True).stdout
    # The root is source_file, or ERROR when nothing parses.
    trees = re.findall(r"^\((?:source_file|ERROR).*?(?=^\((?:source_file|ERROR)|^/|\Z)",
                       out, re.S | re.M)
    if len(trees) != len(sources):
        sys.exit(f"parsed {len(trees)} trees for {len(sources)} tests")
    return [
        re.sub(r"\w+: (?=\()", "",
               re.sub(r" \[\d+, \d+\] - \[\d+, \d+\]", "", t)).rstrip()
        for t in trees
    ]


def actual_trees():
    """Trees `tree-sitter test` got for the typst/ tests that fail.

    `parse` leaves out a MISSING token inside a zero-width node, which
    `test` prints, so take those trees from the diff of `test`: its
    lines in red (got) and plain (both), without the green (expected).
    """
    out = subprocess.run(CLI + ["test", "-i", "^typst/"], cwd=ROOT,
                         capture_output=True, text=True).stdout
    got = {}
    for m in re.finditer(r"^ +\d+\. (typst/\S+):\n\n(.*?)\n\)?\n*(?=^ +\d+\. |\Z)",
                         out.split("correct / ", 1)[-1], re.S | re.M):
        lines = []
        for line in m[2].splitlines():
            if "\x1b[32m" in line:      # expected only
                continue
            lines.append(re.sub(r"\x1b\[[0-9;]*m", "", line)[4:])
        got[m[1]] = "\n".join(lines).strip()
    return got


def write(corpus, found, trees):
    corpus.write_text("\n".join(
        f"{'=' * 20}\n{name}\n{'=' * 20}\n{body}\n{'-' * 20}\n\n{tree}\n"
        for (name, body), tree in zip(found, trees)
    ))


def main(argv):
    if len(argv) != 1:
        sys.exit(__doc__)
    suite = Path(argv[0]) / "tests" / "suite"
    found = list(tests(suite))
    trees = parse_all([body for _, body in found])
    corpus = ROOT / "test" / "corpus" / "typst.scm"
    write(corpus, found, trees)
    got = actual_trees()
    trees = [got.get(name, tree) for (name, _), tree in zip(found, trees)]
    write(corpus, found, trees)
    print(f"{len(found)} tests from {suite}; {len(got)} trees taken from the test diff")


if __name__ == "__main__":
    main(sys.argv[1:])
