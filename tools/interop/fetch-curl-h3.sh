#!/bin/sh
# Builds curl with HTTP/3 (decision 0222) for hello_web_linux without root: curl 8.24.0
# over ngtcp2 1.27.0 and nghttp3 1.20.0, with OpenSSL 3.5.10 (an LTS release whose QUIC TLS
# API ngtcp2's crypto_ossl uses; the system's OpenSSL 3.0 has none, and its headers are not
# installed). Each release's source archive is checked against the SHA-256 GitHub records
# for the asset (the release's digest field). Everything goes to ~/.local/opt/curl-8.24.0,
# shared by every checkout; curl's binary finds its libraries there by its run path. The
# test finds it there or at $VTR_CURL_H3, and skips without it. About five minutes on eight
# cores; nothing is linked into vtr.
# Usage: tools/interop/fetch-curl-h3.sh [JOBS]
set -eu
jobs=${1:-8}
curl_version=8.24.0
dest=${HOME}/.local/opt/curl-$curl_version
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# fetch URL SHA256: the archive, checked, unpacked into $tmp/src/<its top directory>.
fetch() {
  name=$(basename "$1")
  curl -sSfL -o "$tmp/$name" "$1"
  echo "$2  $tmp/$name" | sha256sum -c --quiet -
  mkdir -p "$tmp/src"
  tar xzf "$tmp/$name" -C "$tmp/src"
}

fetch https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz \
  809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
fetch https://github.com/ngtcp2/nghttp3/releases/download/v1.20.0/nghttp3-1.20.0.tar.gz \
  ecc01ef634268eddc7a6e817466aa919cb9b7695606ab2aaf5f19d67da38fdd7
fetch https://github.com/ngtcp2/ngtcp2/releases/download/v1.27.0/ngtcp2-1.27.0.tar.gz \
  de9ca2a5b23715d465af6345272155a629fff0c4cd61e2cf4d60d1605dd22f77
fetch https://github.com/curl/curl/releases/download/curl-8_24_0/curl-$curl_version.tar.gz \
  879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4

rm -rf "$dest"
mkdir -p "$dest"
export PKG_CONFIG_PATH="$dest/lib/pkgconfig"
rpath="-Wl,-rpath,$dest/lib"

(cd "$tmp/src/openssl-3.5.10" &&
  ./Configure --prefix="$dest" --libdir=lib no-docs no-tests shared "$rpath" >/dev/null &&
  make -s -j"$jobs" >/dev/null && make -s install_sw >/dev/null)
(cd "$tmp/src/nghttp3-1.20.0" &&
  ./configure -q --prefix="$dest" --enable-lib-only LDFLAGS="$rpath" &&
  make -s -j"$jobs" >/dev/null && make -s install >/dev/null)
(cd "$tmp/src/ngtcp2-1.27.0" &&
  ./configure -q --prefix="$dest" --enable-lib-only --with-openssl LDFLAGS="$rpath" &&
  make -s -j"$jobs" >/dev/null && make -s install >/dev/null)
(cd "$tmp/src/curl-$curl_version" &&
  ./configure -q --prefix="$dest" --with-openssl="$dest" --with-ngtcp2 --with-nghttp3 \
    --without-libpsl --without-zstd --without-brotli --disable-ldap --disable-manual \
    LDFLAGS="$rpath" &&
  make -s -j"$jobs" >/dev/null && make -s install >/dev/null)

"$dest/bin/curl" --version | head -n 1
"$dest/bin/curl" --version | grep -qw HTTP3
