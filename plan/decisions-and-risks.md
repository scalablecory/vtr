# Open decisions and known risks

## Open decisions

Each is resolved by a decision record. The phase is the latest point at which it must be
closed; a first cut may be needed earlier.

| Decision | Close by |
|---|---|
| License, contribution policy, naming, release topology | 0 |
| Error-handling and exception policy | 0 |
| M1 architecture, QEMU machine and boot method | 0 |
| Feature composition: library split versus options versus policy templates; cost budgets | 0, revisited each phase |
| Shared buffer model | 1 |
| Native I/O API shape | 1 |
| Allocation API and heap topology | 1 (API), 7 (topology) |
| Coroutine ABI and frame policy | 1 (first cut), 2 (freestanding) |
| Timer architecture | 1 (interface), 2 (implementation) |
| Runtime scheduling | 2 (single core), 7 (multicore) |
| Platform abstraction (closed by decision 0036, 2026-12-09) | 3 (first cut), 8 (final) |
| Shared-state and reclamation policy | 7 |
| Locality policy | 7, revisited in 15 |
| IPv4 path MTU: discovery pulled forward into 6c (decided by the owner, 2026-12-07) | 6c |
| Coroutine frame storage for per-request paths | 6c |
| Owner review of decision 0022's deferrals and deviations (done 2026-12-07; changes recorded in the record) | 6c |
| Address-family-generic endpoints in the I/O concepts | 7 |
| M1b scope: what is pulled forward, what stays deferred | 6b |
| Entropy source and keyed hashing | 6b |
| Benchmark commitments | 6b (M1 targets), 7 (comparisons) |
| Standard-library compatibility for freestanding | 8 |
| Crypto provider contracts | 10 |
| Storage model | 12 |
| Deployment and operations | 12 |
| First physical NICs (`e1000e` and `igb` on QEMU, verified on a real NIC in 15; closed on QEMU by decision 0060, proposed, 2026-12-11: `hal/e1000`, one image per NIC) | 13b, 15 |
| Driver structure (layers, bus and device concepts, resource ownership), part of the platform abstraction (closed by decision 0036, 2026-12-09) | 8 |
| Device firmware the images load (Wi-Fi, Bluetooth, VL805, RP1) | 15 |
| Repository areas and the compile-time HAL boundary | 7 |
| Write options (flush, shutdown) in the I/O contract | 7 |
| Prepared header representation (HTTP/1.1; HPACK and QPACK images) | 7, 11 |
| NTP disciplining loop, oscillator selection, timestamp sources | 15 |

## Decided by Claude under the 2026-12-09 delegation

The owner directed execution through M5 without questions (2026-12-09), with each
decision recorded. Those too small for a decision record are listed here, newest last.

