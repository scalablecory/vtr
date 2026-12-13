# 0021: Entropy sources, secrets and keyed hashing

- Status: accepted
- Date: 2026-12-07
- Phase: 6b
- Governs: `hal/aarch64/`, `hal/bcm2835/`, `hal/x86_64/`, `libraries/core/random/`,
  `libraries/net/dhcp/`, `libraries/net/mdns/`, `libraries/net/netstack/`

## Context
The post-M1 review found the TCP ISN keyed by a hard-coded constant mixed with a
non-cryptographic function, the DHCP transaction ID seeded from a constant (or the TSC on
the image), and DHCP jitter derived from the xid stream. RFC 6528 asks for a keyed PRF,
RFC 2131 4.1 for random xids and jitter, RFC 6762 8.1 for a random initial probe delay,
RFC 6056 for unpredictable ephemeral ports. Phase 10 brings real cryptography; M1b needs
unpredictable values now, from an entropy source with three implementations behind one
contract (plan rule for I/O abstractions).

## Alternatives
- Wait for phase 10's crypto for a PRF: leaves M1b with predictable ISNs.
- A cryptographic hash (SHA-256, BLAKE2s) now: more code than the use needs, and phase 10
  owns those primitives.
- SipHash-2-4: a 128-bit-key PRF designed for short inputs (hash-flooding defense, the
  Linux kernel uses it for ISNs and port offsets); about 60 lines, freestanding, and fast
  on a 12-byte four-tuple.
- Entropy per use (read RDRAND for every xid): slow, can fail mid-protocol, and spreads
  failure handling across libraries.

## Decision
- A portable `random` library: the `entropy_source` concept (`bool fill(span)`),
  `entropy_ref`, SipHash-2-4 with `derive()` for domain-separated subkeys, and
  `random::generator`, a SipHash counter-mode DRBG with fast key erasure every 2^16
  outputs. Three sources pass `random::testing::entropy_contract`:
  `platform::cpu_entropy` (RDSEED, then RDRAND; bounded retries, repetition-count test,
  rejection of all-zero and all-ones words; the policy is `random::hardware_source`,
  tested on the host with a scripted fake), `random::getrandom_source` (the hosted
  `random-linux` library), and `random::seeded_source` (`sim::entropy`, deterministic).
- A composition reads entropy once at start-up into a root generator and draws every
  secret from it. Failure to read entropy is fatal at start-up.
- Secrets are config fields of type `random::key`, which has no default constructor:
  `net::stack_config::secret`, `dhcp::config::seed`, `mdns::config::seed`. Omitting one
  from a designated initializer does not compile (checked by `static_assert`s in the
  tests).
- The stack derives subkeys from its secret: ISN = 4 us clock + SipHash(isn key, four
  tuple) (RFC 6528); ephemeral ports by RFC 6056 algorithm 3 (SipHash of the destination
  under the port key as the offset, a counter advancing per attempt).

## Consequences
- The ISN deviation in decision 0019 is closed. SipHash is a PRF, not a vetted
  long-term-key DRBG; phase 10 may replace the generator's core without changing its API.
- Every composition and test that builds a stack, DHCP client or mDNS responder must
  supply keys; tests use `random::seeded_source` or fixed keys, so runs stay reproducible.
- Pay-for-use: `random` is header-only; a composition pays for SipHash only where a
  consumer is instantiated. The generator is 24 bytes per DHCP client and mDNS responder.
  The stack keeps two derived 16-byte keys.
- The host used for development has RDRAND but no RDSEED, so the QEMU test exercises the
  fallback; the RDSEED path is covered by the host test of `hardware_source`. QEMU 8.2's
  TCG models RDSEED but not x2APIC, so the platform cannot boot under it; revisit with
  QEMU 9 or on hardware (phase 15).

## Evidence
- `random_test`: SipHash-2-4 reference vectors (paper appendix A), generator uniformity,
  rekeying, hardware-source retry, fallback and health-check cases.
- `entropy_contract_qemu`, `random_linux_test`, `simulation_contracts_test`: the contract
  on all three implementations (2026-12-07).
- `netstack_test` "ISNs are keyed per stack", "ephemeral ports follow RFC 6056".
