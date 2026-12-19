#!/bin/sh
# Decision 0048: complete MIT-licensed HTTP2JP test data, never runtime code.
# Recreate the destination from the exact commit; no unverified restored cache.
set -eu
revision=8a1406e7d14bfcb6c046021f13cc15cfb162726d
dest=$HOME/.local/opt/hpack-test-case
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git init -q "$tmp/corpus"
git -C "$tmp/corpus" fetch -q --depth=1 https://github.com/http2jp/hpack-test-case.git "$revision"
git -C "$tmp/corpus" checkout -q --detach FETCH_HEAD
test "$(git -C "$tmp/corpus" rev-parse HEAD)" = "$revision"
test -d "$tmp/corpus/raw-data"
test -f "$tmp/corpus/LICENSE"
mkdir -p "$HOME/.local/opt"
rm -rf "$dest"
mv "$tmp/corpus" "$dest"
echo "HPACK corpus: $revision at $dest"
