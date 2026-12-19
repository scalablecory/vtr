#!/bin/sh
# Existing development peers: decisions 0048 and 0063. No restored cache is trusted.
set -eu
cd "$(dirname "$0")/../.."
test "$(uname -m)" = x86_64
python3 -I -c 'import sys; assert sys.version_info[:2] == (3, 12)'
openssl version
curl=$(command -v curl)
echo "ordinary peers: selected curl $curl"
features=$("$curl" --version)
echo "$features"
echo "$features" | grep -w HTTP2 >/dev/null
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"$curl" -fLsS --retry 2 -o "$tmp/h2spec.tar.gz" \
  https://github.com/summerwind/h2spec/releases/download/v2.6.0/h2spec_linux_amd64.tar.gz
echo "157ee0de702e01ad40e752dbf074b366027e550c8e7504f9450da2809e279318  $tmp/h2spec.tar.gz" \
  | sha256sum -c -
tar -xzf "$tmp/h2spec.tar.gz" -C "$tmp" h2spec
echo "ac679b916bcd46c52314b17c8903d8dffebf0f2357586d272731f6d8bfd5e9f7  $tmp/h2spec" \
  | sha256sum -c -
dest=$HOME/.local/opt
mkdir -p "$dest/h2spec-2.6.0"
install -m 755 "$tmp/h2spec" "$dest/h2spec-2.6.0/h2spec"
# Recreate rather than accepting a preexisting environment or global site packages.
rm -rf "$dest/aioquic-1.9.3"
python3 -I -m venv "$dest/aioquic-1.9.3"
py=$dest/aioquic-1.9.3/bin/python
"$py" -I -m pip --isolated install --no-cache-dir --only-binary=:all: --require-hashes \
  --index-url https://pypi.org/simple -r tools/interop/aioquic-requirements.txt
"$py" -I -m pip check
"$py" -I -c 'import aioquic, pathlib, sys
assert aioquic.__version__ == "1.9.3"
assert pathlib.Path(aioquic.__file__).is_relative_to(pathlib.Path(sys.prefix))
print(sys.version, aioquic.__version__, aioquic.__file__)'