- **Phase 8, `http`: response statuses above 599.** The plan said the client refuses
  them; RFC 9110 15 says a client SHOULD treat an unrecognized status as the x00 of its
  class and a status above 599 as 5xx, so the parser maps it to 500 (the no-deviation
  rule wins over the plan's wording). The server still refuses to send one.
- **Phase 8, `http`: chunked `write_borrowed` in one send** needs a gather write on the
  stream contract (a new optional capability with uring, netstack and simulated
  implementations and a contract test). It moves into the phase-8 uring-measurements
  item, which adds vectored sends anyway.
- **Phase 8, `http`: the RFC 9112 matrix for the client and gateway** found three gaps,
  moved to phase 9 with the protocol work: obs-fold in responses is refused where a user
  agent MUST unfold it (row 36), and two gateway rows have no test (48, 51). A response
  with a coding besides chunked is refused rather than read until close (row 41): the
  client sends no TE, so the server broke RFC 9110 10.1.4, and the body could not be
  decoded anyway.
- **Phase 8, x86-64: per-core ISR counters and interrupt sink** are done with the
  phase-8 multicore-startup item, which defines the per-core index they need; on one
  core there is nothing to split, and the single-core profile must not pay for it.
- **Phase 8, x86-64: firmware ranges above RAM** (runtime services, ACPI, reserved, PAL)
  are mapped as whole 1 GiB write-back pages. Any MMIO sharing such a GiB stays uncached
  through the firmware's MTRRs (an MTRR UC type wins over a PAT WB one); a runtime range
  past 128 TiB, or one the table pool cannot reach, is a panic at boot.
- **Phase 8, x86-64: APIC ids above 255.** An MSI names one only with the hypervisor's
  extended destination ID (KVM, up to 32767); without it, or past it, setup panics
  rather than send interrupts to the wrong core. Interrupt remapping needs an IOMMU
  driver, not planned before phase 15.
- **Phase 8, `fmath`: FMA only where it is exact.** `two_prod` uses the hardware FMA
  (bit-identical to Dekker's split, tested); the polynomial kernels stay unfused, because
  a fused Horner step rounds differently and results would then depend on the target and
  differ from constant evaluation, against the floating-point rule. The speedup forgone
  is measured with the other fmath benchmarks.
- **Phase 8, decision 0030: no nginx rows.** Installing nginx needs root, which no session
  on the development machine has, and building it from source would make it a project
  dependency for one table. The minimal epoll server per thread (the harness's floor)
  stands in as the kernel-socket reference. The harness keeps its nginx rows, which run
  wherever nginx is installed (phase 14's cloud hosts).
- **Phase 8, constrained profile: 32 interrupt lines on a 32-bit core.**
  `exec::interrupt_source` sizes its pending word to the widest always-lock-free atomic.
  The alternatives were a 64-bit word under an interrupt mask in `raise()` (no longer
  lock-free, against decision 0016) or two words (cost on every profile). Decision 0038
  records it with the rest of the profile.
- **Phase 8, `topology`: placement stays inside the process's affinity.** The default
  placement pinned executors to CPUs the process was not given (`taskset`, a cpuset),
  including a benchmark's load generator's. `machine::allowed` (from `sched_getaffinity`)
  bounds `one_per_core`. When `--cores` asks for more executors than there are allowed
  physical cores, `multicore-http` fills with allowed SMT siblings rather than run fewer.
- **Phase 8, `multicore-http`: 256 connections per core,** with pools, ring operations and
  timers to match. The limit had been 64 with pools of 32, which answered the connections
  between them with 503s; then 320, while the server ended connections after 1,000
  requests and these lingered beside the clients' next ones.
- **Phase 8, decision 0039: a receive buffer the DMA domain refuses waits, unposted.**
  The alternatives were to drop the frame's replacement (the ring shrinks for good) or to
  retry in a loop (a spin on the single core). Parked buffers are retried once per
  `poll()`, stopping at the first refusal, and counted.
- **Phase 8, `stability`: EDF for point-sampled phase, not the paper's filter.**
  Greenhall and Riley model the unmodified variances' phase as averaged over one sample
  (F = m) and the modified average as continuous; for point samples that is 17% off at
  m = 1 for white FM (exact: 2 (N - 2) / 3). `edf_greenhall` takes the unfiltered limit
  for alpha <= 0 and the discrete m-sample mean for MVAR at small m. It follows the
  continuous-time noise model, so for random-walk FM at m = 1 it gives (N - 2) / 1.125
  where SP 1065's fit to a discrete double sum gives N - 1.
- **Phase 8, `stability`: no MTOT bias factor.** The constants as recalled (B = 1.06 to
  1.31) disagreed with simulation by up to 12%, and the source was not at hand; shipping
  them would have been a transcription claim the tests refute. TOT's factors matched.
- **Phase 8, `gpsdo`: feed-forward steering bypasses the filter's frequency shift.**
  `discipline::compensated()` adds to the steering but does not shift the estimated
  frequency, since the disturbance it cancels moves the true frequency the other way; the
  learning reads the free-running frequency (estimate less steering), which a
  compensation then leaves unchanged. Learning and steering go through the same EFC
  model, so a gain error in it cancels.
- **Phase 8, `gpsdo`: the feed-forward compensates only the change since the mean
  temperature it learned at, and steers only after the temperature has moved** (review
  NM-1). Since `compensated()` trusts the prediction, any error in it shifts the true
  frequency unseen by the filter. Compensating the full quadratic turned coefficient
  noise into a frequency level that threw the loop out of lock; compensating relative to
  the running mean keeps the level the loop's. The temperature coefficients also get
  zero priors (1e-9/K, 1e-10/K^2) through a per-parameter `rls` prior, which caps each
  covariance diagonal instead of the trace. The same prior mechanism fixes `efc_model`'s
  spurious curvature (NM-11).
- **Phase 8, `fmath`: NM-5 and NM-6 resolved by stating measured accuracy, not by new
  algorithms.** Both are below 1e-12 relative and 1.25 ulp, nothing in the tree needs
  better, and the fixes (Temme's expansion, a double-double `log` ahead of the
  helpers it needs) are numerical projects of their own: carried to phase 13. NM-4's
  silent failure is fixed now (NaN past the bound, which rose to 1e6 terms).
- **Phase 8, navigability (C-O3): the six largest test files get section indexes and
  banners instead of being split.** The source splits were done (`stack.cpp`, the http
  `connection`, `ntp.hpp`). The test files stay whole: matrices cite their binaries, a
  case is found by name with `tools/check.py list`, and moving 11,000 lines by hand costs
  more than it gains for files read one case at a time. Each opens with an index of its
  sections, each section with a `// --- ` banner (`tests/README.md`). The garbled
  peer-behaviour table in `tcp_test` was rebuilt.
- **Phase 9 (the delegation renewed by the owner's goal of 2026-12-10): M3N-12 to phase
  15.** The NEON scans and checksum need an Arm host to run on real memory ordering and
  give numbers; none is available, so the item moves to phase 15 with the boards, as its
  carried text allowed.
- **Phase 9, `http`: M3N-11 by removing a dead path.** The fallback after a failed
  `gather::begin` was unreachable (every response buffer has 512 bytes of head room, the
  table 272), and it was the only place a second buffer was taken while one was held.
  It is gone, with a `static_assert` that the table fits.

- **The gap review's findings placed in the plan (2026-12-11).** Every finding of
  `plan/reviews/2026-12-11-gaps/` now has a home. Where the review left a question for
  the owner, the answer below is Claude's.
  - **Phase 10.**
    - TLS exporters and AES-SIV (GAP-1).
    - The QUIC-capable handshake interface (GAP-8).
    - EDNS(0) and DNS over TLS (GAP-5).
    - ML-KEM hybrid, after checking its code point. It is not an M4 gate (GAP-6).
    - TLS external evidence.
  - **Phase 11.**
    - Alt-Svc and SVCB/HTTPS records (GAP-4).
    - Happy Eyeballs (GAP-16).
    - The WebSocket carriers (GAP-3).
    - DNS over HTTPS and over QUIC (GAP-5).
    - UDP offloads (GAP-27 item 3).
    - QUIC, HTTP/3 and WebSocket suites.
  - **A new phase 11b**, one I/O model over more backends (GAP-26 to GAP-34; decisions
    0053 and 0054 judged on a prototype). IOCP moved there from phase 14.
  - **Phase 12.**
    - Raw flash and a littlefs-compatible filesystem; telemetry histograms and tracing;
      AF_XDP (GAP-7).
    - `compress` (GAP-9); `json` and the `web` sub-items (GAP-10).
    - The mDNS querier, IPv4 link-local and IGMPv3 (GAP-11, GAP-12, GAP-14).
    - The operability mechanisms (GAP-18, GAP-19).
    - The multiple-interface decision record (GAP-13).
    - The catch-up external evidence for the M1-path libraries.
  - **Phase 13.** NTS (GAP-1), PTP (GAP-2), NTP peers.
  - **Phase 13b.** virtio-console, microVM targets (GAP-20), a minimal DHCP server with
    gadget mode (GAP-15).
  - **A new phase 13c**, radio networks on simulation, outside M5 (GAP-21 to GAP-23,
    GAP-25, with CoAP and an optional MQTT client from GAP-17). Third-party test peers
    for radio are accepted on dnsmasq's terms.
  - **Phase 14.** Multiple interfaces (GAP-13), io_uring NAPI busy polling.
  - **`plan/rules.md`.** The external-test-evidence rules (GAP-35 to GAP-37). Rule 1,
    that a protocol library is not `implemented` without external evidence, goes beyond
    the owner's words. It is adopted, with catch-up items for the libraries already
    declared.

  Not planned until a user needs them, so they are not raised again:
  - VLANs;
  - `vfs`, `cache`, `integrity` and `encryption`;
  - ext4 and ISO 9660;
  - a `collections` library, until two libraries need the same structure;
  - DNSSEC validation (a stub resolver trusts a validating upstream over DNS over TLS);
  - io_uring SQPOLL and `MSG_RING` wakeups.

  Meshtastic is out (the owner).

- **M5, native HTTP prototype continuation (2026-12-19), decided by Codex under
  the active M5 delegation.** The owner's 2026-12-16 cancellation answer, recorded
  in `06a2f139` and the old `io-prototype` plan's step 2b, is the native prototype's
  direction: stream-level cancellation, tokenless operations and `cancel_link`.
  Current main's per-operation prototype API is not the final adoption decision.
  Continue from main's newer concrete arenas and other implementation work, rather
  than restoring the divergent old prototype wholesale. The continuation branch
  `codex/m5-native-http` stays off main until the planned prototype verdict; main
  merges into it and only its self-review is cherry-picked back meanwhile. Existing
  `byte_stream` behavior remains intact. The merged bounded append helper is a
  prerequisite, not evidence that growth, native HTTP or contract adoption is done.

- **M5, tokenless prototype bridge compatibility (2026-12-19), decided by Codex
  under the active M5 delegation.** Native prototype work continues while the
  pending-read local-cancellation mismatch remains open for the verdict. The
  tokenless continuation's `stream_as_byte_stream` uses whole-stream cancellation;
  the old contract requires a canceled read to leave the stream usable. This is
  negative prototype evidence, not a finding about current main's ordinary
  `byte_stream` implementations. Preserve the complete old suite and an invocable
  full bridge comparison; a compatible-case subset and new whole-stream cases are
  additional evidence, never a full old-contract pass. No compatibility acceptance,
  scope waiver or move to M6 is made. Resolve and measure any bridge machinery, or
  explicitly address the incompatibility in the prototype verdict before adoption.

## Session execution record (non-normative)

- **2026-12-20, review investigation redirection.** The owner asked to defer the
  contentious investigation and continue the next task. The candidate concerned
  a pulling HTTP handler leaving a pending arena target after return. The review's
  subsequent caller trace showed that the public pulling handler cannot set that
  target; the reachable streaming path clears it. The candidate was dismissed
  without a runtime probe, so no additional M6 task or hold remained to create.
  The remaining review/fix work continues. This records the session's request and
  outcome, not a security finding, an ongoing instruction or a restriction on
  future correctness work. Evidence: the dismissed-questions section of
  [the fresh review](reviews/2026-12-20-m5-prototype.md).

- **2026-12-19, additional HTTP frame-budget mutation repair close-out deferred.**
  A second automatic cybersecurity flag terminated the replacement native HTTP
  worker during its validation close-out. No command or technical reason was
  identified. Following the owner's instruction, further work on the additional
  mutation #54 repair is deferred to M6; other M5 work continues with one worker.
  The original 256-byte perturbation survived: its 6,400-byte Clang frame was
  below the unchanged 6,976-byte cap. An uncommitted 2,048-byte replacement is
  preserved in `/tmp/vtr-m5-native-http-close-preflight`. Its already-finished
  logs report a Clang compile/baseline/kill and a GCC baseline/kill with an
  unchecked compile pre-pass; final review and integration remain incomplete.
  These historical results are not a completed repair or an all-green mutation
  claim. The separate AArch64 mutation #44 finished its compile/baseline/kill.
  Existing HTTP functional gates and the remaining mutation run are preserved.

  This is a dated session event, not a security finding, a judgment about this
  repository, a standing instruction, or a reason for future agents to refuse
  correctness testing. The flag's trigger is unknown.

- **2026-12-19, additional native HTTP late-EOF lifetime probe deferred.** An
  automatic cybersecurity flag terminated the native HTTP worker while its last
  assigned task was a test-only heap-frame ASan lifetime probe. The flag identified
  no command or technical reason; its trigger is undetermined. Following the
  owner's instruction to defer the individual task and continue M5, that additional
  probe was deferred to M6. It has no completed result. The unfinished patch was
  preserved locally at `/tmp/vtr-m5-deferred-late-eof-20261219.patch`, and only its
  two uncommitted files were restored to the clean `d1f64096` checkpoint.
  A single replacement worker continued the remaining functional validation and
  adopted the already-running component gates without restarting them.

  This records one session's execution event. It is not a technical security
  finding, a judgment about the repository or its owner, a standing instruction,
  or a reason for another agent to refuse correctness work. The deferred probe
  provides no passing evidence or waiver; the native prototype's existing lifetime
  tests, mutation limitations and independent review remain separately reported.

## Known risks

- **Scope.** This is many products. M1 is a narrow vertical slice through all of them, so
  the libraries on its path start as correct subsets; the risk is that they are declared
  finished there. This happened once: phases 4 to 6 were marked done without fuzzing or
  benchmarks. Phase 6b completes them for the M1 scope, `tools/check-release` makes the
  mechanical criteria a CI gate, and phases 7 and 9 extend the scope.
- **Phase 6b growing without end.** It is the M1 scope finished, not new scope; anything
  outside the M1b definition goes to a later phase. Performance work stops at the targets
  in its decision record.
- **M1 test networking.** QEMU's user-mode networking provides a DHCP server but does not
  carry multicast, so the mDNS part of the M1 test needs TAP or bridged networking and a
  DHCP server on the host side, likely inside a network namespace. The Linux TAP composition
  needs the same. On the development machine this works without root (checked 2026-12-06):
  `unshare -Urn` with a TAP device, a multicast route, dnsmasq as the DHCP server and QEMU
  with KVM. CI runners may still forbid unprivileged user namespaces; checked in phase 0 so
  it does not surface in phase 6.
- **mDNS beside a host responder.** The Linux sockets composition shares UDP port 5353 with
  any `avahi` or `systemd-resolved` already running, and two responders on one host can
  conflict over names. Tests run it in a network namespace; behavior on a developer's own
  machine needs a decision in phase 4.
- **A lowest-common-denominator I/O contract.** Fitting io_uring sockets and a native stack
  behind one stream and datagram contract could hide what each does best. The contract is
  capability-based so backend-specific features stay reachable, and phase 7 tests that by
  adding advanced io_uring features without changing the contract's core.
- **Single-core design leaking into the multicore one.** M1 is single core. Ownership and
  affinity contracts are still written in phases 1 and 2, and phase 7 must add multicore
  without changing the single-core profile.
- **Undocumented Raspberry Pi silicon.** BCM2712 has no public reference manual (its
  device tree and downstream drivers are the practical reference). The BCM54213PE PHY
  and the DA9091 PMIC lack register manuals, and the multimedia blocks are the least
  documented of all. Zero 2 W's wireless chip changed between production revisions.
  Mitigated by the per-board validation image, QEMU's models where they exist and
  register models only where a public specification does (phase 13b). The blocks
  documented only by Linux source are left for the board (phase 15, ordered 3B, Zero
  2 W, 4B, then 5). A register model written from the same reading as its driver shares
  that reading's mistakes, so phase 15 runs the contract suites again on the board.
- **Emulation is not hardware.** QEMU hides non-coherent DMA, real interrupt latency and
  device quirks. Assumptions are recorded when made and verified in phase 15.
- **Gates passing is not the work being right.** M1b was declared with every gate green
  and a confirmed TCP stall in the tree. Mitigated by the definition of implemented in
  `rules.md`, `tools/compliance/compliance.py check`, and the `adversarial-review` skill
  as an exit criterion of every phase from 6c on.
- **Pay-for-use eroding as features arrive.** Mitigated by footprint and layout checks being
  CI gates from phase 0 rather than later audits.
- **From-scratch cryptography.** Nothing in phase 10 is production-ready until independently
  reviewed.
- **Unverified inputs.** Hardware details, standards lists and research leads in the proposal
  are starting points and must be verified before they become requirements.
- **AAVMF occasionally hangs before loading the image** (seen once, 2026-12-09:
  `a64_boot_smoke_qemu` printed the firmware banner and nothing else for 175 s at a load
  of about 2; the rerun passed in 6 s). The test runner does not retry, so a hang fails
  the run instead of being hidden; if it recurs, capture QEMU's monitor state
  (`info registers`) at the timeout before deciding between a retry and a firmware pin.
