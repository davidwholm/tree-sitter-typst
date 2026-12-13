# Our fork of tree-sitter-typst

This checkout is our own fork of https://github.com/uben0/tree-sitter-typst,
the grammar typst-ts-mode is written against.  Our fixes live on branch
`local`, one commit each, on top of upstream `master`.

Remotes:

- `origin`: our fork, https://github.com/davidwholm/tree-sitter-typst;
  `local` tracks `origin/local` (push with `git push --force-with-lease`
  after a rebase)

Fetch-only (pushing to them is disabled):

- `upstream`: uben0/tree-sitter-typst, the original
- `ziqi`: Ziqi-Yang's mirror, which typst-ts-mode's docs point to

## Building

    ./build.sh            # generate, run the corpus tests, build, install
    ./build.sh --no-test

It installs `~/.config/emacs/tree-sitter/libtree-sitter-typst.dylib`;
restart Emacs to load it.  The unpatched upstream build is kept there as
`libtree-sitter-typst.dylib.bak-20261213`.

Don't run `treesit-install-language-grammar` for Typst: it replaces our
build with upstream's.

## Tests

`tree-sitter test` reports 94 failures that upstream has too (mostly
from Typst's own test suite, imported into `test/corpus/typst.scm`).
A change is fine if it adds none:

    npx -y tree-sitter-cli@0.24.7 test 2>&1 | sed 's/\x1b\[[0-9;]*m//g' \
      | grep -E '^ *[0-9]+\. ✗'

Each fix gets a case in `test/corpus/positive.scm`.  `tree-sitter test -u`
rewrites the whole corpus file with spaces and adds blank lines, so write
new cases by hand (tab-indented) from `tree-sitter parse` output.

## Updating from upstream

    git fetch upstream
    git rebase upstream/master    # on branch local
    ./build.sh

`src/parser.c` is generated: on a conflict there, resolve `grammar.js`
and regenerate.

## Fixes

- **Math named arguments need the colon right after the name.** Typst
  reads `func(b: x)` as a named argument but `func(b : x)` as content.
  An external token `_immediate_math_colon` (zero-width) only matches
  when `:` follows the name directly and doesn't begin `:=` or `::=`.
  Tests: positive/434–436.
