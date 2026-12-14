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

All corpus tests pass (`npx -y tree-sitter-cli@0.24.7 test`).  Two kinds:

- `test/corpus/positive.scm` etc.: hand-written cases.  Each fix gets one.
  `tree-sitter test -u` rewrites the whole file with spaces and adds blank
  lines, so write new cases by hand (tab-indented) from
  `tree-sitter parse --no-ranges` output.
- `test/corpus/typst.scm`: Typst v0.15.1's own test suite, imported by
  `test/import_typst_tests.py PATH/TO/typst` (a checkout at a release
  tag).  Its trees are snapshots of this grammar, ERROR included, so they
  only catch changes.  After a grammar change, check what changed with
  `git diff`, then re-run the importer to accept the new trees.

What is right is checked by `test/typst_errors.py`: it lists the tests
that Typst parses without error (no `// Error:` annotation) but that this
grammar parses with ERROR or MISSING.  It lists none now; keep it so.

## Updating from upstream

    git fetch upstream
    git rebase upstream/master    # on branch local
    ./build.sh

`src/parser.c` is generated: on a conflict there, resolve `grammar.js`
and regenerate.

## Lexing in the scanner

On branch `rewrite`, merged into `local`: the scanner lexes every token
(see "Lexing" in DOC.md).  `lexer/tokens.js` lists the tokens that
tree-sitter's own lexer used to lex, and `lexer/generate.js` compiles
them to `src/lexer.h`; `build.sh` runs it.  Edit tokens there, never in
`grammar.js`.

- Every corpus tree is as before, except 9 error-recovery snapshots
  (reviewed): the parse table no longer merges states over externally
  lexed tokens (7103 states, from 4435), which changes how some errors
  are recovered from.
- **Math call arguments are a `group`**, as in code: `$f(a, b)$` is
  `(call item: (ident) (group (formula ...) (formula ...)))`, and the
  argument of an `apply` (`$f(x)$`) too.

## Fixes

- **Math named arguments need the colon right after the name.** Typst
  reads `func(b: x)` as a named argument but `func(b : x)` as content.
  An external token `_immediate_math_colon` (zero-width) only matches
  when `:` follows the name directly and doesn't begin `:=` or `::=`.
  Tests: positive/434–436.
- **Comments before a continuing `.method()` or `else`** on a later line
  no longer end the expression.  positive/437–438.
- **Loops end after their body in markup**, like `if`:
  `A#for x in y {x}B`.  positive/439.
- **`<` opens a label only when `<name>` is complete** (external token
  `_token_label_open`); otherwise it is text, so `1 < 2` in markup is no
  longer an error.  positive/440.
- **A statement whose value ends in an `if`** (`#let a = if x {1}`)
  ends at the newline; the scanner used to return before reaching the
  end token.  positive/441.
- **A heading may start a list item** (`- = Heading`, Typst 0.13).
  positive/442.
- **An item may start a list item** (`- - b`, `2. 1. b`, Typst 0.13).
  After a marker, a zero-width external token `_nested_indent` (instead
  of the barrier) opens an indented block at the inner marker's column,
  so later lines at that column stay in the outer item.  positive/445–447.
- **Shebang:** a `#!` first line is a `shebang` node (Typst 0.13),
  emitted by the scanner before the zero-width line start check.
  positive/443–444.
