#!/bin/sh
# Installs testssl.sh (decision 0088) for the https_testssl test without root: the v3.2.5
# release's source archive, checked against the SHA-256 recorded here (testssl.sh publishes
# no digests; this one was taken at the first fetch, 2026-12-13). Destination:
# ~/.local/opt/testssl-3.2.5, shared by every checkout; the test finds it there or at
# $VTR_TESTSSL. It runs with the system's openssl and bash.
# Usage: tools/interop/fetch-testssl.sh
set -eu
version=3.2.5
dest=${HOME}/.local/opt/testssl-$version
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL -o "$tmp/testssl.tar.gz" \
  https://github.com/testssl/testssl.sh/archive/refs/tags/v$version.tar.gz
echo "23bb53d50ae093b89631e9fff547c087f632bf35f7a3d7dc78dd4ffff56cd779  $tmp/testssl.tar.gz" |
  sha256sum -c --quiet -
rm -rf "$dest"
mkdir -p "$dest"
tar xzf "$tmp/testssl.tar.gz" -C "$dest" --strip-components=1
"$dest/testssl.sh" --version 2>&1 | sed 's/\x1b\[[0-9;]*m//g' | grep -m1 -o 'testssl.sh version [^ ]*'
