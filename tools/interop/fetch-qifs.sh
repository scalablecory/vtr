#!/bin/sh
# Decision 0125: the complete MIT-licensed QPACK offline-interop corpus, test data only,
# never runtime code. Recreate the destination from the exact commit; no unverified
# restored cache.
set -eu
revision=da52cd936b3e34dac7ac12aa8066fc57676af106
dest=$HOME/.local/opt/qifs
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git init -q "$tmp/corpus"
git -C "$tmp/corpus" fetch -q --depth=1 https://github.com/qpackers/qifs.git "$revision"
git -C "$tmp/corpus" checkout -q --detach FETCH_HEAD
test "$(git -C "$tmp/corpus" rev-parse HEAD)" = "$revision"
test -d "$tmp/corpus/encoded/qpack-05"
test -f "$tmp/corpus/LICENSE.md"
mkdir -p "$HOME/.local/opt"
rm -rf "$dest"
mv "$tmp/corpus" "$dest"
echo "QPACK corpus: $revision at $dest"
