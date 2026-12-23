#!/bin/sh
# Installs h3spec (decision 0220) for the quic_h3spec and hello_web_h3spec tests without
# root: the v0.1.15 release's linux-x86_64 binary, checked against the SHA-256 GitHub
# records for the asset (the release's digest field). Destination:
# ~/.local/opt/h3spec-0.1.15/h3spec, shared by every checkout; the tests find it there or
# at $VTR_H3SPEC, and refuse a binary with another digest.
# Usage: tools/interop/fetch-h3spec.sh
set -eu
version=0.1.15
sha256=c3c5f497153f4ba81f82023791ba7f9a4bc46d4141211e614196f141c5996830
dest=${HOME}/.local/opt/h3spec-$version
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL -o "$tmp/h3spec" \
  https://github.com/kazu-yamamoto/h3spec/releases/download/v$version/h3spec-linux-x86_64
echo "$sha256  $tmp/h3spec" | sha256sum -c --quiet -
mkdir -p "$dest"
install -m 0755 "$tmp/h3spec" "$dest/h3spec"
"$dest/h3spec" --version 2>&1 | head -n 1 || true
