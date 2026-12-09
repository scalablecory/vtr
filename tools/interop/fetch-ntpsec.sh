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
"$dest/root/usr/sbin/ntpd" --version
