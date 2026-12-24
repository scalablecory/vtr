# 0221: the QUIC interop runner, with a vtr server image

- Status: auto-accepted (decided by Claude under the owner's 2026-12-22 delegation of M5's
  suites; implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 11
- Governs: `examples/hello-web/`, `libraries/net/quic/`, `tools/interop/`,
  `tools/ci/run.py`, `tools/gate.py`, `tools/tests/test_ci_labels.py`

## Context
`plan/rules.md` "External test evidence" asks each protocol library for the known suites
of its protocol, and a decision record per external suite. Phase 11 keeps the QUIC
interop runner in M5: each case a ctest test under a minute, unchanged from the suite (a
case over a minute is dropped by name and listed), in the last-line tier, each failure a
finding. The runner (github.com/quic-interop/quic-interop-runner, Apache-2.0) drives a
client image and a server image through Docker Compose across an ns-3 network simulator
image, and judges each case from the endpoints' output and the simulator's captures.

## Alternatives
- **The runner at a pinned commit, its files unchanged**, with a vtr server image and two
  maintained peers' client images.
- A fork of the runner with vtr's changes in it: the suite would no longer be the one
  other implementations are judged by.
- Only aioquic in-process (`quic_interop`): no loss, corruption, rebinding or long-RTT
  network, and one peer.

## Decision
- **The runner** at commit 1458e18e271c55dae8acc972ee54714296b60c8f, its archive checked
  by SHA-256 (2116b59c...6604), with a venv of
  `tools/interop/interop-runner-requirements.txt` (versions and file digests pinned,
  `pip --require-hashes`), installed by `tools/interop/fetch-interop-runner.sh` in
  `~/.local/opt/quic-interop-runner-1458e18`.
- **The images, by digest**, pulled and tagged by the fetch script and checked by the
  driver before each case (another digest fails; a missing image skips):
  - `martenseemann/quic-network-simulator@sha256:9ad1d3a2eb9e02957c6750fd92dc27378622f8a04c2c982d876d169ebbdfa2e1`
  - `martenseemann/quic-network-simulator-endpoint@sha256:78d81987a522d543e0781f89c46954a6427588f891b52456f744391ac2b9909b`
    (the vtr image's base: Ubuntu 24.04, its `/setup.sh`)
  - `martenseemann/quic-go-interop@sha256:4dce3753b48965072ab837c9b9056d046810618f5687874cdd684e10f7eb2452`
  - `ghcr.io/ngtcp2/ngtcp2-interop@sha256:734bc5067b877033e300d091d0b42d093226558ef4354d0cfccd17fa49fb84bf`
- **The vtr endpoint** (`tools/interop/qns/`): the host's `quic_hq` binary over the base
  image, built by the driver per binary digest. `run_endpoint.sh` converts the runner's
  P-256 chain and key, and serves `/www` over hq-interop on UDP 443, dual-stack,
  `--slots 32 --trace`. Server only: quic's client does not yet do the runner's client
  cases (a key log, a request list, downloads), so the vtr client role is unsupported.
- **io_uring under Docker's seccomp profile.** Docker's default profile (moby
  `docker-v29.1.3`, `vendor/github.com/moby/profiles/seccomp/default.json`, SHA-256
  01536f1d...8e28) refuses `io_uring_setup`, `io_uring_enter` and `io_uring_register`
  with EPERM, and every vtr Linux backend uses io_uring. The fetch script writes
  `vtr-seccomp.json`, that profile plus one rule allowing those three calls; the driver
  adds `tools/interop/qns/vtr-seccomp.yml` through `COMPOSE_FILE`, which gives it to the
  server service alone. The simulator and the peer keep Docker's default; the runner's
  `docker-compose.yml` is unchanged.
- **The driver** `tools/interop/interop_runner.py CASE PEER QUIC_HQ` runs one case through
  the runner's `InteropRunner`, reads its JSON result, and passes when the verdict is
  "succeeded" or the one `FINDINGS` lists for that case and peer (a listed finding that
  succeeds fails, so the list stays true). It stops a case at 55 s and removes the
  runner's containers. The cases, whose ctest runs each, and the endpoint's test cases
  are one list, `tools/interop/qns/runner_cases.txt`, which CMake, the driver and
  `run_endpoint.sh` read. `--sweep QUIC_HQ` runs them all and prints each one's seconds
  and the total. Unit test `tools/tests/test_interop_runner.py`, mutations
  `tools/tests/interop_runner_mutations.json`.
- **The ctests** `quic_runner_<peer>_<case>` (libraries/net/quic/CMakeLists.txt), labelled
  `interop-runner`, one at a time (`RESOURCE_LOCK`: the runner's containers have fixed
  names). `tools/ci/run.py` leaves the label out of every preset's stage and runs it in
  the last line's `interop-runner` stage on linux-gcc.
- **Dropped by name, each over a minute here:** handshakeloss (quic-go 33.4 to 73.4 s,
  ngtcp2 59.5 to 69.1 s) and handshakecorruption (quic-go 46.9 to 86.1 s, ngtcp2 121.4 s
  and over), against both peers: fifty handshakes each through a lossy link.
- A development tool only: nothing of the runner is linked into a library, an example or
  an image.

## Consequences
- The set is 40 tests, 20 cases against each peer: 571.9 s on 2026-12-23 (each case's
  wall time, one after another, with the machine otherwise idle but for this worker's
  editor), inside the last line's 60 minutes beside its other stages.
- Moving the runner or an image means editing the fetch script, the driver's `IMAGES` and
  this record, then rerunning the set and updating the findings and the plan.
- The tests need Docker and network access once (the fetch), and Docker after.

## Evidence
Runs of 2026-12-23 (Docker 29.1.3, rootless user in the docker group; times are each
case's own run):
- Succeeded against both peers: handshake (7.7, 7.6 s), transfer (17.8, 18.1),
  longrtt (11.2, 11.2), chacha20 (11.1, 11.0), multiplexing (25.7, 26.3), retry (7.9,
  8.0), resumption (7.7, 7.8), blackhole (20.3, 20.6), keyupdate (12.0, 12.4),
  amplificationlimit (9.0, 12.2), transferloss (14.9, 16.6), transfercorruption (15.4,
  15.0), ipv6 (8.1, 8.0).
- Fixed on the way: `quic_hq` held its server's whole Handshake flight in 8 KiB, so the
  amplificationlimit case's nine-certificate chain failed with internal_error; it now
  has 32 KiB. It bound IPv4 only (ipv6 failed); `--any` is now one dual-stack socket. Its
  four slots were held by connections whose CONNECTION_CLOSE was lost until their idle
  timeout (`--slots`). A server receiving a client Initial that repeats CRYPTO data it
  has resends its unacknowledged Initial and Handshake packets at once, at most three
  times a connection (RFC 9002 6.2.3; `quic_connection_test`): handshakeloss against
  quic-go otherwise lost the handshake to quic-go's ten-second handshake limit.
- Findings, each in `FINDINGS` and phase 11: ecn (quic-go unsupported, ngtcp2 failed: quic
  sends no ECN codepoints, RFC 9000 13.4); rebind-port and rebind-addr (failed against
  both: the runner finds no PATH_RESPONSE in the client's capture for each PATH_CHALLENGE,
  and against quic-go no PATH_CHALLENGE in the first server packet on the new path, though
  ngtcp2's log shows each challenge answered: Wireshark fails to decrypt those packets;
  not yet explained); zerortt (no 0-RTT), v2 (RFC 9369), connectionmigration (the server
  offers no preferred_address, RFC 9000 9.6): unsupported against both, as
  `run_endpoint.sh` refuses them.

## Amendments

- **A1. The http3 case runs hello-web's HTTP/3 path (2026-12-23).** The image holds
  `hello_web_qns` (`examples/hello-web/qns/qns.cpp`) beside `quic_hq`, and
  `run_endpoint.sh` serves the http3 case with it: web-host's `h3_service` (what every web
  host's `web::h3` serves through) on an io_uring UDP socket, with the runner's chain as
  concatenated DER and its key as hex (`linux_tls.hpp`), and a streaming handler of
  `/www`'s files in the program. quic still depends on no http: the driver takes the
  second binary as an optional argument, which the http3 case requires, and
  `examples/hello-web/CMakeLists.txt` registers that case's two tests. It succeeds
  against both peers (`quic_runner_quic_go_http3` 14.8 s, `quic_runner_ngtcp2_http3`
  13.1 s, 2026-12-23).
