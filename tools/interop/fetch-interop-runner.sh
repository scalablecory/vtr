#!/bin/sh
# Installs the QUIC interop runner (decision 0221) for the quic_runner_* tests without
# root, everything pinned:
# - the runner's source at commit 1458e18e (its archive, checked against the SHA-256 taken
#   at the first fetch, 2026-12-23), with a venv of tools/interop/interop-runner-
#   requirements.txt (pip --require-hashes), in ~/.local/opt/quic-interop-runner-1458e18;
# - the images by digest (the simulator, the runner's endpoint base, quic-go and ngtcp2),
#   each tagged as the runner's docker-compose.yml and implementations name them;
# - Docker's default seccomp profile at the installed engine's version (moby's
#   docker-v29.1.3, checked by SHA-256) and vtr-seccomp.json beside it: the same with
#   io_uring_setup, io_uring_enter and io_uring_register allowed, which every vtr Linux
#   backend needs and the default refuses (EPERM).
# The runner's own files stay as fetched; tools/interop/interop_runner.py adds
# tools/interop/qns/vtr-seccomp.yml to the vtr service through COMPOSE_FILE.
# Usage: tools/interop/fetch-interop-runner.sh
set -eu
commit=1458e18e271c55dae8acc972ee54714296b60c8f
dest=${HOME}/.local/opt/quic-interop-runner-1458e18
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

curl -sSfL -o "$tmp/runner.tar.gz" \
  https://github.com/quic-interop/quic-interop-runner/archive/$commit.tar.gz
echo "2116b59cf138b8bb07806281a3c6f07537e66732cb5b04c9a589b358fc226604  $tmp/runner.tar.gz" |
  sha256sum -c --quiet -
curl -sSfL -o "$tmp/default.json" \
  https://raw.githubusercontent.com/moby/moby/docker-v29.1.3/vendor/github.com/moby/profiles/seccomp/default.json
echo "01536f1d1df938ae611eba20d6349e0de7a99b6ecdee1549427a0b01b8301e28  $tmp/default.json" |
  sha256sum -c --quiet -

rm -rf "$dest"
mkdir -p "$dest"
tar xzf "$tmp/runner.tar.gz" -C "$dest" --strip-components=1
/usr/bin/python3 -I -m venv "$dest/venv"
"$dest/venv/bin/pip" install -q --require-hashes --no-deps \
  -r "$here/interop-runner-requirements.txt"
/usr/bin/python3 -I - "$tmp/default.json" "$dest/vtr-seccomp.json" <<'EOF'
import json, sys
profile = json.load(open(sys.argv[1]))
profile['syscalls'].append({'names': ['io_uring_setup', 'io_uring_enter', 'io_uring_register'],
                            'action': 'SCMP_ACT_ALLOW'})
json.dump(profile, open(sys.argv[2], 'w'), indent=1)
EOF

for pinned in \
  martenseemann/quic-network-simulator@sha256:9ad1d3a2eb9e02957c6750fd92dc27378622f8a04c2c982d876d169ebbdfa2e1 \
  martenseemann/quic-network-simulator-endpoint@sha256:78d81987a522d543e0781f89c46954a6427588f891b52456f744391ac2b9909b \
  martenseemann/quic-go-interop@sha256:4dce3753b48965072ab837c9b9056d046810618f5687874cdd684e10f7eb2452 \
  ghcr.io/ngtcp2/ngtcp2-interop@sha256:734bc5067b877033e300d091d0b42d093226558ef4354d0cfccd17fa49fb84bf; do
  docker pull -q "$pinned" >/dev/null
  docker tag "$pinned" "${pinned%@*}:latest"
done
echo "quic-interop-runner $commit in $dest"
