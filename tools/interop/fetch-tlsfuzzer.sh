#!/bin/sh
# Installs tlsfuzzer (decision 0088) for the tls_tlsfuzzer test without root: the source at
# a pinned commit (tlsfuzzer publishes no releases) and a venv of its pinned dependencies,
# every download checked against the SHA-256 recorded here (the wheels' digests are
# PyPI's). Destination: ~/.local/opt/tlsfuzzer-<commit>, shared by every checkout; the test
# finds it there or at $VTR_TLSFUZZER.
# Usage: tools/interop/fetch-tlsfuzzer.sh
set -eu
commit=51aad6e9ae42f5b045fa9b76129fe0746631784d
short=$(echo $commit | cut -c1-7)
dest=${HOME}/.local/opt/tlsfuzzer-$short
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fetch() { # URL FILE SHA256
  curl -sSfL -o "$tmp/$2" "$1"
  echo "$3  $tmp/$2" | sha256sum -c --quiet -
}
fetch https://github.com/tlsfuzzer/tlsfuzzer/archive/$commit.tar.gz tlsfuzzer.tar.gz \
  cf932e032b0adc92c77e6b1725cb2e3f95c931e6749d06c557d6758662a951d5
fetch https://files.pythonhosted.org/packages/py2.py3/e/ecdsa/ecdsa-0.19.2-py2.py3-none-any.whl \
  ecdsa-0.19.2-py2.py3-none-any.whl \
  840f5dc5e375c68f36c1a7a5b9caad28f95daa65185c9253c0c08dd952bb7399
fetch https://files.pythonhosted.org/packages/py2.py3/s/six/six-1.17.0-py2.py3-none-any.whl \
  six-1.17.0-py2.py3-none-any.whl \
  4721f391ed90541fddacab5acf947aa0d3dc7d27b2e1e8eda2be8970586c3274
fetch https://files.pythonhosted.org/packages/py3/t/tlslite-ng/tlslite_ng-0.9.0b2-py3-none-any.whl \
  tlslite_ng-0.9.0b2-py3-none-any.whl \
  d69afaa207972506fcdad4362de09a422f0c8b780f370ec881cf7e789e858aa1

rm -rf "$dest"
python3 -m venv "$dest"
"$dest/bin/pip" install -q --no-index --no-deps "$tmp"/*.whl
mkdir -p "$dest/src"
tar xzf "$tmp/tlsfuzzer.tar.gz" -C "$dest/src" --strip-components=1
echo "$commit" > "$dest/COMMIT"
"$dest/bin/python" -c 'import tlslite, ecdsa; print("tlsfuzzer", "'$short'", "tlslite-ng", tlslite.__version__)'
