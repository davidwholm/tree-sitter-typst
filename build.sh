#!/bin/sh
# Regenerate, test, build and install the Typst grammar for Emacs.
#
#   ./build.sh            generate, test, build, install
#   ./build.sh --no-test  skip the corpus tests
#
# The dylib goes to ~/.config/emacs/tree-sitter/; restart Emacs (or
# reopen Typst buffers in a new Emacs) to load it.
set -eu

CLI="tree-sitter-cli@0.24.7"   # matches the generator of src/parser.c
ABI=14                         # what Emacs's treesit loads
here=$(cd "$(dirname "$0")" && pwd)
dest="$here/../../tree-sitter/libtree-sitter-typst.dylib"

cd "$here"
node lexer/generate.js          # lexer/tokens.js -> src/lexer.h
npx -y "$CLI" generate --abi "$ABI"

if [ "${1-}" != "--no-test" ]; then
    npx -y "$CLI" test
fi

tmp="$dest.new.$$"
cc -shared -fPIC -O2 -I src src/parser.c src/scanner.c -o "$tmp"
mv -f "$tmp" "$dest"
echo "Installed $dest"
