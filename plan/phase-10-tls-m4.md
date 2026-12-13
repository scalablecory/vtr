# Phase 10: Crypto, X.509, TLS (M4)

Libraries: `crypto`, `x509`, `x509-crypto` (x509's verifier on crypto), `tls`, in the
`security` area (decision 0045).

- [ ] Established primitives only, constant-time, with CPU acceleration selected at
      initialization. Validation against published test vectors. Broken down (Claude,
      under the delegation, 2026-12-11; decision 0045):
  - [ ] `crypto` skeleton, the `security` area, SHA-256/384/512, HMAC, HKDF
        (FIPS 180-4 and CAVP vectors, RFC 4231, RFC 5869), benchmarks.
  - [x] Constant-time check: a ctest target running the secret-handling operations
        under valgrind memcheck with secrets marked undefined; it fails on a planted
        secret-dependent branch (`crypto_ct_test`, `crypto_ct_planted`; 2026-12-11).
  - [x] ChaCha20-Poly1305 (RFC 8439 vectors, Wycheproof, Poly1305 edge cases against
        OpenSSL; `crypto_aead_test`, `crypto_aead_fuzz`; 2026-12-11).
  - [x] AES-128/256-GCM: bitsliced software AES and table-free GHASH; AES-NI with
        PCLMULQDQ and ARMv8 AES with PMULL selected from `crypto::cpu_features`
        filled by the HAL (FIPS 197, SP 800-38D vectors, Wycheproof).
  - [x] Constant-time multiprecision core (64- and 32-bit limbs), X25519 (RFC 7748),
        P-256 and P-384 ECDH and ECDSA with hedged RFC 6979 nonces, Ed25519 (RFC 8032),
        RSA PKCS#1 v1.5 and PSS verification (Wycheproof for each).
  - [x] HMAC-DRBG (SP 800-90A) seeded from the platform entropy source.
  - [ ] The review of crypto and x509 (`plan/reviews/2026-12-11-p10-crypto-x509.md`,
        2026-12-11; 14 findings), each fix landing with a test that failed first
        (shown with `tools/mutate.py`):
    - [x] P10C-1: a moved-from DRBG refuses to generate and to reseed (`crypto_drbg_test`
          "a moved-from generator refuses", source and destination, construction and
          assignment);
    - [x] P10C-2: directoryName constraints compare per RFC 5280 7.1 (RFC 4518
          preparation for ASCII values; anything else fails closed); decision 0046
          amended (`x509_path_test` name-constraint matrix);
    - [x] P10C-3: the PSS salt length is bounded before the sum (`crypto_rsa_test` "PSS
          salt lengths", `tools/crypto-vectors/rsa_pss_salt.py`);
    - [x] P10C-4: keyUsage with trailing zero bits is `bad_bit_string`
          (`x509_certificate_test`);
    - [x] P10C-5: pathLenConstraint without cA is `bad_extension` (`x509_certificate_test`);
    - [x] P10C-6: the verifier on `vtr::crypto` is the new library `x509-crypto`
          (`x509_crypto_test`); `x509_path_test` and `x509_limbo_test` (475 pass) check
          every real signature with it, OpenSSL only cross-checking;
    - [x] P10C-7: `crypto_ct_test_O2`, `_Os` and `_limb32` (32-bit limbs at -O3) beside
          `crypto_ct_test`. The AArch64, Cortex-M33 and RV32 builds stay unchecked until
          valgrind or an equivalent runs on them;
    - [x] P10C-8: with AES and carry-less multiplication guaranteed by the target, the
          portable AES and GHASH are not compiled and keys hold no bitsliced round keys
          (`crypto_aes_gcm_guaranteed_test`, `crypto_footprint_aes_guaranteed`);
    - [x] P10C-9: the nonce-reuse rule in the AEAD headers and the crypto README;
    - [x] P10C-10: `reference_identity` copies the host name (`x509_hostname_test`);
    - [x] P10C-11: `verify_options::max_name_comparisons` (16,384) bounds the
          name-constraint work (`x509_path_test` "max_name_comparisons");
    - [ ] P10C-12: benchmark numbers, on a quiet machine (2026-12-11: load 30 to 65 all
          session, not measured; `x509_crypto_bench` added);
    - [x] P10C-13 and P10C-14: tests that kill mutations M4 (a self-issued leaf), M15
          (the interval clamp) and M16 (the PSS length guard).
- [x] An entropy source on each native target. x86-64 (RDSEED/RDRAND) and AArch64
      (RNDR) exist. partial: the constrained profiles have no TRNG under QEMU (the AN505
      has none; Hazard3 has no Zkr); that part, the RP2350 TRNG driver against its
      register model, moved to phase 13f on 2026-12-13 (the owner), so this phase does
      not wait for it.
- [x] X.509 parsing and path validation: a DER reader, certificates (RFC 5280 profile),
      chain building to trust anchors, validity, basicConstraints, keyUsage and
      extendedKeyUsage, name constraints, host-name matching (RFC 6125/9525),
      signature verification through the provider (`x509-crypto` on `vtr::crypto`,
      review P10C-6). Fuzz targets with seed corpora.
- [ ] TLS 1.3 state machines, record layer, ALPN and resumption behind a crypto-provider
      interface: client and server, HelloRetryRequest, SNI, PSK tickets, KeyUpdate,
      close_notify (RFC 8448 traces as vectors); not 0-RTT or client certificates
      (decision 0045). Broken down (Claude, under the delegation, 2026-12-11; decision 0047):
  - [x] `tls` skeleton; key schedule over `crypto::hash` (RFC 8446 7.1 to 7.3, 4.6.1,
        KeyUpdate's secret), checked against all five RFC 8448 traces and SHA-384
        vectors from hashlib (`tls_key_schedule_test`; 2026-12-11).
  - [x] Record layer: framing, inner plaintext and padding, nonces, sequence and AEAD
        limits, change_cipher_spec compatibility, early-data skipping, every alert of
        5.1/5.2; RFC 8448's 27 protected records opened and resealed
        (`tls_record_test`, `tls_record_fuzz`; 2026-12-11).
  - [x] Handshake message codec and reassembly: the messages and extensions in scope,
        the 4.2 rules, every length at 0, 1, max, max + 1; RFC 8448's messages round
        trip (`tls_handshake_test`, `tls_handshake_fuzz`; 2026-12-11).
  - [x] Client and server state machines over a static provider (decision 0045):
        negotiation, HelloRetryRequest, SNI, ALPN, PSK tickets (sealed, rotated),
        KeyUpdate exchange (sent when `key_update_due()`), close_notify, alerts; waits
        for key exchange, signatures, the DRBG and x509. Sans-I/O, no transport adapter;
        decision 0047 amendment 1; RFC 8448 traces, client against server, a misbehaving
        peer, `tls_connection_fuzz`, `tls_interop` (OpenSSL 3), footprint gates; matrix
        `research/protocols/compliance/rfc8446.md` (2026-12-11).
  - [x] Adversarial review of `tls`, `tls-stream` and `examples/https` (fresh session;
        `plan/reviews/2026-12-11-p10-tls.md`, 2026-12-11): 4 confirmed bugs, 2 hazards;
        24 of 27 mutations killed.
  - [x] Fixes for that review, each with the test that failed first (placed by Claude
        under the delegation, 2026-12-11; done 2026-12-12, each fix's test killed by a
        mutation of it, 16 of 16; gates `tls` and `tls-stream` pass):
    - P10T-1: `tls-stream` ignores cancellation while waiting for room in `out`
      (`read`, `handshake` and its failure path); a peer sending KeyUpdates and never
      reading holds an HTTPS slot for good. The tls-stream cancellation claim is
      partial until then. Fixed (2026-12-11): the wait cancels the pump's transport
      write and the operation completes (`tls_stream_test`, "a read waiting for room in
      `out` observes its cancel token", "a handshake waiting for its flight to leave ...",
      "a failed handshake waiting for its alert to leave ...").
    - P10T-2: the client keeps `master_` and its X25519 share after the handshake; wipe
      them as the server does. Decision 0047's "secrets wiped" is partial until then.
      Fixed (2026-12-11): the share is dropped once agreed, `master_` wiped with the
      handshake secrets (`tls_connection_test`, "the client wipes its handshake and
      master secrets and its ECDHE key after the handshake").
    - P10T-3: with record_size_limit, a rejected 0-RTT record over the limit ends the
      handshake; skip it first (RFC 8446 4.2.10). `rfc8449.md` row 4 and `rfc8446.md`
      row 36 partial until then. Fixed (2026-12-11): the limit is checked before
      opening only when no early data is being skipped, and after opening otherwise
      (`tls_peer_test`, "server: rejected early data larger than its record_size_limit
      is skipped ...").
    - P10T-4: the server reports a client's plaintext alert after a refused ServerHello
      as its own unexpected_message. `rfc8446.md` row 75 partial until then. Fixed
      (2026-12-11): from installing the client's handshake key until a record opens
      under it, an unprotected alert is the client's (`receive_rules::
      plain_alert_allowed`; `tls_connection_test`, "a client's plaintext alert after a
      refused ServerHello is the peer's alert at the server"; `tls_record_test`, "an
      unprotected alert under a read key ...").
    - P10T-5: tests that fail when a secret is not wiped (client `c_hs_`, server
      `master_`). Done (2026-12-11): the secrets are read through pointers to member of
      a test-only derived class (no accessor in the library), the ECDHE key found by
      scanning the object; every wipe (client `c_hs_`, `s_hs_`, `master_`, share;
      server `c_hs_`, `s_hs_`, `master_`) killed by a mutation. The server's `c_ap_`
      wipe is not tested: the same secret stays in its read key until a KeyUpdate.
    - P10T-6: `examples/https` takes its private key on the command line and does not
      wipe its copies; read it from a file and wipe. Fixed (2026-12-11): `serve
      --key-file K` reads the key's 32 bytes unbuffered into a `crypto::secret`, wiped
      once the signer holds it; `interop_test.py` writes the file mode 0600
      (`https_interop`).
- [ ] Interoperability testing, fuzzing and an independent security review before any
      production claim.
- [x] Write options through TLS (phase 7 contract): `flush` seals buffered plaintext
      into records and flushes the transport; `flush_and_shutdown_write` also sends
      close_notify (TLS 1.3 half-close, RFC 8446 6.1), coalesced with the last record
      and the TCP FIN where possible. `tls-stream`, a byte_stream over any byte_stream
      (decision 0047 amendment 2), passing the stream contract suite
      (`tls_stream_test`; 2026-12-11). With it, the RFC gaps the client and server had
      left to the caller: session binding to the server name and ALPN (4.6.1), exporters
      (7.5), record_size_limit (RFC 8449), the 2^32 tickets-per-key limit tested.
- [x] HTTPS integration; verification that a plaintext-only build contains no TLS code or
      per-connection state. `examples/https`: http over `tls-stream` on io_uring
      (`https_runs`) and on the native stack in the simulator with link faults
      (`https_sim`), curl and `openssl s_server` interop (`https_interop`),
      `https_footprint_plaintext` (2026-12-11).

- [ ] Carried from phase 9's review (Claude, under the delegation, 2026-12-11; ids in
      `plan/reviews/2026-12-11-p9-*.md`):
  - [x] IPv6 flow labels (RFC 6437, RFC 8200 3's SHOULD) and an ICMPv6 echo request API
        (RFC 4443 4.1's SHOULD): `rfc8200.md` row 3 and `rfc4443.md` row 28 are `not
        offered`; the owner's "no RFC deviations" asks for both (P9V6-19). Done
        2026-12-11: TCP connections (cookie SYN-ACKs and resets too), UDP flows and echo
        identifiers carry a nonzero 20-bit label, SipHash of the 5-tuple under a subkey of
        `stack_config::secret`, on every packet and fragment; ND, MLD and errors carry 0;
        received labels are ignored. `stack::ping` serves both families (IPv4 had no echo
        client either: `rfc1122.md` rows 55 and 60 met too), returns the reply's source,
        data and RTT, waits until its token ends it, and links only into a composition
        that pings (one pointer in the stack; `netstack_udp_only` forbids the symbols).
        Rows 3 (8200), 28 and 34 (4443) met.
  - [x] Resolver TCP fallback (RFC 7766) for truncated answers: `rfc1035.md` row 22 is
        partial (P9A-17). Done 2026-12-11: `dns::resolver`'s `Streams` parameter (a
        `stream_source`: `net::tcp_stream_source`, `net::tcp6_stream_source`,
        `uring::tcp_stream_source`, each passing the new stream source contract) asks a
        truncated answer again over TCP, length-framed, one connection per retry, bounded
        by the attempt's wait and the pool's lease; tested against a scripted TCP server
        that answers, refuses, resets, stalls, sends a short or oversize length, ends early,
        truncates again or answers another ID. Row 22 met; RFC 7766 rows 24 to 28 added.
        Off by default (`no_streams`, pay-for-use): no composition uses it yet.
  - [x] The dhcp "TCP on a link under 576" hazard: TCP now bounds a peer's default MSS by
        `config::mss` (P9A-7); `set_interface_mtu` must also lower `config::mss` from a
        DHCP-given MTU before the hazard leaves the dhcp README and CHANGELOG. Done
        2026-12-11: new connections already offered `mtu - 40`; live ones now take it too
        through `tcp::connection::set_link_mtu` (no 536 floor), so the hazard is gone
        (netstack_ipv4_test "an interface MTU under 576 bounds a live connection's
        segments"; three mutations killed). What a live connection advertised in its SYN
        cannot change (RFC 9293 3.7.1).
  - [x] `sync_rings_test` timed out at 600 s on every preset at load 30 to 60 (it passed
        in 524 s at load 17): rerun on a quiet machine, and size the model test so it
        has margin (P9D-13's change is not the cause: the base version also timed out).
        Done 2026-12-11: the wake-flag model case took over 900 s at -O0 and 17 s at -O2;
        the test is built with -O2 in every preset (27 s on linux-gcc, 131 s on
        linux-asan, at load 10 to 20). 2026-12-12: the model threads are fibers, not OS
        threads (7 s on linux-gcc, 15 s on linux-asan; the same schedules).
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
  - [x] Fit the test tiers (the owner, 2026-12-12; `tools/ci/run.py`). Inner loop under 5
        minutes, outer under 20, last line under 60. Before M4 is declared, `tools/ci.sh
        status last-line` must show everything passed. The 31 tests over a minute on
        linux-gcc are defects to shrink or split, not reasons to raise a limit. 22 of them
        are web-app twin scenarios (`m1_sim_https_slow_readers` 319 s, the
        `m1_sim_https_exhausted_*` cases 126 to 200 s each, `m1_sim_https` 114 s); also
        `sync_rings_test` 311 s, `gpsdo_test` 182 s, `ntp_full_interop_chrony` 177 s and
        `crypto_ecdsa_test` 96 s. Done 2026-12-13 for six of them, alone on linux-gcc and
        linux-asan at load 3 to 15: `sync_rings_test` 7 s and 15 s (fibers);
        `gpsdo_test` 16 s and 38 s (-O2); `crypto_ecdsa_test_1` to `_6` and
        `crypto_rsa_test_1` to `_4` (vtr_test SHARDS) at most 9 s and 37 s;
        `tls_connection_test` 6 s and 24 s; `ntp_full_interop_chrony` split from
        `ntp_full_interop_chrony_server` (17 s and 18 s), both clients at once: 53 s and
        53 s, over the 40 s aimed at: our client needs 20 to 40 s to settle (the chrony
        item, now in phase 13).
        Under ASan the long scenarios run at a small size: the full size
        runs on linux-gcc and linux-clang. Web-app twin part done 2026-12-13: the fault
        matrices run one test per row, the scenarios run at the smallest sizes that keep
        their claims and the mutations their documents cite (all still killed), smaller
        under ASan (`sanitized` in `sim.cpp`); every twin test under 30 s alone on
        linux-gcc and under 60 s on linux-asan, `tools/ci.sh inner examples/web-app` in
        about four minutes (examples/web-app/README.md). Open from that work:
        `interop_linux_tap` (a Python interop test, 60 to 94 s) was over a minute (done
        2026-12-13: the impairment rows split off three to a test, as for `interop_uefi`;
        22 s, 30 s and 35 s alone on linux-gcc at load about 6);
        `examples/web-app/sim.cpp` grew past its soft size limit (2,589 lines) and needs
        splitting (now on `plan/upkeep.md`'s split list; split 2026-12-13 into
        `examples/web-app/sim/`); and under ASan the keyupdate case runs 3 clients (not every HTTPS
        slot) and the budget case 26 hogs (not 30), while linux-gcc and linux-clang
        keep the full sizes. The GitHub workflow still runs whole stages
        cold: give it the tiers, with ccache and `build/ci-state/` cached between runs.
        2026-12-13, untested (not pushed; pushing is the owner's): `ci.yml` runs the
        outer tier on every push, one stage per job (`ci.sh outer --only`), and
        `scheduled.yml` the last line nightly, both through
        `tools/ci/setup-github.sh`, with ccache cached. The ledgers are not cached: they
        fingerprint by size and modification time, which a fresh checkout changes, so a
        cached ledger would match nothing (the item's own suggestion was wrong there).
        Also open (2026-12-13):
        - The linux-tsan build failed to link. `tests/audio-model/contour_model_test.cpp`
          (from the Contour merge, f7be1444) defined its own `operator new` and
          `delete`, which clash with TSan's runtime. Done 2026-12-13: under TSan the test
          counts C++ allocation through the sanitizer's malloc hooks (a muted hook is
          killed by `tools/mutate.py`); linux-tsan builds. The threaded tests run under
          TSan again in the outer run below.
        - The GPSDO HAT merge (03e39a1a) had only been configured and checked for
          dependencies and compliance, not built or tested on any preset. 2026-12-13:
          the whole tree builds on linux-gcc, and `tools/ci.sh inner` passes for each of
          its components (rp2350, sciosense, skyworks, ti, gpsdo, rp2350-gpsdo-hat). The
          other presets come with the outer and last-line runs below.
        - The first outer runs (2026-12-13, load 15 to 17) found three more tests over a
          minute. Done 2026-12-13: the GPSDO twin tests (`gpsdo_hat_twin_test` 288 s,
          `gpsdo_ensemble_test` 252 s, `clocksim_hat_loop_test` 171 s,
          `gpsdo_capture_test` 90 s, all header-only simulations) build at -O2 as
          `gpsdo_test` does: 7 to 21 s alone. `sync_rings_test` timed out under TSan;
          it runs as three shards, and under TSan the wake flag's model search runs its
          first 15000 of 85150 schedules (the other presets run them all): 0.7 to 3.5 s
          per shard. `ntp_interop_ntpsec` was skipped for want of ntpsec: fetched with
          `tools/interop/fetch-ntpsec.sh`, it passes in 8 s. And `tools/ci.sh inner` ran
          no tests of a new module, whose executables ctest cannot name before they are
          built: it now builds every executable in their directory.
        - What is left before M4 is declared: run `tools/ci.sh outer`, then
          `last-line`, until `status last-line` shows everything passed, fixing what
          they find; then declare M4. (Phase 9 was closed on 2026-12-13 by the owner,
          ahead of this run: it had no open item, and what its review left is here.)
          Done 2026-12-13. The outer tier passed. Every last-line stage passed at least
          once, after fixes to the ASan twin limits, the linux-aarch64 test commands and
          three READMEs, though not all at one tree. The owner then moved the last-line
          validation to once M5 is done, because the runs took too long, and M4 was
          declared ([milestones.md](milestones.md#m4-definition)).

- [x] M4 itself (declared 2026-12-13): the M1 web application (`examples/web-app`) serves HTTPS with TLS 1.3
      and plain HTTP at the same time (the owner, 2026-12-11): port 443 and port 80 from
      the same handlers, under one stated connection budget, with neither listener able
      to starve the other. It does so in each of its compositions: Linux io_uring, Linux native stack over TAP, the
      UEFI image on QEMU, and the simulated twin. Its certificate and key come from
      configuration, with no default. The plaintext builds stay free of TLS, x509 and
      DRBG code under the m1 footprint gates, and the TLS builds have positive controls.
      The `examples/https` example (2026-12-11) is the first step; it isn't the M1
      application. Done 2026-12-11: the TLS builds `web_app_linux_tls`, `web_app_tap_tls`,
      `web_app_uefi_tls` and the twin `m1_sim_https` (`examples/web-app/https.hpp`; a
      32-connection budget, 8 guaranteed per listener); tests `m1_linux_sockets_https`,
      `m1_linux_tap_https`, `m1_uefi_https`, `m1_sim_https`, `m1_sim_https_budget`; gates
      `m1_footprint_*_tls` and the plaintext gates' TLS forbids. The evidence is in the
      [M4 definition](milestones.md#m4-definition). untested: the AArch64 TLS image.
      partial (review `plan/reviews/2026-12-12-m4-web-app-https.md`, 2026-12-12): no
      starvation holds only on Linux io_uring (M4R-1). Fixes, each with the test that
      fails first (placed by Claude under the delegation, 2026-12-12):
  - [x] M4R-1 (blocker): peers that stop acknowledging after the server's FIN keep
        FIN-WAIT-1 entries for minutes, fill the native stack's TCP table and starve the
        other port (TAP, UEFI, twin). Reclaim orphaned closing connections under table
        pressure (RFC-conformant: an abort of a connection the application has closed)
        and keep a listener's reserve in the table, not only in the app budget.
        Done 2026-12-12 (decision 0064, proposed): on a full table the stack resets the
        closed connection whose peer stopped acknowledging (timed out at least once, or
        held by a zero window) and reuses its slot (`tcp_orphans_reset`); a stalled
        connection no longer counts as draining. Entries no application holds are then
        reclaimable or evictable, so the table of 48 (budget 32, backlogs 16) keeps each
        listener's reserve. Tests: `netstack_ipv4_test` "a closed connection whose peer
        stopped acknowledging is reset for a new one on a full table" (with and without
        cookies), `m1_sim_https_vanishing` (56 peers vanish on 443, then 56 on 80: before,
        plain ok 0 and failed 909 in three minutes; after, ok 1,463 / failed 0, HTTPS ok
        55 / failed 0), `m1_test.py --https` (56 peers on 443 cut off by nftables, then
        HTTP). Mutations killed: the reset removed (both tests), every closing connection
        counted stalled (netstack). Cost: 272 bytes of code, one 8-byte counter.
  - [x] M4R-2: `accept_plain` in TLS builds honours `lingering_rejections` (a 503, as the
        README says, not a reset). Done 2026-12-12: `https_server::reject_plain`, as
        `http::serve`'s graceful reject; `m1_sim_https_reject` (before: 0 of 10 probes read
        the 503, 10 reset; after: 10 of 10); the mutation that skips it is killed.
  - [x] M4R-3: `linux_tls.hpp` wipes the key scalar with `crypto::wipe` (the `memset` is
        a dead store at -O2) and wipes the hex text and read buffers. Done 2026-12-12: the
        key file is read with read(2) onto the stack (no stdio buffer, no growing
        vector), text and scalar wiped with `crypto::wipe`; the parser refuses anything
        but hex digits and whitespace (a `0x` shifted the key); `uefi.cpp` wipes its copy.
        untested: no test can observe a wipe (it is `crypto::wipe`'s volatile stores).
  - [x] M4R-4: the plaintext footprint gates forbid `vtr::crypto::`. Done 2026-12-12
        (`m1_forbid_tls`).
  - [x] M4R-5, M4R-6: a test of the 10 s handshake deadline; the resource-exhaustion
        cases registered for the TLS twin, checking the HTTPS side, with mutations that
        fail for the right reason. Done 2026-12-12: `m1_sim_https_deadline` (held at 9 s,
        closed by 11 s; the deadline at 100,000 s is killed); the twelve
        `m1_sim_https_exhausted_*` cases, the quiet snapshot pausing the HTTPS clients
        and comparing TLS slots and the budget, every HTTPS client served after recovery,
        and under a full timer heap `https.timer_failures` counting refused handshakes
        (the mutation that ignores `dl.active()`'s answer is killed by that check, not by
        the executor's assertion).
  - [x] M4R-7: a shipped/test split for the TLS image (the test key and `/stats` only in
        the test image), and a build-time refusal of the test credentials in shipped
        builds. Done 2026-12-12: `web_app_uefi_tls` (shipped: no `/stats`, the
        credentials of `-DVTR_WEB_APP_TLS_CREDENTIALS` or throwaway ones the build makes)
        and `web_app_uefi_tls_test`; `web_app_tap_tls` and `web_app_tap_tls_test`; a
        credentials header's `test_only`, refused by `credentials_check.hpp` without
        `VTR_WEB_APP_TLS_TEST` (`m1_tls_credentials_refused_0/1`); tests
        `m1_uefi_https_shipped`, `m1_linux_tap_https_shipped`.
  - [x] M4R-8: intermediates in the image's credentials, a key/leaf match check at
        startup, and `_https._tcp` checked by a composition test. Done 2026-12-12: the
        test credentials are root, intermediate, leaf and the header's `chain` is leaf
        and intermediate (every TLS twin and image handshake verifies through it);
        `key_matches_leaf` in `https_server`'s constructor and the Linux builds' startup
        (`m1_sim_https_key`, mutation killed); `_https._tcp` in `m1_test.py` (dig PTR
        and SRV) and `m1_sim_https_dnssd`.
  - [x] M4R-9: follows P10T-1's fix (24 KeyUpdate clients holding every HTTPS slot);
        add the M4-level test once it lands. Done 2026-12-12: `m1_sim_https_keyupdate`
        (24 clients complete the handshake, ask for 1,500 KeyUpdates each and never
        read). Before P10T-1 (this branch before the merge of main): 24 slots still held
        at 70 s, HTTPS ok 0 in the two minutes after. After: all 24 held at 10 s, 0 at
        70 s (the HTTP idle deadline cancels the read waiting for room in `out`), HTTPS ok
        33. Reverting P10T-1's read wait (its token dropped) fails it.
  - [x] M4R-10, M4R-11: the timer and frame sizing comments for TLS builds; `abort()` for
        the other freestanding platforms' TLS builds. Done 2026-12-12: `accept_loops` (4
        in TLS builds) in `timers_needed`, the frame comment names a TLS connection's
        frames (partial: not measured with 24 TLS connections in their HTTP phase at
        once; no fallback in any TLS twin test); `abort()` in the `mps2-an505` and
        `riscv32-virt` runtimes (`aarch64-kernel` shares uefi-common's). untested: no TLS
        build on those platforms yet.
      Fixes for the M4 re-review (`plan/reviews/2026-12-12-m4-rereview.md`, 2026-12-12;
      placed and decided by Claude under the delegation, no RFC deviations):
  - [x] M4RR-1 (blocker): closed connections a slow reader drains (a small window,
        prompt ACKs: never timed out) held the native table and refused new clients on
        both ports. Done 2026-12-12 (decision 0065, proposed): the application's drain
        limit, `stack_config::tcp_orphan_drain_limit` (its ABORT, RFC 9293 3.10.5,
        carried out only when a full table needs the slot); the native web app sets 2 s
        (`native_orphan_drain_limit`). Tests: `netstack_ipv4_test` "closed connections
        that slow readers drain are reset past the application's drain limit ..." (the
        re-review's repro, with and without cookies, opened 15 s before the close; and
        without a limit the client is still refused), `m1_sim_https_slow_readers` (48
        TLS peers with 32-byte receive buffers, a connection each every 10 s, reading
        the flight once a second: under attack plain ok 1,461 failed 0 with the table at
        48 of 48; afterwards plain ok 1,511 failed 0, HTTPS ok 59 failed 0; 481 orphans
        reset). Mutations killed: the limit ignored, counted from the open (netstack),
        the app's limit removed (the twin).
  - [x] M4RR-2: with SYN cookies on, a SYN on a full table reset a closed connection
        instead of getting a cookie. Done 2026-12-12: the cookie comes first; the
        cookie's ACK may reset. Test: `netstack_ipv4_test` "with SYN cookies, a SYN on a
        full table gets a cookie and resets no closed connection that timed out (M4RR-2)"
        (the repro); the old order is killed.
  - [x] M4RR-3: a zero-window closed connection whose peer answers the probes was reset
        under table pressure (MUST-37). Done 2026-12-12: only an unanswered probe (or a
        timeout, or the application's drain limit) makes it reclaimable; decision 0064
        amended ("Decision (as amended)"), still proposed; `rfc9293.md` row 29 states it.
        Test: `netstack_ipv4_test` "a closed connection held by a zero window whose peer
        answers the probes is not reset on a full table (RFC 9293 MUST-37, M4RR-3)";
        mutations killed: an answered zero window counted, unanswered probes not counted.
  - [x] M4RR-4: the shipped TLS image built silently with throwaway credentials. Done
        2026-12-12: configuring without `VTR_WEB_APP_TLS_CREDENTIALS` fails unless
        `VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON` asks for them by name (the
        `kvm-x86_64` and `qemu-aarch64` presets do; the image says so at boot); a
        throwaway header in a build that did not ask does not compile. Tests:
        `m1_tls_credentials_required`, `m1_tls_credentials_throwaway_asked`,
        `m1_tls_credentials_refused_2/3`; mutations killed.
  - [x] M4RR-5: Linux TLS startup checks untested; `--https-port` unchecked. Done
        2026-12-12: port options take decimal 1 to 65535 only (`parse_port`); the
        credentials load before anything opens. Test: `m1_tls_startup_refused` (a wrong
        key, PEM, `0x` and short keys, a missing key, a PEM chain, bad ports, a control;
        both Linux TLS builds, 26 cases); mutations killed: atoi back, the key/leaf check
        skipped, a malformed key accepted.
  - [x] M4RR-6: frame pools unmeasured with 24 TLS connections past their handshakes.
        Done 2026-12-12: `m1_sim_https_keyupdate` reports the classes' high water and
        checks no fallback with all 24 in their HTTP phase.
  - [x] M4RR-7: `tools/mutate.py` took a test's own "timed out after" (curl's) for a
        hang. Done 2026-12-12: only check.py's timeout line and ctest's `***Timeout`;
        `mutate.py --self-test` (ci.sh deps) fails on the old marker.
- [ ] From the gap review (`plan/reviews/2026-12-11-gaps/`; placed by Claude under the
      delegation, 2026-12-11):
  - [x] TLS exporters (RFC 8446 7.5, the RFC 5705 interface) in `tls`, needed by NTS in
        phase 13 (GAP-1): `export_keying_material`, `with_exporter`, checked against
        OpenSSL in `tls_interop` (2026-12-11). The other half of this item,
        AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`, moved to phase 13's NTS item on
        2026-12-13 (the owner): only NTS uses it.
  - [ ] The handshake runs through an interface that either a record layer or QUIC can
        sit behind. For QUIC that means handshake bytes in CRYPTO frames, secrets per
        encryption level, the `quic_transport_parameters` extension, and header
        protection from raw AES and ChaCha20 blocks (RFC 9001; GAP-8). Check this
        against what phase 11's `quic` already does.
  - Moved on 2026-12-13 (the owner), since neither gates M4: EDNS(0) and DNS over TLS
    (GAP-5) to phase 11, beside DNS over HTTPS and QUIC; post-quantum hybrid key
    exchange (GAP-6) to phase 12b.
  - [x] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), before M4 is
        declared (tools in decision 0089, proposed; results in `rfc8446.md`, "External
        suites").
    - [x] tlsfuzzer against the server: ctests `https_tlsfuzzer_1` to `_3`, 39 TLS 1.3 scripts
          (51aad6e) against `https serve` and `tls_interop_peer` (P-384, Ed25519, echo).
          It found nine deviations, all fixed with tests of our own proven by
          `tools/mutate.py`; each probe left fails for a listed reason (a feature
          outside decision 0045, the 16 KiB storage of decision 0047, no tickets
          without psk_dhe_ke). BoGo was not run (no shim; its TLS 1.3 tests are in the
          survey instead).
    - [x] `openssl` in both roles: `tls_interop` widened to every group, suite and
          scheme of decision 0045, HelloRetryRequest, resumption (after a
          HelloRetryRequest too), KeyUpdate asked by either side, record padding, small
          fragments and close_notify from either side.
    - [x] testssl.sh against the HTTPS composition: ctests `https_testssl_1` and `_2` (3.2.5),
          grade A+, every finding OK or listed with its reason.
    - [x] Surveys of BoringSSL's, rustls', OpenSSL's, s2n-tls' and Go's TLS and X.509
          tests, as behaviour checklists in `research/protocols/compliance/surveys/`.
          No gaps left (2026-12-13): every row is covered by a test or out of scope by
          decision 0045 or 0046. TLS 1.3: the last 7 closed with tests named "(survey
          N)" (the peer rig resumes now; close_notify during the handshake is
          `peer_closed` for the core and connection_reset for `tls::stream`; ticket
          reuse is the caller's, its consequence tested). X.509: the 27 gaps closed the
          same way, fixing five deviations (string types of name values, an oversized
          version's error, unique identifiers as bit strings, pathLenConstraint past 64
          bits, repeated attributes in multi-valued RDNs); each new test proven by
          `tools/mutate.py`. RFC 5280 now has a matrix (`rfc5280.md`) cross-referenced
          with the survey.

Decision to close: crypto provider contracts (decision 0045, proposed).

Exit criteria: M4 reached.
