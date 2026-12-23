# 0089: TLS external test tools: tlsfuzzer, testssl.sh, OpenSSL as a peer

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-13; the owner
  has not reviewed it; the number may change when the branch merges)
- Date: 2026-12-13
- Phase: 10
- Governs: `examples/https/`, `libraries/security/tls/`, `tools/interop/fetch-testssl.sh`,
  `tools/interop/fetch-tlsfuzzer.sh`

## Context
`plan/rules.md` "External test evidence" asks every protocol library for a behaviour
checklist from other implementations' tests, the known conformance suites for its
protocol, and a real peer for each role, and rule 2 asks for a decision record for each
external suite or peer: what it is, its licence, how it is pinned and fetched, and that it
never links into a library. Phase 10's item for M4 names BoGo or tlsfuzzer against the
server, `openssl` in both roles and testssl.sh against the HTTPS composition.

OpenSSL is already in the tests (decision 0045: libcrypto verifies RFC 8448's RSA-PSS
signatures in `tls_trace_test`; `tls_interop` and `https_interop` run `openssl s_client`
and `s_server`), from the system's package, OpenSSL 3.0.13 on the development machine.

## Alternatives
- BoGo (BoringSSL's Go test runner) through a shim: the largest TLS suite, but it needs
  a shim binary speaking its flag protocol (several hundred flags), a Go toolchain and a
  BoringSSL checkout; most of its tests are TLS 1.2, DTLS or BoringSSL extensions. Its
  TLS 1.3 behaviours were surveyed instead
  (`research/protocols/compliance/surveys/rfc8446.md`), and the gaps it found
  became tests of our own.
- tlsfuzzer: Python, a script per behaviour, each a set of named probes, written against
  a server on a port. No shim: it drives the HTTPS composition as a real client would.
  Its scripts assume an RSA server key; a wrapper (below) adapts their
  signature_algorithms lists.
- testssl.sh: a bash scanner of a server's protocols, suites, groups, certificate and
  known vulnerabilities; the usual operational check of an HTTPS server.

## Decision
- **tlsfuzzer** (github.com/tlsfuzzer/tlsfuzzer, GPL-2.0 per its LICENSE and setup.py, no
  releases) at commit 51aad6e9ae42f5b045fa9b76129fe0746631784d, with tlslite-ng 0.9.0b2
  (LGPL-2.1, the version its `requirements.txt` pins), ecdsa 0.19.2 (MIT) and six 1.17.0
  (MIT) as wheels. `tools/interop/fetch-tlsfuzzer.sh` downloads them, checks each against
  the SHA-256 it records (the wheels' are PyPI's published digests; the source archive's
  was taken at the first fetch) and makes a venv in `~/.local/opt/tlsfuzzer-51aad6e`.
  `examples/https/tlsfuzzer_test.py` (ctests `https_tlsfuzzer_1` to `_3`, a third of the
  scripts each) runs the TLS 1.3 scripts against `https serve` and, for the P-384 and
  Ed25519 keys and the echo scripts, `tls_interop_peer`. `examples/https/tlsfuzzer_run.py`
  runs one script with its signature_algorithms lists given our servers' schemes in place
  of rsa_pss_pss_* (the hello keeps its size); nothing else of a script changes, and no
  tlsfuzzer code is in the repository.
- **testssl.sh** (github.com/testssl/testssl.sh, GPL-2.0) release 3.2.5, the source
  archive checked against the SHA-256 recorded in `tools/interop/fetch-testssl.sh` (no
  digest is published; taken at the first fetch), unpacked to
  `~/.local/opt/testssl-3.2.5`. `examples/https/testssl_test.py` (ctests `https_testssl_1` and `_2`, half the checks each)
  scans `https serve` and checks its findings against the expected ones.
- **OpenSSL** as a peer stays the system's package (3.x), as decisions 0045 and 0048
  have it.

All three are development tools: nothing of them is linked into a library, an example or
an image. Each test exits 77 (a skip, never a pass) when its tool is missing. Each failure
either became a fix with a test of our own that reproduces it without the tool (rule 3)
or is listed in the test with its reason (a feature outside decision 0045, a limit of
decision 0047), and the matrix says the same.

## Consequences
- A tool moves only by editing its fetch script's version and digest, then rerunning the
  test and updating the lists and the matrix.
- The tests need network access once (the fetch) and nothing after.
- tlsfuzzer's scripts change between commits; a script renamed or removed shows up as a
  failure with no summary, not a silent skip.
- Revisit if a BoGo shim becomes cheap (the client needs a suite of the same reach: today
  `tls_interop` and the survey's tests cover it), or if a script needs a server feature
  we add later (client certificates, external PSKs).

## Evidence
- tlsfuzzer at the commit above, run 2026-12-13 against `https serve` (results in
  `research/protocols/compliance/rfc8446.md`, "External suites"); it found nine
  deviations, all fixed with tests of our own (the D.5 legacy_version, empty alerts,
  many unknown extensions or shares, early_data in a second ClientHello, the second
  ClientHello changed, a share outside supported_groups, a TLS 1.2 hello's short
  extensions block).
- testssl.sh 3.2.5 against `https serve`, 2026-12-13: grade A+, no unlisted finding.
- PyPI JSON for the three wheels (digests), read 2026-12-13.
- testssl.sh 3.2.5 release page, 2026-11-04.
