# Phase 10: Crypto, X.509, TLS (M4)

Libraries: `crypto`, `x509`, `x509-crypto` (x509's verifier on crypto), `tls`, in the
`security` area (decision 0045).

- [ ] Established primitives only, constant-time, with CPU acceleration selected at
      initialization. Validation against published test vectors. Broken down (Claude,
      under the delegation, 2026-12-11; decision 0045):
  - [ ] `crypto` skeleton, the `security` area, SHA-256/384/512, HMAC, HKDF
        (FIPS 180-4 and CAVP vectors, RFC 4231, RFC 5869), benchmarks.
  - [x] Constant-time check: a ctest target... (done: plan/done/phase-10-tls-m4.md)
  - [x] ChaCha20-Poly1305... (done: plan/done/phase-10-tls-m4.md)
  - [x] AES-128/256-GCM: bitsliced software AES... (done: plan/done/phase-10-tls-m4.md)
  - [x] Constant-time multiprecision core... (done: plan/done/phase-10-tls-m4.md)
  - [x] HMAC-DRBG (SP 800-90A) seeded from the platform entropy source.
  - [ ] The review of crypto and x509 (`plan/reviews/2026-12-11-p10-crypto-x509.md`,
        2026-12-11; 14 findings), each fix landing with a test that failed first
        (shown with `tools/mutate.py`):
    - [x] P10C-1: a moved-from DRBG refuses to... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-2: directoryName constraints... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-3: the PSS salt length is bounded... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-4: keyUsage with trailing zero bits... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-5: pathLenConstraint without cA is `bad_extension` (`x509_certificate_test`);
    - [x] P10C-6: the verifier on `vtr::crypto` is... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-7: `crypto_ct_test_O2`, `_Os` and `_limb32` (32-bit limbs at -O3) beside... (done: plan/done/phase-10-tls-m4.md)
          - [ ] the AArch64, Cortex-M33 and RV32 builds checked, once valgrind or an
                equivalent runs on them;
    - [x] P10C-8: with AES and carry-less... (done: plan/done/phase-10-tls-m4.md)
    - [x] P10C-9: the nonce-reuse rule in the AEAD headers and the crypto README;
    - [x] P10C-10: `reference_identity` copies the host name (`x509_hostname_test`);
    - [x] P10C-11: `verify_options::max_name_comparisons`... (done: plan/done/phase-10-tls-m4.md)
    - [ ] P10C-12: benchmark numbers, on a quiet machine (2026-12-11: load 30 to 65 all
          session, not measured; `x509_crypto_bench` added);
    - [x] P10C-13 and P10C-14: tests that kill... (done: plan/done/phase-10-tls-m4.md)
- [x] An entropy source on each native target. (done: plan/done/phase-10-tls-m4.md)
      - [ ] The constrained profiles, which have no TRNG under QEMU (the AN505 has none;
            Hazard3 has no Zkr): the RP2350 TRNG driver against its register model, moved
            to phase 13f's TRNG item on 2026-12-13 (the owner), so this phase does not
            wait for it.
- [x] X.509 parsing and path validation: a DER... (done: plan/done/phase-10-tls-m4.md)
- [ ] TLS 1.3 state machines, record layer, ALPN and resumption behind a crypto-provider
      interface: client and server, HelloRetryRequest, SNI, PSK tickets, KeyUpdate,
      close_notify (RFC 8448 traces as vectors); not 0-RTT or client certificates
      (decision 0045). Broken down (Claude, under the delegation, 2026-12-11; decision 0047):
  - [x] `tls` skeleton; key schedule over... (done: plan/done/phase-10-tls-m4.md)
  - [x] Record layer: framing, inner plaintext and... (done: plan/done/phase-10-tls-m4.md)
  - [x] Handshake message codec and reassembly... (done: plan/done/phase-10-tls-m4.md)
  - [x] Client and server state machines over a... (done: plan/done/phase-10-tls-m4.md)
  - [x] Adversarial review of `tls`, `tls-stream`... (done: plan/done/phase-10-tls-m4.md)
  - [x] Fixes for that review, each with the test that failed first (placed by Claude... (done: plan/done/phase-10-tls-m4.md)
    - P10T-5: tests that fail when a secret is not wiped (client `c_hs_`, server
      `master_`). Done (2026-12-11): the secrets are read through pointers to member of
      a test-only derived class (no accessor in the library), the ECDHE key found by
      scanning the object; every wipe (client `c_hs_`, `s_hs_`, `master_`, share;
      server `c_hs_`, `s_hs_`, `master_`) killed by a mutation.
      - [ ] A test of the server's `c_ap_` wipe (none yet: the same secret stays in its
            read key until a KeyUpdate).
- [ ] Interoperability testing, fuzzing and an independent security review before any
      production claim.
- [x] Write options through TLS (phase 7 contract)... (done: plan/done/phase-10-tls-m4.md)
- [x] HTTPS integration; verification that a... (done: plan/done/phase-10-tls-m4.md)

- [ ] Carried from phase 9's review (Claude, under the delegation, 2026-12-11; ids in
      `plan/reviews/2026-12-11-p9-*.md`):
  - [x] IPv6 flow labels (RFC 6437, RFC 8200 3's SHOULD)... (done: plan/done/phase-10-tls-m4.md)
  - [x] Resolver TCP fallback (RFC 7766) for... (done: plan/done/phase-10-tls-m4.md)
  - [x] The dhcp "TCP on a link under 576" hazard... (done: plan/done/phase-10-tls-m4.md)
  - [x] `sync_rings_test` timed out at 600 s on... (done: plan/done/phase-10-tls-m4.md)
  - [ ] Benchmark numbers for the phase 9 paths (steering, segmentation, SYN cookies, TCP
        bursts and SACK/RACK repair, `try_push_with`), on a quiet machine (P9R-14,
        P9D-13).
  - [ ] Hazards recorded, no fix possible in the design: two IPv6 reassembly slots an
        off-path sender can keep busy (P9V6-16). Surviving mutations shown unobservable
        through the API: TCP SYN to a joined multicast group (review M1), dns
        "cancelable send" on the native stack (P9A-16). P9R-10's spin cannot be mutated
        (the mutant hangs). `segmenting_tap_device` is in no composition yet (P9R-3).
  - The `ntp_full_interop_chrony` miss under load (an NTP discipline bug) moved to
    phase 13 on 2026-12-13 (the owner): it is not about HTTPS. The test passes at its
    50 s size, so the tiers below do not wait for the fix.
  - [x] Fit the test tiers (the owner, 2026-12-12; `tools/ci/run.py`). (done: plan/done/phase-10-tls-m4.md)
        - [ ] The GitHub workflows run: not pushed (pushing is the owner's), so neither
              has run.
        - [ ] `tools/ci.sh status last-line` shows everything passed at one tree. The
              stages passed at different trees; the owner moved the last-line validation
              to once M5 is done, because the runs took too long.

- [x] M4 itself (declared 2026-12-13): the M1 web application (`examples/web-app`) serves HTTPS with TLS 1.3... (done: plan/done/phase-10-tls-m4.md)
  - [ ] The AArch64 TLS image tested (no test runs it).
  - [x] M4R-1 (blocker): peers that stop... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-2: `accept_plain` in TLS builds... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-3: `linux_tls.hpp` wipes the key scalar with `crypto::wipe` (the `memset` is... (done: plan/done/phase-10-tls-m4.md)
        - [ ] A test that observes these wipes (none can today: they are `crypto::wipe`'s
              volatile stores).
  - [x] M4R-4: the plaintext footprint gates... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-5, M4R-6: a test of the 10 s handshake... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-7: a shipped/test split for the TLS... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-8: intermediates in the image's... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-9: follows P10T-1's fix... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4R-10, M4R-11: the timer and frame sizing comments for TLS builds; `abort()` for... (done: plan/done/phase-10-tls-m4.md)
        - [ ] `abort()` on those platforms exercised: no TLS build on them yet.
  - [x] M4RR-1 (blocker): closed connections a... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-2: with SYN cookies on, a SYN on a... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-3: a zero-window closed connection... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-4: the shipped TLS image built... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-5: the Linux TLS startup checks had... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-6: frame pools unmeasured with 24 TLS... (done: plan/done/phase-10-tls-m4.md)
  - [x] M4RR-7: `tools/mutate.py` took a test's... (done: plan/done/phase-10-tls-m4.md)
- [ ] From the gap review (`plan/reviews/2026-12-11-gaps/`; placed by Claude under the
      delegation, 2026-12-11):
  - [x] TLS exporters (RFC 8446 7.5, the RFC 5705 interface) in `tls`, needed by NTS in... (done: plan/done/phase-10-tls-m4.md)
        - [ ] The other half of this item, AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`:
              moved to phase 13's NTS item on 2026-12-13 (the owner), since only NTS
              uses it.
  - [ ] The handshake runs through an interface that either a record layer or QUIC can
        sit behind. For QUIC that means handshake bytes in CRYPTO frames, secrets per
        encryption level, the `quic_transport_parameters` extension, and header
        protection from raw AES and ChaCha20 blocks (RFC 9001; GAP-8). Check this
        against what phase 11's `quic` already does.
  - Moved on 2026-12-13 (the owner), since neither gates M4: EDNS(0) and DNS over TLS
    (GAP-5) to phase 11, beside DNS over HTTPS and QUIC; post-quantum hybrid key
    exchange (GAP-6) to phase 12b.
  - [x] External test evidence (`plan/rules.md`, GAP-35 to GAP-37)... (done: plan/done/phase-10-tls-m4.md)

Decision to close: crypto provider contracts (decision 0045, proposed).

Exit criteria: M4 reached.
