#!/bin/sh
# Fetches ntpsec (ntpd, ntpdig and their Python module) for the ntp interop test without
# root: apt-get download and dpkg -x into build/interop/ntpsec/root. The ntpsec package
# conflicts with chrony, which the other interop test needs, so it is not installed.
# Usage: tools/interop/fetch-ntpsec.sh
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
dest=$root/build/interop/ntpsec
mkdir -p "$dest"
cd "$dest"
rm -f ./*.deb
apt-get download ntpsec python3-ntp ntpsec-ntpdig >/dev/null
rm -rf root
for f in ./*.deb; do dpkg -x "$f" root; done
# Ubuntu's wrapper first searches beside ntpc.py, then its installed absolute
# multiarch path. Colocate a relative link to the extracted library: LD_LIBRARY_PATH
# alone cannot fix that absolute-path fallback, and chrony must stay installed.
library=$(find root/usr/lib -path '*/ntp/libntpc.so' -print)
test "$(printf '%s\n' "$library" | wc -l)" -eq 1
test -f "$library"
module=root/usr/lib/python3/dist-packages/ntp
ln -s "../../../${library#root/usr/lib/}" "$module/libntpc.so"
PYTHONPATH="$dest/$module/.." /usr/bin/python3 -c 'import ntp.ntpc; print("NTPsec ntpc import: OK")'
"$dest/root/usr/sbin/ntpd" --version
