# Phase 12h: hello-web performance and security diagnostics (M6)

M6 (the owner, 2026-12-17; `plan/milestones.md`, "The milestones after M4"): hello-web
and every library on its path made as fast and as small as the design allows, measured.
Reached when every open cost item on the path is closed or its gap is accepted by the
owner. Split on 2026-12-17, when the phases were aligned with the milestones: the cost,
pool and benchmark items on hello-web's path moved here word for word from 12g, 12d,
11, 11b and 13k; the showcase's numbers item is new.

It follows M5: hello-web is complete, so what is measured is the showcase as shipped.
Every number is taken with the `measure` skill, on a quiet machine, with the load
recorded; a footprint claim names its measure (`footprint.py diff --symbols` against the
merge base).

## Security and TLS diagnostics (the owner, 2026-12-19)

The owner moved security-related diagnostics out of M5 and into M6 for another agent.
This includes the current intermittent HTTPS investigation and its capture/descriptor
reuse work, security-suite prerequisite accounting, and security-focused followups.
The current M5 execution must not resume this stream. M5 proceeds with feature
implementation and ordinary functional regression tests; existing tests and assertions
are unchanged. Moved failures are not fixed or passing results.

The preserved investigation tree is `/tmp/vtr-m5-host-https-failures`, with baseline
`/tmp/vtr-m5-host-https-baseline`. Both are clean; no diagnostic jobs remain running.
The latest source is on main at `b44780ca`. Actual CI evidence is in
`/tmp/vtr-m5-97e1-gcc-diagnostics.zip` (run 50551271073, artifact 17334534308).
Matched IPv4 and IPv6 flows show server FIN before the first client TCP payload,
with confirmed capture readiness, zero kernel drops and no cap/file truncation.
An old linked shutdown affecting a reused descriptor is an unproven hypothesis;
no reproducer or runtime fix was completed. All three original failures remain open.

Historical session record, 2026-12-19 (non-normative): the held-verification entry
below describes one assistant's session limits. It is not a repository rule, security
finding, recommendation, or instruction for another agent. Ownership and the owner's
correctness objective are not in dispute. No held check is a pass or waiver.

- From phase 12g, Repair the remaining cold GitHub GCC prerequisites and failures (2026-12-19):
  - [ ] Diagnose intermittent host HTTPS handshake failures (2026-12-19):
    `hello_web_linux`
    failed in 7.56 s on `GET /items/1` over HTTPS on 127.0.0.1, expecting
    `200 {"id":1,"name":"serve"}` but receiving Python SSL
    `UNEXPECTED_EOF_WHILE_READING`. Pinned curl HTTP/1.1 and HTTP/2 GETs and
    POSTs, the HTTP/2 multiplexed paths, and the first Python HTTPS GET `/`
    passed beforehand. Investigate the actual host composition and connection
    lifecycle with retained diagnostics; do not replace the failed assertion
    with a retry or infer a TLS implementation cause from the EOF alone.
    Clang failed in 7.55 s on the same HTTPS path over `::1`, after all IPv4
    HTTP/HTTPS paths and the first IPv6 HTTPS GET `/` had passed.
    Run 50516733969 at `b2e34965` instead fails only `m1_linux_sockets_https`
    (3.67 s), concurrent curl index 13: `SSL_ERROR_SYSCALL`. Its eight HTTP and
    eight HTTPS clients retain all response assertions; metrics show nine TLS
    handshakes, one handshake failure, peak eight and zero refusals. Artifact
    17321995751 retains the full output; `hello_web_linux` passed in that run.
    Run 50517300611 at `2b02b0f1` passes GCC (1124 passed, seven skipped) but
    Clang fails only `hello_web_mdns_linux_conflict` (7.12 s). Rename, resolution,
    new-leaf verification and `GET /cert` passed, then the server logged the
    client's alert 50 before Python's EOF. Artifact 17321639619 retains this
    output; both other HTTPS cases passed. A local named M1 GCC run passed in
    20.4 s without rebuilding. These passing runs do not close the intermittent
    defect; establish causes in the actual compositions and retain diagnostics.
    Run 50525998561 at `0a9ea4e5` again fails only M1 HTTPS (3.58467 s), curl
    index 11 with SSL_ERROR_SYSCALL. Artifact 17325461410 records seven completed
    handshakes, three failures, peak eight and zero refusals. Shutdown can cancel
    other pending handshakes after the first failure; these counters do not prove
    three independent defects. Checks jobs in runs 50525223065 and 50525998561
    passed Clang (1133 run, 1126 passed, seven skipped) and Tidy (809 passed,
    67 compiler contracts current).
    Run 50530745254 at `bcb663a0` instead fails only M1 HTTPS on Clang (3.91522 s),
    concurrent HTTPS curl 12, with the new diagnostics retained in artifact
    17327058086. Its transcript shows TCP connected and ClientHello sent, then
    SSL_ERROR_SYSCALL, with no incoming server TLS flight shown. App counters were
    eight completed handshakes, two failures, peak six and zero refusals; cleanup
    cancellations may contribute to the failure count. This narrows the observed
    phase, not the cause. GCC passed; KVM passed all 171 tests as recorded above.
    Run 50535810183 at `0d7b95f6` subsequently passed all six jobs: GCC 1126 passed
    of 1133 with seven skips; Clang 1127 of 1134 with seven skips; KVM 172 of 172;
    Tidy 809 passed with 67 compiler contracts current, plus TSan, FMA and native lint.
    This verifies that tree's repairs, not an HTTPS cause or an unqualified full-tier
    pass; the intermittent scenarios and optional verification gaps remain open.
    Run 50544202294 at `02df375e`, with the selected server reasons, again failed only
    M1 HTTPS on GCC (3.86717 s), concurrent curl 14. Artifact 17332686752 retains the
    first server report:
    `code=connection reset stopping=0 has_alert=0 alert=0 peer=0`.
    The client connected and sent ClientHello (512 bytes), then reported
    SSL_ERROR_SYSCALL with no incoming TLS flight shown. Counters were nine completed
    handshakes, one failure, TLS peak seven, no refusals and zero held slots. GCC ran
    1137 tests: 1129 passed, seven skipped, one failed, in 206 s at load 4.46/3.25/1.37.
    The error category does not identify a peer TCP reset or the failing operation:
    tls-stream maps transport EOF and handshake close_notify to `connection_reset`;
    uring maps both ECONNRESET and EPIPE to it. Preserve this distinction before a runtime
    correction; the other two original scenarios also remain open. Retained local
    artifact: `/tmp/vtr-m5-02df-gcc-diagnostics.zip`, JUnit
    `ci-state/linux-gcc.junit.xml`.
    Run 50869395471 at `7082d60a` passed all six jobs; the next, 50873794082 at `b3bedcda`
    (test clients and a header move only), failed `hello_web_linux` on GCC (7.88 s,
    `GET /items/1` over `::1`) and, for the first time, `host_https_reason_success` on
    Clang (0.87 s): concurrent curl 12 connected, sent its ClientHello, then got
    SSL_ERROR_SYSCALL, and the server's first report was the one above,
    `code=connection reset stopping=0 has_alert=0 alert=0 peer=0`.
    - [x] Retain diagnostic evidence before further causal investigation:
      hello reports the failed operation phase and bounded remaining server log;
      M1 keeps file-backed verbose curl stderr separate from response stdout and
      prints the failed client's last 4000 bytes into retained CTest output.
      The initial delivery passed five forced-failure fixtures on GCC, Clang
      and ASan+UBSan (0.4 s each), killing its seven entries in
      examples/web-app/tests/host_https_diagnostics_mutations.json.
      Updated M1 passed locally in 20.4/20.5/20.5 s respectively. These checks
      establish diagnostics, not a cause or runtime correction; all three
      intermittent scenarios remain open, with their assertions unchanged.
    - [x] Retain the server's first public handshake failure before cleanup (2026-12-19):
      an optional compile-time-selected `noexcept` reports hook records the error code,
      stopping state and alert presence/value/origin. The Linux M1 demo selects a
      nonblocking reporter bounded to eight lines. Eight actual accept/handshake/cleanup
      cases, the real M1 failure-output carrier, throwing-hook refusal and eight verified
      successful TLS clients cover metadata, ordering, releases and no false reports.
      All fourteen closing mutations were killed with zero invalid or unchecked entries.
      GCC, Clang, ASan+UBSan and focused TSan checks pass; the component gate passes,
      with the separate ASan week-duration gap in
      [upkeep](upkeep.md#slow-and-load-sensitive-tests). Native hello-web and M1 integration
      pass on single-core x86, ordinary x86 and AArch64. Unselected plaintext/ordinary
      HTTPS images retain identical sections and symbol names on both architectures;
      ordinary Linux GCC HTTPS is also unchanged. Detailed scope, costs and timings:
      [the investigation record](adhoc/scratch-m5-host-https-failures.md).
      No spontaneous failure, cause or runtime correction is claimed; all three
      original scenarios remain open.
      - [ ] Selected Linux M1 diagnostic byte cost remains open: GCC text +3904,
        rodata +192, bss +32 bytes; Clang text +1936, rodata +272, data +208,
        bss +48 bytes. Existing footprint budgets were not raised.
    - [x] Retain connection tuples and bounded TCP controls for the three Linux HTTPS
      scenarios (2026-12-19). The Python harness confirms collector readiness, SLL2
      and separate IPv4/IPv6 snapshots, preserving primary-flow control events and
      cap/drop/truncation status through the existing failure output. Curl metadata
      uses stderr; Python records its tuple before TLS wrapping. Collector failures
      preserve the primary functional error. CI explicitly installs decision 0008's
      existing tcpdump tool under `--peers`; application code and assertions are unchanged.
      Four collector fixtures and eight diagnostic fixtures cover positive collection,
      IPv6 matching, early RST retention through noise, failed collection, pre-connect
      failure, response stdout and owned-child cleanup. All 53 affected closing mutations
      were killed: 45 built, eight compile-unchecked shell/CMake/workflow entries, zero
      invalid or failed compiles; all baselines passed. GCC, Clang and ASan+UBSan pass
      the diagnostic suite and all three scenarios; focused TSan passes. Compliance
      passes in 2 s and source dependencies in 109 s. No C++/header/CMake/image inputs
      changed, and no new footprint claim is made. Exact scope, probe limitations,
      historical versus closing logs and timings are in
      [the investigation record](adhoc/scratch-m5-host-https-failures.md).
      These checks establish metadata delivery; no spontaneous failure was reproduced
      and no cause or runtime correction is claimed.
      - [x] Retrieved actual CI primary-flow metadata from run 50551271073,
        GCC job 155980697960, artifact 17334534308. Both retained failed attempts
        have ready collectors, matched primary tuples, zero kernel drops and no
        cap/file truncation. IPv4 M1 and IPv6 hello-web both show server FIN before
        client payload. This verifies capture delivery, not a cause or correction.
  - [ ] Account for the eleven reported skips: two established disabled tests
    plus nine exit-77 cases (`http2_interop`, `http2_stream_interop`,
    `quic_interop`, three `https_tlsfuzzer` cases, two `https_testssl` cases and
    `https_h2_interop`); install required peers rather than treating skipped
    integration tests as passing evidence.
    - [x] Prepare the ordinary HTTP/2 and QUIC interop peers for the four cases
      `http2_interop`, `http2_stream_interop`, `https_h2_interop` and `quic_interop`.
      The saved cloud output confirms curl succeeded for both cleartext HTTP/2
      cases, but their pinned h2spec binary was absent; HTTPS/H2 also lacked
      h2spec. QUIC reported missing OpenSSL/aioquic prerequisites. Verify delivery
      and actual use in the jobs that run these cases, with version and artifact
      identity checked, and retain all existing protocol assertions.
      `setup-github.sh --ordinary` now selects pinned h2spec and an isolated,
      completely hash-locked aioquic 1.9.3 environment, plus OpenSSL and HTTP2 curl,
      in the GCC full-test and checks/Clang jobs. Other profiles omit these peers.
      Both h2spec archive and executable identities are verified before use.
      Python 3.12 x86-64 wheels were checked against primary PyPI version JSON;
      the ten package versions and hashes are in
      `tools/interop/aioquic-requirements.txt`.
      Owned-host evidence (2026-12-19, Mint 22.3/Noble, Python 3.12.3): the real
      helper downloaded fresh with no cache into `/tmp/vtr-ordinary-home`, printed
      its imported aioquic origin under that HOME, and passed dependency checks.
      All four unchanged tests passed on GCC and Clang using that HOME and PATH
      selecting `/usr/bin/curl` 8.5.0 (nghttp2 1.59.0). Bootstrap now checks the
      actual curl selected from PATH, reports its path/features, and rejects a
      shadowing non-HTTP2 curl before any artifact download. Each HTTP2 variant
      and HTTPS/H2 passed all 146 h2spec cases, zero skips;
      QUIC passed all 16 original checks, payloads, ALPN, resumption, HRR and Retry.
      Rerun seconds (GCC/Clang): HTTP2 0.47/0.44, streaming 0.47/0.40,
      HTTPS/H2 5.48/5.04, QUIC 5.74/5.52. Complete direct outputs remain in
      `build/logs/<preset>-test-<test>.log` in the worker tree.
      Fixture evidence separately covers all 16 setup flag combinations, profile
      omission and fail-fast, missing/wrong artifacts, install/import failures and
      actual isolated import origins. Eight ordinary-peer mutations and 21 related
      cold-prerequisite/GitHub mutations were killed.
      - [x] Verify actual use of all four peers on new GitHub GCC and checks/Clang
        jobs after push. JUnit in run 50514331889 proves all four cases ran and
        passed on both compilers: HTTP2 0.39/0.27 s, streaming 0.33/0.28 s,
        HTTPS/H2 3.73/3.52 s, QUIC 8.62/7.49 s (GCC/Clang). Each h2spec run
        reports 146/146, zero skips or failures. Both overall jobs failed on
        `hello_web_linux`; other skips and full-tier validation remain open.
- From phase 12g, Session execution record, 2026-12-19 (non-normative):
  - [ ] Verification held by this assistant in this session only:
    - [ ] The `test-tls13-minerva` invocation selected by
      `examples/https/tlsfuzzer_test.py` was held under this assistant's execution
      constraints. No result or general determination about the suite is claimed.
    - [ ] The vulnerability-scan invocation in `https_testssl_2`
      (`examples/https/testssl_test.py`, part 2's `-U` selection) was held under the
      same session constraint. No result or general determination is claimed.

- [ ] The additional native HTTP heap-frame ASan late-EOF probe deferred at the
  2026-12-19 worker handoff remains unexecuted after an automatic flag terminated
  that worker. The flag identified
  no command or technical finding. The unfinished local patch is preserved as
  `/tmp/vtr-m5-deferred-late-eof-20261219.patch`; the remaining M5 work continued
  with one replacement worker. This is a dated, non-normative session execution
  record, not a standing repository instruction or a determination that the task
  is unsafe. No passing result or lifetime-safety proof is claimed. The event is
  recorded in
  [decisions and risks](decisions-and-risks.md#session-execution-record-non-normative).

- [ ] Complete review and integration of the additional HTTP frame-budget
  mutation #54 repair deferred during the 2026-12-19 worker handoff. The original
  256-byte perturbation stayed below the unchanged frame cap. The uncommitted
  2,048-byte replacement and completed preliminary logs are preserved in
  `/tmp/vtr-m5-native-http-close-preflight` and
  `/tmp/vtr-m5-native-http-measurements`; do not claim final coverage from them.
  This is a non-normative session execution record after an unexplained automatic
  flag, not a security finding or ongoing repository instruction. The remaining
  M5 work continues. See
  [the event record](decisions-and-risks.md#session-execution-record-non-normative).

## The showcase's numbers

- [ ] The showcase's numbers, recorded on each host hello-web builds for: requests per
      second per HTTP version (1.1, 2 and 3, cleartext and over TLS), latency
      percentiles, the image's size, and memory at idle and under load. They go in
      `showcases/hello-web.md` with the machine and load, and are taken again after the
      items below land, so each item's gain is shown on the showcase.

## Memory: pools, arenas and frames

- From phase 12g (2026-12-17):
  - [ ] Pools draw pages on demand (the owner, 2026-12-16; `plan/rules.md`, "Pools take
    pages on demand"): buffer pools, object pools and arena sources get memory dynamically
    from a page-level provider, akin to VirtualAlloc, not from static arrays or a fixed
    carve. Found in hello_web on kvm-x86_64 (.bss 10.9 MB): `tcp_memory` (7,077,888 bytes,
    48 connections' buffers), the host's `rx_pool` (787,008), `conn_buffers` (655,616),
    `tx_pool` (524,736), `resp_buffers` (164,096), `reasm_pool` and `dhcp_pool` are static
    arrays sized at compile time, and the boot code carves `heap_bytes` (16 MiB by
    default, 4 MiB in the web host) for the system page heap, which cannot grow past it.
    - [x] A decision record, proposed for the owner: decision 0113 (commit-only
          providers, a system page heap that grows and gives back 2 MiB chunks, paged
          buffer pools, TCP buffers as leases, the hosts' page sources, what stays
          static, the migration order). Its open questions wait on the owner; the items
          below follow its item 13 and are briefed only after it is accepted.
    - [x] (a) Chunk providers free what they give (0113 item 2): `span_provider`, and so
          the no-OS platforms' `region_provider`, hands out whole chunks and takes back
          any of them in any order (a bump per region and a free list threaded through
          freed chunks, no table; a run goes back chunk by chunk); the provider contract
          suite frees out of order and returns a multi-chunk run as single chunks, and
          the span, region, hosted and simulated providers pass it. Nothing outside
          tests frees through it yet; (b) wires it.
      - [x] Small `platform::memory()` allocations take pages instead of a whole 2 MiB
            chunk: the NICs' DMA rings (`platforms/web-host/uefi/src/virtio_nic.cpp`,
            `intel_nic.hpp`), the display's cells (`host_log.hpp`, `display_demo.cpp`),
            the storage demo's and the multiqueue examples' rings and buffers go through
            `alloc::pages_provider`; the cores' stacks stay on `memory()`.
    - [x] (b) The system page heap grows by 2 MiB chunks and gives wholly free ones back
          with one spare (0113 items 3 to 5): `chunk_page_heap` (`chunk_heap.hpp`);
          `VTR_ALLOC_PAGE_CHUNK_BYTES` in the allocators' configuration symbol (0 on
          Cortex-M and RV32, which keep `page_heap` and `install_system_pages` until (c));
          the link-time page source (`take_system_chunks`, `give_system_chunks`) defined
          over `platform::memory()` by `platforms/uefi-common/src/runtime.cpp` for the two
          UEFI platforms and the AArch64 kernel boards, and by `allocators-hosted` over
          `mmap`, linked into every hosted executable; the sanitizer presets keep
          `::operator new` behind one switch (`VTR_ALLOC_SANITIZERS_TAKE_NEW`, 0113 F3);
          `heap_bytes` and its weak definitions removed;
          `platforms/uefi-common/demo/memory_demo.cpp` checks growth and give-back on
          both UEFI platforms (`memory_qemu`, `a64_memory_qemu`).
      - [x] 0113 F3: the sanitizer presets keep `::operator new`
            (`VTR_ALLOC_SANITIZERS_TAKE_NEW` 1), decided by Claude under the delegation
            (2026-12-16).
      - [x] `default_pool` gives its per-CPU chunks back (0113's question, decided by
            Claude under the delegation, 2026-12-16: no exception to memory following
            load; 0113 item 10, "Built"): the chunks are tracked pages, each chunk's header
            counts its blocks out (the current chunk one more, a remote free until its
            owner merges), an empty chunk kept as the one spare or, with an empty spare
            held, unlinked from the free lists and given back; `default_pool::chunks()`
            and the UEFI host's memory report line; `allocators_giveback_test` grows,
            empties and gives back (the system pages' gauge), holds a chunk freed on
            another thread until the merge, and trades blocks across threads (linux-gcc,
            linux-clang, linux-asan, linux-tsan); 14 mutation entries in
            libraries/core/allocators/tests/mutations.json. `allocators_bench` retaken.
        - [ ] The cost recovery's final code (allocators, arena, pools) has no footprint
              diff on either arch (`footprint.py diff --symbols` against 1996f63b on
              hello_web, kvm-x86_64 and qemu-aarch64); the last, before its final short
              paths, was hello_web .text -160 on kvm-x86_64.
        - [x] The fast path is below its number before the give-back (`insn.py
              --by-function --base` the merge base 1996f63b's binary, linux-clang,
              2026-12-17): allocate and free of 256 bytes 34.7 (base 40.7, before the
              give-back 36.7), a block freed on another thread, merged and reused 82.6
              (113.2; 100.6), the local carver's allocate 29.4 (57.4; 53.4). `pool_allocate`
              is a leaf that saves no registers when the state exists and the free list
              holds a block (`pool_allocate_unattached` out of line); `allocate_slow` calls
              the carver's `allocate_rounded`, whose bump in the current chunk is inline
              and the rest in `allocate_more`. Test: allocators_giveback_test's "the
              default pool counts each block it carves and the largest carved".
        - [ ] hello_web grew (`footprint.py diff --symbols` against main, 2026-12-17):
              .text +1,888 on kvm-x86_64 and +4,096 on qemu-aarch64 (symbols +1,708 and
              +2,364), the give-back's four functions 463 and 532 bytes of it.
        - [ ] No image run shows a chunk given back: `hello_web_report_qemu`'s report at
              idle (kvm-x86_64, 2026-12-17) reads "default pool: 1 chunks held, 0 given
              back", the run's frames fitting the executor core's first chunk. A load past
              two chunks (512 KiB of frames on one core) would show it: a burst case in
              `hello_web_report_qemu` that reads the report before and after.
        - [ ] Giving a chunk back walks all of the CPU's free lists; a per-chunk mask of
              the buckets it served would bound the walk to those. Not tried (2026-12-17):
              the mask costs a store on every carve, and no benchmark measures a give-back
              yet, so one is needed first to show the walk's cost.
        - [ ] `default_pool::prepare_cpu` counts its probe block (a block left counted
              would pin the CPU's first chunk); only the no-OS SMP platforms call it and no
              test checks the count it leaves.
        - [ ] `hello_web_qemu` on kvm-x86_64 failed once in five runs (2026-12-17): "no
              mDNS address line reports the ULA SLAAC address added (2 added in all, 0
              unnamed; the image has 3)"; the four reruns passed. The cause is not known.
      - [ ] `storage_demo_uefi` on qemu-aarch64 hung once in the firmware (no line from
            the image in 340 s, exit status None) and passed in 13 s on the rerun; the
            cause is not known (AAVMF's boot order over the test's disks is a guess).
    - [x] (c) No-MMU builds keep one region, all free RAM between `.bss` and the stack, from
          the linker scripts' symbols (0113 item 6, "Built"): both `link.ld` put the main
          stack (and RV32's guard) at the top of RAM and define `__pages_start`,
          `__pages_end` and `__pages_bytes`; the `page_region` arrays in
          `platforms/mps2-an505/src/runtime.cpp` and
          `platforms/riscv32-virt/src/runtime.cpp` removed (.bss -81,808 on each demo);
          `cm_constrained_qemu` and `rv_constrained_qemu` check the region against the
          sections' symbols and drain the page heap; 8 mutation entries in the two
          boards' `tests/mutations.json`.
      - [ ] The runtime's .text is not +0 (`footprint.py diff --symbols` against the merge
            base, 2026-12-17): `setup_pages` +12 on `cm_constrained_demo` (the page heap's
            `init` no longer folds over a constant size), `frame_pool_bytes` +2 there and
            +6 on `rv_constrained_demo` (the absolute symbol's load); the demos' own check
            adds +124 to `app_main` on each. Not tried (2026-12-17): the region's start
            and size are link-time symbols and the start is not page-aligned, so `init`
            has no constant to fold; a linker-computed aligned start and page count would
            need a second `init` that repeats its checks.
      - [ ] The demos' drain check allows 64 KiB of slack, so an install short by under
            about 36 KiB passes; a `page_heap` capacity accessor would make it exact.
      - [ ] `main_stack_bytes` in each `platform.hpp` and the 16K in its `link.ld` are kept
            equal by a comment only; a link-time ASSERT (or the size from one symbol)
            would check it.
    - [x] (d) `paged_buffer_pool<A>` (0113 item 7): slabs of 64 KiB from `A`, a buffer
          above 8 KiB a slab of its own with its header and state byte in a record (decided
          by Claude under the delegation, 2026-12-16, over the page heap's chunk header or a
          tag API there, which no-MMU, sanitizer and direct runs lack: 0113 item 7, "Built");
          double, foreign, misaligned and out-of-range releases panic; an empty slab given
          back with one spare; `pools_paged_test` grows past the first slab and gives it back
          over the hosted pages, a span provider and a refusing `A`; mutation entries in
          libraries/core/pools/tests/mutations.json; `pools_bench` acquire and release 65.4
          instructions against `fixed_buffer_pool`'s 61.1 (`insn.py`, linux-clang).
      - [x] The paged pool's code measured in hello_web and shrunk: the record path out of
            line (`take_record`), one slab form (every header a record, the constructor's
            fit loop gone, the constructor `constexpr`); in hello_web on kvm-x86_64
            `take_slab` 1,011 to 583, the constructor 222 to 0, `take_record` +524
            (`footprint.py diff --symbols` against main, 2026-12-17).
        - [x] The paged pool's members in hello_web shrunk from 2,152 to 1,355 bytes on
              kvm-x86_64 (`nm`: `release` 467, `take_slab` 287, `grow` 178) and 1,656 to
              1,428 on qemu-aarch64: one record size from `alloc::default_pool`
              (`take_record` gone), `give_slab` out of line, the buffer-threading loop not
              unrolled; hello_web .text -864 on kvm-x86_64 and +0 on qemu-aarch64,
              hello_minimal -800 and +0 (`footprint.py diff --symbols` against main,
              2026-12-17).
          - [ ] Still above 0113 item 14's estimate of about 600 bytes: `release` (467 and
                396) and `take_slab` (287 and 284) are most of it. Since (2026-12-17, `nm`
                on kvm-x86_64): doubly linked slab lists (no walk to unlink; `give_slab`
                unlinks) and a 32-bit index division: `release` 327, the destructor 93,
                `grow` 161, `give_slab` 146 (+32), `take_slab` 287: 1,029 bytes with the two
                record functions (was 1,204); `pools_bench`'s slab case 931.9 against 937.9,
                acquire and release 65.8 equal. qemu-aarch64 not measured. Tried and
                reverted: `take_slab`'s loop over locals (278, -9 bytes, +1 instruction).
        - [x] A slab taken and given back, looked at after the shrink (`insn.py
              --by-function`, linux-clang, 2026-12-17): acquire and release 65.7 against
              65.5; a slab's own cost (its record, its run, threading its buffers, giving
              both back) about 290 instructions against 321.
          - [ ] With four-buffer slabs a loop that takes and gives back a slab per slab's
                worth pays that cost eight times as often: 186.6 instructions a 2 KiB
                buffer against 132.4 with 32-buffer slabs (`pools_bench`'s slab benchmark,
                now 932.9 for 5 acquires and releases, 4,367.9 for 33 before). The
                spare keeps a steady pool from paying it; a burst pattern that crosses a
                slab boundary on every cycle does. To measure: a slab that grows with
                its pool (the first a page, each next doubling up to 64 KiB), which keeps
                the small pools' idle cost and gives rx 9 slabs, not 65. Not built
                (2026-12-17), traced on paper: with C3's one-spare rule a burst of 0 to 5
                buffers and back churns one slab a cycle at any slab size below the burst;
                growing slabs stop the churn only once the current slab holds the burst,
                and then a used and emptied pool keeps that larger slab (the test "a small
                pool used and emptied holds one slab of a page or a few" would hold 32 KiB
                at 2 KiB buffers), raising the idle cost the item keeps.
      - [ ] A second release after the buffer's slab went back reads freed memory; it is
            caught only while the slab is held (a named hazard in the pools CHANGELOG).
    - [x] (e) TCP buffers as leases (0113 item 8): the stack takes a receive pool and a send
          pool (`net::tcp_pools`) instead of `tcp_memory`; `tcp_memory_needed` removed; a
          refused lease drops the SYN (`tcp_syn_dropped`, or a cookie) or ends an active
          open with `no_buffer_space`, reclaiming and evicting nothing; `tcp_memory` gone
          from every composition (the UEFI web host, `examples/web-app/kernel.cpp`,
          `linux_tap.cpp`, `rpi.cpp`, the board twins, `examples/multiqueue-http/uefi.cpp`
          and its twin), the simulator's hosts and the fuzz targets, each composition's
          pools `paged_buffer_pool`s over the system pages. A slot keeps its buffers as a
          lease's parts (`detail::held_buffer`, 24 bytes each), so 32 IPv6 slots stay in one
          64 KiB chunk (65,408 bytes, asserted). Tests: `netstack_ipv4_test`'s
          `tests/netstack_buffers_test.cpp`; 8 mutation entries, all killed. Measured
          against main (`footprint.py diff --symbols`): hello_web .bss -7,077,888 on
          kvm-x86_64 and qemu-aarch64, .text +3,456 and +2,048 (symbols +3,760 and +3,028
          without `tcp_memory`: `paged_buffer_pool<>`'s members, about 2.3 KB, are new to
          these images, and `alloc_conn` +628); hello_minimal .bss -4,718,592 on both, .text
          +3,440 and +2,048. `insn.py` (linux-clang): a pure ACK 1,439.1 instructions before
          and after; a SYN at an empty table of 1,000,000 slots 6,456.5 against 6,249.3
          (+3.3%, the two leases taken and returned).
      - [ ] `netstack_bench` has no benchmark of a data segment, so the brief's
            before-and-after of one was not taken.
      - [x] The SYN's lease cost looked at after the shrink (`insn.py --by-function` against
            netstack_bench built before (e), linux-clang, 2026-12-17): 6,457.7 against
            6,249.2 instructions (+3.3%), of which `paged_buffer_pool::release` 87.9 (two
            leases back per connection), `alloc_conn` +55 (two acquires), `release_conn` +24
            and `~conn_slot` +13; `find_conn` -43. An acquire and release is 4.4
            instructions over a fixed pool's, so nothing beyond the pool's per-lease cost
            was found to recover; the shrink left the SYN unchanged (6,456.5 before it).
    - [x] (f) The web hosts' and examples' static pools are paged pools (0113 item 13's
          list, and multicore-http, multiqueue-http, multiqueue-echo, https, sntp-tool and
          the AArch64 kernel demos): no `fixed_buffer_pool` under `platforms/` or
          `examples/` outside simulations and tests; the TLS slots (`https_server`'s
          985,456-byte array) taken from the heap per admitted connection and given back
          when it ends, a refused one closing the connection (`slot_refusals`;
          m1_sim_https's "a refused TLS slot closes the connection and leaks nothing", two
          mutation entries, both killed). An idle hello_web's .bss holds no pool: .bss
          3,768,357 to 548,901 bytes on kvm-x86_64 and 3,850,400 to 626,848 on qemu-aarch64,
          hello_minimal 2,699,329 to 516,161 and 2,781,361 to 594,097
          (`footprint.py diff --symbols` against main, 2026-12-17), in
          `examples/hello-web/README.md` and the showcase. The Pi twins run the image's
          pools, so they refuse a starved pool slabs (`rpi_app.hpp`'s page-source
          parameter).
      - [x] The hosts' request-arena pages stay heap pages with the spare: `http_bench`'s
            round trip is 3,365.2 instructions with them and 3,516.3 over a 4 KiB
            `paged_buffer_pool` (+4.5%; `insn.py`, linux-clang, 2026-12-17), and the pool's
            idle cost is a 64 KiB slab and a record page against one 4 KiB page.
      - [x] From (e)'s self-review: the hosts' two TCP pools come from one helper,
            `net::tcp_buffer_pools<A>` (netstack's `tcp_buffer_pools.hpp`; a
            `netstack_ipv4_test` case and two mutation entries, both killed).
      - [x] From (d)'s self-review: every slab's header is a record, so a slab of 2 KiB
            buffers holds 32 and one of 4 KiB 16 (0113 item 7, "Built (step (f))"); the
            record path is out of line (`take_record`).
        - [x] A used small pool keeps a page or two: a slab is the smallest power-of-two
              page run holding four buffers (`slab_count`), its 112-byte record from
              `alloc::default_pool` (freed on another CPU through its inbox, tested); both
              options measured apart and together in 0113 item 7. Idle in
              `hello_web_report_qemu` on both arches: NTP's pool 4,096 bytes, DHCP's,
              DHCPv6's and mDNS's 8,192 each (`pools_paged_test`, 25 cases; mutation
              entries in libraries/core/pools/tests/mutations.json).
        - [x] hello_web's committed memory measured in the running image:
              `chunk_page_heap::gauge()` and `system_pages_gauge()` (pages taken, held and
              free, read on demand; `allocators_chunk_heap_test`, five mutation entries,
              all killed); the test image `hello_web_report` (`VTR_WEB_HOST_MEMORY_REPORT`,
              the shipped hello_web +0 bytes on both arches) prints the gauge and each
              pool on a connection to TCP port 11, and `hello_web_report_qemu` reads it:
              2,048 KiB taken, 1,192 KiB held on kvm-x86_64 (1,176 on qemu-aarch64); the
              table in examples/hello-web/README.md and the showcase.
          - [ ] The gauge leaves out runs above half a chunk (taken from the source
                directly; counting them costs every heap a field), and a slab's record in
                `default_pool` is in the gauge's held pages but in no pool's line.
    - [x] (g) Object and frame pools (0113 item 9): `object_pool<T, A = alloc::pages>` grows
          by slabs as a typed face over `paged_buffer_pool<A>` (`pools_object_test`, 8
          cases; 7 mutation entries in the pools spec, killed); the web app's frame set (all
          of its frames, mDNS's among them) replaced by the default pool
          (`web_app::frame_source`), `web_app_uefi` .bss -942,080 on kvm-x86_64 and
          qemu-aarch64; `fixed_frame_pool` and `frame_pool_set` removed, the tests that
          counted through them on `vtr::testing::counting_frames`. 0113 item 9 says why no
          frame pool is needed.
    - [x] (h) The twin under a refusing allocator (0113 item 11, `sim::faulty_allocator`):
          `sim::faulty_allocator<A>` (simulation's `memory.hpp`: refusals by a seeded
          probability, after a count or beyond a page limit, until `recover()`; the runs and
          pages it holds counted) is the page source of every simulated host's frame,
          receive and TCP pools (`basic_sim_host::pages`, `basic_sim_network::page_limit`).
          `hello_web_pages_twin` (examples/hello-web/sim/twin_pages.cpp, 4 cases): a SYN
          that finds no buffer dropped with no reset, with SYN cookies the cookie's ACK
          dropped, a host with no page posting no receive buffer (its loop backing off to
          64 ms), a refused request arena answered 503; each served once pages return, the
          refused work bounded, and the host then holding the pages, arena runs and TCP slabs
          of a twin never refused. The lint is `check.py lint`'s `fixed-pool` (no finding in
          the tree, so no ratchet). Mutation entries in the simulation, hello-web, netstack
          and source_lint specs, all killed.
      - [x] A defect the refusals found: a SYN cookie's ACK that found no slot, no buffer or
            a full accept backlog was dropped uncounted; counted in `tcp_syn_dropped` now
            (IPv4 and IPv6, netstack tests and mutation entries).
      - [x] A test the growing pools broke: netstack_test's "TCP output waits for a frame"
            took a simulated host's frames until the pool came back empty, which a growing
            pool never does (25 GB resident before the kill); it refuses the host pages
            first. The simulation README names the hazard.
      - [ ] Since (g) the twins' frame shortage case ("coroutine frame classes empty") is
            gone with `frame_pool_set`, and it cannot come back as it was: a refused frame
            panics (`frame_allocate`, libraries/core/coro/include/vtr/coro/frame.hpp:119),
            and `default_pool`'s page source is not per twin (its carver takes chunks from
            `alloc::pages`, whose system heap's `take_system_chunks` is defined once per
            program; under linux-asan `pages` is `::operator new`). The fix, decided by
            Claude under the delegation (2026-12-17): the owner's direction makes a refused
            page back-pressure, not a failure, and decision 0096 lets a failure throw, so
            `frame_allocate` throws `std::bad_alloc`, and every spawn site the app's frames
            cross (the accept loops, mDNS, DHCP, the web host) catches it, counts it and
            backs off. The case then drives the frames dry through a per-program refusing
            page hook on linux-gcc and linux-clang (skipped on linux-asan), shows
            connections refused and the recovery, and joins `m1_shortages`. A separate item,
            after the allocators and coro cost-recovery work merges.
      - [x] The web-app twins (`m1_sim*`) run under the refusing allocator: every board's
            pools, the TCP pools included, are `paged_buffer_pool`s over one
            `sim::faulty_allocator` per app host (`examples/web-app/sim/host.hpp`'s
            `host_pages`; `twin_pages` is one pool's view of it, kept because the twin's
            per-pool starve needs a refusal that knows its pool, which the shared allocator
            is not told), and the request arenas' heap goes through a second (`host_heap`).
            Two shortages join `exhaust()` (scenarios.cpp): "application pages refused"
            (`_exhausted_application_pages` on every twin: the host held to its quiet
            point's pages, so SYNs are dropped or answered with a cookie and the TCP pool's
            slabs refused) and "request arena refused" (`m1_sim_exhausted_request_arena`,
            `m1_sim_https_...`: every request answered 503, counted by the clients as
            `unavailable`); after each, every client is served again and the host holds its
            earlier quiet point's pages (now checked after every shortage). Mutation entries
            in `examples/web-app/tests/mutations.json`.
        - [ ] The page shortage shows no unposted receive buffer on the web-app twins: at a
              quiet point the receive pools already hold their posted buffers and swaps, so
              no receive meets a refusal (`receive buffers refused 0` in the case's log); a
              case refusing the host's pages before the device posts its ring would show it.
              `hello_web_pages_twin`'s host with no page shows it, and the boards'
              `_receive_swap` and `_device_receive` starves.
    - [ ] (i) The stack's tables sized at run time (0113 item 15; the owner, 2026-12-16:
          "TCP connection tables must be at runtime. A raspberry pi image is expected to
          discover the RAM available and fill it"): the TCP connection table and the stack's
          other per-entry tables take memory from the page source, sized from a run-time
          connection limit, not `sized_stack<Limits>`; the limit is configured (the owner,
          2026-12-16: connection count and the request head's size, request line and header
          fields, are the two limiting factors; bodies stream; "there will be no
          'connections take half of system memory' type limit"); the design (sized at boot,
          or grown in chunks) recorded in 0113 before the code; hello_web's 105,664 bytes of
          tables leave .bss.
      - [x] The design, in 0113 item 15: every table but the connection slots sized once
            at construction from run-time `stack_limits`, the slots grown in chunks of up
            to 32 and given back with one spare, the timer heap and generations in the
            sized-once arrays; the limit configured (the owner replaced the proposed
            share-of-memory default the same day); its open question on giving chunks
            back waits on the owner.
      - [x] (i1) Run-time limits, tables sized once: `stack_limits` a constructor argument
            checked at run time (`invalid_argument`), `stack_protocols` (`tcp`,
            `reassembly`, `ipv6`) the template parameter that selects the protocol hooks,
            `sized_stack<L>` replaced by `protocol_stack<P, A = alloc::pages>` whose tables
            are one run from `A` (refused: `out_of_space` from the constructor); every
            caller converted (`platforms/web-host/uefi`'s `start<>`, which prints and
            returns no machine on a refusal, `examples/web-app/native.hpp`,
            `examples/multiqueue-http`, the hello-web twin, `basic_sim_network`,
            `tests/interoperability/tcp_differential.cpp`, the netstack, dns, mdns and dhcp6
            tests, fuzz targets and benchmark). `footprint.py diff --symbols` against main:
            hello_web .bss -102,400 on both arches, .text -576 (kvm-x86_64) and +0
            (qemu-aarch64); hello_minimal .bss -65,536 and -61,440, .text -336 and -2,048
            (0113 item 15, "Step (i1) as built", says why .text is not -3.5 KB).
            `netstack_udp_only` and `netstack_all_protocols` pass unchanged; tests in
            `netstack_tables_test.cpp`; mutation entries in
            `libraries/net/netstack/tests/mutations.json`.
        - [x] IGMP is not a `stack_protocols` member (its code is linked by `join_group`,
              not a hook; recorded in 0113 item 15). Kept: it is pay-for-use as built (no
              join, no code; no groups, no state); decided by Claude under the delegation
              (2026-12-16).
        - [x] Slot numbers and handles are 32-bit (done in (i2)): connections and listeners
              up to 2^31 - 1, UDP sockets up to 2^32 - 2, routes unbounded.
        - [x] The UEFI host's `start<Nic, P, Host>(limits)` takes its limits at run time (done
              in (i4)): a service set gives its protocols as a constant and its limits from
              its arguments; its TCP buffers are leases from paged pools (done in (e)).
      - [x] (i2) Connection slots in chunks: `detail::slot_chunks` (`slot_chunks.hpp`), a
            directory sized to the limit in the run, chunks of up to 32 slots and their
            IPv6 addresses one page run each from the stack's page source, the lowest free
            slot of a held chunk from a bitmap (a chunk taken only when the held ones are
            full), generations in the run, the wholly free chunks but the lowest given back
            at the next poll (a release only marks the trim due, so no walk loses its
            chunk); a refused chunk is a full table (a cookie, a dropped SYN, an eviction
            from a full chunk, `no_buffer_space` for an open). Slot numbers and handles
            32-bit. Tests in `netstack_tables_test.cpp`: through the stack (growth past the
            first chunk, give-back with a spare at the next poll, refusals) and through
            `slot_chunks` alone (the lowest free slot, the limit, refusal, trim, a stale
            generation after a chunk came back, the extra bytes); mutation entries in
            `libraries/net/netstack/tests/mutations.json`. `insn.py` on `netstack_bench`
            (linux-clang), a pure ACK in: 1 connection 1,582.1 against 1,572.1 (+10), 32
            connections 1,846.1 against 1,792.1 (+54: about +4 a probe of the 4-tuple
            index, and the timer heap's slot lookups). `footprint.py diff --symbols`:
            hello_web .text +3,440 (kvm-x86_64) and +2,048 (qemu-aarch64), hello_minimal
            +3,152 and +4,096, .bss +0 (0113 item 15, "Step (i2) as built", says why .text
            is over the +1,000 to +1,500 estimate). `netstack_udp_only` and
            `netstack_all_protocols` pass unchanged.
        - [x] A stale handle resolves to nothing through the stack: the tests' hook
              `net::testing::stack_access` (befriended by `stack`, defined in
              `netstack_tables_test.cpp`) presents one whose slot was taken again and one
              whose chunk went back ("a stale connection handle resolves to nothing");
              `stack::conn`'s generation and null checks are killed mutants, no longer a
              survivor.
        - [x] Every table lies inside the run: an IPv4 and an IPv6 stack with every count
              nonzero over a page source that puts guard bytes around each run, two chunks
              filled and a table of each kind used, find every guard untouched ("every
              table lies inside the run"; mutants that leave a protocol's tables or a
              chunk's last slot out of the count are killed). A check by layout
              descriptor was not needed: the guards see what the layout writes.
        - [x] Taking a chunk and trim find the lowest free slot, the lowest chunk not held
              and each wholly free chunk past the spare through three hierarchical bitmaps
              (`detail::bit_tree`, done in (i3)): a few words a search at any limit.
        - [x] 0113's open question (chunks given back with one spare, or kept at their
              peak): one spare, decided by Claude under the delegation (2026-12-16), in the
              spirit of "pools grow on demand" and "never a share of memory": memory
              follows load, and one spare damps a burst's churn.
        - [x] The receive path recovered in (i3): a pure ACK costs 1,506.1 instructions at 1
              connection and at 32 (`insn.py`, linux-clang; 1,582.1 and 1,846.1 on main
              before, 1,572.1 and 1,792.1 before (i2)). Each 4-tuple index entry holds a
              32-bit tag beside the slot number (a probe reads a slot only on a match), the
              index hashes with SipHash-1-3 (`random::siphash13`), and the timer heap holds
              slot pointers. A stronger mix would not shorten the chains: SipHash-2-4 on
              sequential ports measured like random four-tuples (1.41 and 1.47 probes at 32
              in 64 buckets, 1.50 at 1,024 and 65,536); the bench's 12-probe chain was one
              key's luck.
      - [x] (i3) The scans that ran per SYN or per open became lists or indexes: free slots
            and chunks through hierarchical bitmaps (`detail::bit_tree`); a full table's
            reclaim and eviction candidates, the connections waiting for backlog room and
            those whose output is blocked in intrusive lists (`detail::slot_lists`, kept by
            `stack::classify`), a count of the draining ones; an open's port checked
            against the 4-tuple index; `connections_in_use()` constant time (0113 item 15,
            "Step (i3) as built"). `netstack_bench`'s 1,000,000-slot benchmarks: a SYN at a
            full table 2,539 ns against 6,260 at an empty one, an open, abandon and SYN
            4,494 against 8,878 (before: 328,041,678 and 475,372,743 ns at the full table;
            unquiet, load 10). hello_web .text against main: +3,024 on kvm-x86_64.
        - [ ] MEASURE: the 1,000,000-slot benchmarks in a quiet window, before and after:
              `netstack_bench --filter "1,000,000"` on the before binary (main plus the
              bench, commit eb7d69c9) and the after binary (this branch), both linux-clang;
              the README's table holds the unquiet numbers.
        - [x] A SYN at an empty table measured 3,186 then 6,260 ns, the second at load 10:
              load, not the change. Under callgrind it fell from 11,118.9 to 6,389.3
              instructions an operation (`insn.py --filter "SYN at an empty table"
              --iterations 16384`, the before binary main plus the bench, -42.5%; the
              table's construction is spread over the iterations in both, and the index no
              longer has its 2,097,152 entries set to -1 one by one); the open, abandon and
              SYN from 408,120.6 to 10,278.3. The quiet MEASURE run above still records the
              nanoseconds.
        - [x] `kvm-x86_64-1core` after (i3): `hello_web_qemu` passed (28.2 s), `m1_uefi`
              ready after 42.48 s (53.6 s).
        - [x] The ports of the UDP sockets and listeners in use are an index
              (`detail::port_index`, open addressing with backward-shift removal, twice
              their count in buckets, in the run): `ephemeral_port`, a UDP bind's and a
              listen's conflict checks, a datagram's socket (IPv4 and IPv6) and a SYN's or a
              cookie ACK's listener look a port up instead of scanning both tables; closing
              a listener resets its waiting list and walks the half-open list (where
              `stack::classify` keeps every other connection still naming a listener), not
              the table.
              Tests: "a port index finds each port's entries through inserts and removals
              in any order, at half its buckets" (32,000 lookups against a model), "an open
              skips a port a UDP socket or a listener is bound to, and takes it once that
              closes", "closing a listener resets its own half-open connections, not
              another's, and a SYN to its port is then reset", and the connected-UDP case
              with the unconnected socket bound first; 14 mutation entries. Code, against
              the merge base (`footprint.py diff --symbols`, hello_web, with (i4)'s report
              change): kvm-x86_64 .text -112, .rodata +320, .data +48, .bss +0 (symbols
              -107: `ephemeral_port` -1,189, `port_index` +425); qemu-aarch64 .text +0,
              .rodata +320, .data +48, .bss +0 (symbols +580).
        - [ ] The index's cost on the SYN path (`insn.py --by-function`, linux-clang,
              against the merge base's `netstack_bench`): a SYN at a full stack answered
              with a cookie 2,348.2 instructions against 2,324.1 (+1.0%), a SYN at an empty
              1,000,000-slot table 6,545.8 against 6,528.2 (+0.3%): a hash and a probe
              where the old scan read one or two listeners. A pure ACK is unchanged
              (1,439.1 at 1 and 32 connections); a segment to no connection 1,501.1 against
              1,541.1 (-2.6%), an open, abandon and SYN 10,251.8 against 10,422.1 (-1.6%).
        - [x] Still linear, and left so (decided by Claude under the delegation,
              2026-12-17: (i3) covers the scans per SYN or per open; none of these runs
              per segment or per SYN, each is in proportion to the load or its own limit,
              and a datagram must reach every socket bound to its port): `stats()` sums the
              counters of the connections in the chunks held (a diagnostic, in proportion to
              the load, not the limit; live totals would add work to every segment); the
              path MTU hook walks the held chunks for the connections to a destination
              (only on a lowered MTU, floored at 576 and quoting a segment a connection
              sent, so at most once per destination per `path_mtu_age`); the address-loss
              hooks (`abort_all`, an IPv6 address removed) must reach every connection they
              end. Taking a free UDP-socket or listener slot at a bind or listen scans its
              table (per bind, in its own limit), and a datagram's lookup visits each socket
              bound to its port (connected ones to many peers share it).
        - [x] An IPv6 open's four-tuple check (`tcp6_connect`'s callback through
              `find_conn6`) has its own test, "an IPv6 open skips a port only where a
              connection holds its four-tuple" (the port skipped for the same destination,
              shared with another destination port), and a killed mutant.
        - [x] The stuck-orphan tie-break (decision 0064 as amended): among equal timeouts,
              the first to reach the count, then the longest closed past its limit, then the
              first whose probe went unanswered (was the longest closed), so each silent
              list is appended, not sorted; decided by Claude under the delegation
              (2026-12-16), recorded in 0113 and noted in 0064.
      - [x] (i4) The configured limit: `web::connection_limit{N}` among `web::run`'s host
            options on every host (`web_host::connection_limit_of`; absent,
            `default_connection_limit`, 32; 0 panics), the HTTP server's and the HTTPS
            budget's total (each port's reserve `reserve_for(N)`); the UEFI host's
            `start<Nic, P, Host>(limits)` takes the stack's limits at run time (N plus each
            option's connections, `stack_limits_for`). At boot the image prints `limits: 32
            connections, request head 8192 bytes; at worst 8914 KiB (...) of 215 MiB of
            RAM` (hello_web on kvm-x86_64; `stack::bytes_at_limit` for the tables,
            `web_host::report_limits`), and a second line past the RAM present: an
            overcommitted configuration is reported, not refused (decided by Claude under
            the delegation, 2026-12-16, recorded in 0113 item 15, "Step (i4) as built").
            The twin passes a limit of 4 (`environment::connections`): a fourth plain
            connection is answered 503 and closed, then served once one ends
            (`sim/twin_limits.cpp`, 5 cases; `hello_web_qemu` checks the boot line). The
            web-host README ("The connection limit"), hello-web's and the showcase say how
            an image sets it. `footprint.py diff --symbols` against main, hello_web:
            kvm-x86_64 .text +1,312, .rodata +384, .bss +0 (symbols +1,263); qemu-aarch64
            .text +0, .rodata +432, .data +8, .bss +0 (symbols +940). Mutation entries in
            `examples/hello-web/tests/mutations.json` and
            `libraries/net/netstack/tests/mutations.json`.
        - [ ] A UEFI image reads no start-up configuration (load options), so its limit is
              set when it is built, in the application's `run` call (as its arena page size,
              (j)); the Linux host has no command-line flag for it either.
          - [ ] Not built in (i4): a parser of the LoadOptions string is small, but the
                image has no path to the string. Both entry points (`x86_64-uefi` and
                `aarch64-uefi`'s `efi_main`) would read the loaded image protocol through
                `boot_services::handle_protocol` and copy the options before
                `ExitBootServices`, a platform call would hand them to the host, the parser
                (input from outside the image) needs a fuzz target, and an image booted as
                the tests boot it (the ESP's removable-media path, `BOOTX64.EFI`) is given
                no options: a test needs a boot that passes some (QEMU's `-kernel` with
                `-append`, or a shell `startup.nsh`) on both architectures. With that path
                in place the arena page size ((j)) takes an option too.
        - [x] Tests pass `web::connection_limit` to the Linux host's two servers:
              `hello_web_services_linux` (the plain server, a limit of 2: two idle
              connections held, the third answered 503, served again once one closes) and
              `hello_web_events_linux` and `hello_web_events6_linux` (the HTTPS host's
              budget, a limit of 8: six plain connections held, the seventh answered 503
              while an HTTPS GET is still 200).
        - [x] The worst case counts a pulled body when the application's router pulls one
              (`router::pulls_body`): four times http's `max_body` per connection
              (`web_host::pulled_body_bytes`: a chunked body's span doubles past its room and
              leaves its copies in the arena), shown near by web_pull_test's "a chunked body
              copied at every growth holds under four times its size in the arena". The
              boot line gains "bodies N KiB" (hello_web: 32 connections, 8,192 KiB).
        - [ ] A pulled body's bound is four times `max_body` because `read_whole` leaves
              each abandoned copy in the arena as the span doubles; reusing or giving back
              the abandoned copy would halve it to twice `max_body`.
        - [ ] Not counted, and not boundable by a constant: a handler's coroutine frames
              and what it allocates from the request's arena (their sizes are the
              compiler's and the handler's: no constant expression gives a frame's size),
              and a route's `json_limit`, which lowers the body's bound but which the router
              does not expose as one number (the count uses `max_body`, an upper bound).
    - [ ] (j) One arena type (the owner, 2026-12-16: "an arena should be a single type. an
          arena itself does not need a template parameter. and similarly, whatever uses an
          arena should really only use the single arena type ... the arena should pull from
          the buffer pool when it can allocate pages of a specific length, otherwise it
          should allocate from the general-purpose heap allocator if it needs something
          even larger. ... its fast path is 100% inlinable while its slow path (allocating
          a new page) is in a .cpp, ideally"): one concrete `alloc::arena` replaces
          `span_arena`, `block_arenas`, `owned_arena`, `arena_ref`, `arena_handle`,
          `test_arenas` and the io-prototype's `spill_arena`, in every user (http, http2,
          uri, web, web-json, web-host, tests, fuzz, benchmarks).
      - [x] The design, recorded as a decision before the code: decision 0114 (proposed).
            The inline fast path is 12.0 instructions per allocation on clang (12.7 on gcc)
            against the bare bump's 15.3 (13.7) and `arena_ref`'s 35.4 (33.8)
            (`research/arena-fast-path/arena_probe.cpp`); pages from a buffer pool, larger
            requests from `default_pool`, both behind `arena_memory`; marks and rewind
            across pages and runs; release and `adopt`; test exhaustion through
            `arena_memory`'s heap hooks with no pages, so every allocation is a take; the
            peak folded at rewind and release; a six-step migration.
        - [x] 0114's open questions answered: the first decided by Claude under the
              delegation (2026-12-16), the family's chunk bump folded into `default_pool`
              as a detail; the second by the owner (2026-12-16): "Arena pages can come from
              a configurable pool size".
      - [ ] The code, in 0114 item 9's six steps: the libraries/core/arena component
            (`alloc::arena`, `arena_memory`, src/arena.cpp, testing/memory.hpp); the servers
            without their `Arenas` parameter, each composition giving an `arena_memory` (the
            hosts' over `arena_pages`, heap pages of a host option's size), a refused
            allocation answered 503 in `http` and `http2` (431 stays for a head over
            `max_head`); `web`, `uri`, then the parser and clients taking `alloc::arena&`;
            the old types removed. `http_bench`'s heads and `hello_web_memory`'s peaks
            retaken (its table gains pages and runs); `footprint.py diff --symbols` on
            hello_web, both arches.
        - [x] Step 1: libraries/core/arena (`vtr::arena`): `alloc::arena` with its inline
              bump, pages from `arena_memory`'s pool at the pool's buffer size, runs from
              the heap, marks and rewind across both, release from inside its own block,
              `adopt`, a caller's room, `extend` and `shrink`, `used`, `held`, `peak` and
              `arena_stats`; `testing::test_memory`. `arena_test` (29 cases),
              `arena_make_refused_0` to `_2`, `tests/mutations.json`, `arena_bench` with
              the probe's cases (numbers in the README), `arena_footprint`. The family's
              `arena<Source, Sync>` folded into `default_pool` first, as
              `pool_detail::chunk_carver` (`detail/chunk_carver.hpp`, step 6's part).
          - [x] `cpu_arena`, default_pool's public per-CPU bump (pool.hpp), renamed
                `cpu_bump` (decided by Claude under the delegation, 2026-12-16: the coro
                test names it, so it stays public, without "arena" in its name).
          - [x] An adversarial review of libraries/core/arena (`adversarial-review`):
                `plan/reviews/2026-12-17-arena.md`, ten findings; repros in its `.patch`
                and `-mutations.json`. The open ones:
            - [x] ARR-1: http2 reads nothing of the request's head after a take: whether
                  it is HEAD is read when its HEADERS arrive (`slot_state::head_request`,
                  for `respond` and `dropped()`), a take is recorded (`slot_state::taken`,
                  set by `http::request::take_arena` through the request's new `taken`
                  pointer and by `body_reader::take_arena`), `failed_head(c)` gives
                  `on_failure` and `failure_response` an empty head after one, and a
                  pulling handler's trailers are not written into a taken head. The
                  comments corrected (http2 `server.hpp`, `server_stream.hpp`, http
                  `request::take_arena`, web `handler_task.hpp`). Tests: the HEAD repro in a
                  forked child (`vtr/testing/panics.hpp`'s new `holds_in_child`), the
                  throw repro, `dropped()` and both streaming takes in
                  `http2_streaming_test`, the pulling trailers case (its mutant killed on
                  linux-asan only).
              - [ ] A pulling handler that takes the arena before its body's end
                    (`http::request::take_arena`) gets no trailers: the head struct is in
                    the arena it took. Moving the head struct into the stream slot (a
                    `request_head` per slot, about 100 bytes) or deferring that take as
                    `body_reader::take_arena` does would keep them.
            - [x] ARR-2: http/1's `failed_head` reads a flag the take sets
                  (`connection::arena_taken_`, from `request::take_arena` and the streaming
                  `body_reader`'s, cleared when the request ends), not `held() == 0`.
                  Tests: the repro, a streaming take at once and at the body's end, and a
                  take not carried to the next request.
            - [x] ARR-3: each block's header carries a serial number
                  (`arena_memory::serial`) and a position records its newest block's;
                  `rewind` panics when the block at the position's address has another.
                  Test: a reused address after a release, after a rewind, and the spare
                  taken again (a heap of one block makes the reuse certain).
            - [x] ARR-4: the header and README say a zero-byte allocation at an alignment
                  up to 16 moves the page's position to it (no instruction on the fast
                  path); the repro now checks that and the slow path's larger alignment.
            - [x] ARR-5: a rewind to a position in the current page past where the page
                  is (a shrink below it) keeps the page where it is, so the mark stays
                  usable; the in-page stale case (a rewind to a later mark after an
                  earlier one) no longer panics and gives back nothing it should not.
            - [x] ARR-6: the patch's cases and entries moved into the component; the pool
                  check in `first_from_spare` is killed by "a spare kept before a pool was
                  set goes back at the next take, and the pool serves".
            - [x] ARR-7: `allocate_slow`'s `n != 0` removed, with a comment saying why no
                  zero-byte request reaches the short path.
            - [x] ARR-8: the `arena_memory` comment and the README say the hooks and the
                  pool change only while no arena over the memory holds a block (a Known
                  hazard).
            - [ ] ARR-9: `arena_test` runs on no 32-bit target (`vtr_test` skips
                  freestanding presets, and this machine has no 32-bit hosted libraries for
                  `g++-14 -m32`); the 32-bit sizes are checked by reading only (a Known
                  hazard in the README).
            - [x] ARR-10: a spare that can no longer be taken (a pool set, or `page_bytes`
                  at most the header) goes back at the next block taken (`take_block`).
            - [x] The fixes' cost recovered (`insn.py --base` the merge base 1996f63b's
                  binary, linux-clang, 2026-12-17): rewind alone 92.1 (base 108.1, target
                  100.1), a page taken and given back 248.1 (273.1; 261.1), a run 292.4
                  (322.7; 307.7); http_bench's round trips equal to base. `rewind` takes
                  its position by `const&`, checks the serial and restores the fields
                  before an out-of-line `give_back_all`; `release` has short paths for the
                  heap spare, a room alone and one block (`release_more` gone).
              - [ ] Per allocation the arena cases are 11.81 and 14.38 over "rewind
                    alone" (were 11.69 and 14.25): a rewind after allocations costs 2
                    instructions more than the case alone does, while each operation is 14
                    fewer. `respond_awaited`'s frame budget stays 1152 (measured 1032):
                    `{arena, taken}` as one pair saves one pointer, not the 72 bytes the
                    1024 budget needs; not tried.
              - [ ] `http_bench`'s round trips are where the fixes left them (the heap-spare
                    round trip 3337.2, before the fixes 3332.9; the minimal GET's 6440.7
                    before them, not remeasured); the parse of a 480-byte head is 5705.1,
                    below its 5722.8.
        - [x] Step 2: the servers and their users. `http::connection`, `serve` and
              `server` take an `alloc::arena_memory&` (overloads without one make their
              own, heap pages); `default_arenas`, `held_arenas`, `limits::handler_room`
              and `return_arena` removed; `request::arena()` is `alloc::arena&`,
              `take_arena` and `with_arena` adopt into a handler's `alloc::arena&`;
              http2's stream contexts hold an `alloc::arena`; a refused allocation is 503
              in both (`server_stats::arena_refusals`), 431 only over `max_head`; web's
              `frame_arena` and `handler_task` over `alloc::arena`. The hosts run over
              `web_host::arena_pages` (`arena_pages.hpp`: heap pages taken on demand, 4
              KiB by default, one spare kept by the `arena_memory`; the Linux host's
              `--arena-page BYTES`, the twin's `arena_page_bytes`); every
              composition passes an `arena_memory`. `arena_source`, `owned_arena`,
              `block_arenas` and `test_arenas` removed from allocators. `hello_web_memory`
              and the showcase's table gain pages and runs.
          - [x] A router's rejected route gives its decoding back: `web::arena&` is
                `alloc::arena&`, whose marks the router takes and rewinds (step 3). Tests:
                web_bind_test's "a rejected route's decoding goes back to the arena's
                memory before the request ends" and "a handler's web::arena& rewinds to a
                mark it took", each with a mutation entry.
          - [ ] The UEFI host's arena page size is `default_arena_page_bytes` alone: the
                UEFI hosts read no load options or other start-up configuration, so an
                option there needs that mechanism first ((i4) found none either: its
                connection limit is set in the application's `run` call; what the
                mechanism needs is under (i4)'s load-options sub-item).
          - [x] hello_minimal's growth of .text +2,224 and .bss +29 on kvm-x86_64
                (`allocate_more` 828, `default_give` 595, `default_take` 462 at step 5) is
                the request arena's pages: the UEFI host's `arena_pages` memory takes heap
                pages through `default_take` and gives them through `default_give` (each
                inlines `default_pool`'s small path, which no other call in the image
                keeps out of line), and every request's head copy takes its first page
                through `allocate_slow`, from the memory's spare after the first. A
                server with no arena memory has no requests to parse, so the paths are
                the feature, not an unselected one.
            - [ ] `default_take` and `default_give` each inline `default_pool`'s small path
                  (1,057 bytes together); one out-of-line `allocate` and `deallocate` in
                  allocators that both call would save about half. Not measured; not tried
                  (2026-12-17): they are the only run-time-size callers in hello_web, so an
                  out-of-line copy moves the bytes rather than sharing them, unless a second
                  caller appears.
          - [x] `hello_web_qemu` reads the serial log by position: `output()` in
                examples/hello-web/tests/hello_qemu_test.py reads with `os.pread` from
                offset 0 (QEMU's appends moved the shared file offset, so a seek and
                read could return '' while the log had content), with `\r\n` and a lone
                `\r` normalized. On kvm-x86_64 on the step-3 branch it passed 9 of 10
                runs (16.2 to 18.3 s, load 0.4 to 1.5); no run read '' or missed a
                ready or mDNS line.
            - [ ] Run 7 of those 10 failed "GET /now (http): not NTP's time after 30 s"
                  (44.4 s): the image added both pool servers (fd00:76:74::1 and
                  192.168.100.1) at 08:58:46 and logged no NTP line after, quality
                  stayed "rtc". Find whether the lab's chronyd answered (capture the
                  lab's port 123) or the client stopped polling.
          - [ ] Not rerun after the last merge of main into step 2: the http and http2
                gates and the linux-gcc set (qemu-aarch64's `hello_web_qemu` and `m1_uefi`
                passed on main after the merge, 21.2 s and 27.7 s).
          - [x] The hosts' arena pages are taken on demand: no `buffer_pool`, heap pages
                of the host's size, the one spare kept in `arena_memory` (`keep_spare`,
                `spare_page`; 0114's answer on pool sizes), the rest given back at once.
                The UEFI host's static 256 KiB pool is gone. Tests: arena_test's spare
                cases and "arenas over the default memory take pages past the heap's
                first chunk on demand, and give all but the spare back"; the twin's "a
                page source that refuses is a 503, and the next request after it gives
                way is served".
          - [ ] MEASURE: http_bench's round trips in wall time against the merge base, on a
                quiet machine: build http_bench on linux-clang at 033c1dc0 (a detached
                worktree, `tools/check.py build -p linux-clang http_bench`) and here, then
                `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs 5 --ab
                BASE/build/linux-clang/vtr/http/http_bench
                build/linux-clang/vtr/http/http_bench`. The instruction counts are in the
                http README's Benchmarks.
          - [x] The round trips cost what they did over the block arenas (`insn.py`, http
                README: -0.4% to +0.0%, and +0.9% for four fields added, a `memset` Clang
                now calls in the connection): the memory's spare page makes a request's
                page take 51 instructions and its give 42, and a run-time alignment up to
                16 is inline, with no page held per idle connection.
          - [x] `return_arena` is removed rather than changed to take `alloc::arena&`: its
                only caller, web's handler_task, adopts the request's pages instead. 0114's
                `http` users item and item 9.2 (the migration's step 2) say so.
          - [ ] MEASURE: `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs
                5 arena_bench` (linux-clang), its nanoseconds per operation into the
                README's Benchmarks; the instruction counts are recorded there.
        - [x] Steps 3 and 4: `web::arena` is `alloc::arena`; web's binders, `router::grow`,
              `fetch`, `write_allow`, web-json's `read` and web-host's
              `tls_identity_page` take `alloc::arena&`; a coroutine handler's frame comes
              from the arena among its arguments (the request's first); `arena_handle` is
              removed from allocators. `uri`'s `decode`, `resolve` and `normalize` take
              `alloc::arena&` (uri depends on `vtr::arena`, not allocators), with its
              tests, fuzz, benchmark and example. hello_web on kvm-x86_64: .text +16,
              symbols -30 bytes; qemu-aarch64: .text +0, symbols -40 bytes
              (`footprint.py diff --symbols` against ea6105c0). `hello_web_memory`'s
              /fail peak is 208 bytes (was 224: no handle in the frame).
          - [x] uri_bench's cases make one arena over their room and rewind it after each
                operation (`rewind`, 53 instructions), and `release()` empties a room
                held alone on a short path (an arena made and released per operation
                costs about 57: constructor 28, release about 29). Against 98ffd4cf
                (`insn.py`, linux-clang): decoding 3 segments, 2 escaped, 1,053.1 (from
                1,092.1; 1,055.1 over `arena_ref`), normalize 3,342.2 (from 3,409.2;
                3,312.3), resolve 1,464.2 (from 1,515.2; 1,453.2). Test: arena_test's
                "release empties a room held alone in place, its peak in its memory's
                stats".
            - [ ] normalize and resolve stay 30 and 11 instructions over the numbers through
                  `arena_ref` (whose cases made a `span_arena` per operation, three stores,
                  where these rewind, 53); not broken down by function. With the cheaper
                  `rewind` (2026-12-17, measured before `release`'s last short paths, not
                  remeasured): normalize 3,329.2 (target 3,312.3), resolve 1,451.2 (at
                  target 1,453.2), decoding 1,039.1.
        - [x] Step 5: the parser (`head_parser`, `response_parser`, `parse_trailers`,
              `parse_response_trailers`, `copy_into`, `copy_fields`), `client::receive`
              and the pipeline's `receive` and `wait_continue` take `alloc::arena&`; the
              pipeline's drained head and the server's look ahead parse into an
              `alloc::arena` over a room; `http2::client_response::arena` is an
              `alloc::arena*` (none fails a response with fields as `too_large`);
              `testing::entries`, `http_bench` (one arena rewound per parse),
              `parser_fuzz`, `benchmarks/compare/http-parser` (its `run.py` now
              compiles the arena and the hosted page source too), the `https` example,
              `twin_https.cpp` and web_h2_test converted; `room_for` moved to
              `vtr/arena/testing/room.hpp`. Round trips -0.1% to -1.1% (`insn.py`
              against 98ffd4cf, the http README's Benchmarks). Test: http2_adapter_test's
              "a response with fields and no arena fails as too_large". `footprint.py diff
              --symbols` against 98ffd4cf: hello_web .text -128 (kvm-x86_64) and +0
              (qemu-aarch64), symbols -18 and -36 bytes; hello_minimal .text -192 and
              +192, symbols -49 and -112 bytes (`arena_ref`'s operations gone, the room
              constructor 250 and 192 bytes in).
          - [ ] The 4 KiB head's `parse_head` is 13,085 instructions against 12,977 over
                `arena_ref` (+108, about two a field: two more stack spills an iteration
                in Clang's register allocation of the field loop once the bump and its
                slow-path call are inlined; the browser head's is +5). Taking the
                entries out of line (13,184) or the field loop out of line (13,305) cost
                more. Find the spill's cause (the slow path's call inside the function)
                and bring the loop back to 12,977 or below. Tried (2026-12-17):
                `[[gnu::cold]]` on `arena::allocate_slow` left `parse_head` at 13,085 and
                raised the round trips 0.5%; reverted. The whole 4 KiB parse is 24,092.2
                against 24,119.2 with the cheaper rewind, `parse_head` itself unchanged.
        - [x] Step 6: allocators loses `arena.hpp` (`arena_operations`, `span_arena`),
              `arena_ref.hpp` (`arena_allocator`, `arena_mark`, `arena_ref`) and
              `testing/arenas.hpp` (`failing_arena`), with `allocators_arena_test`,
              `allocators_make_refused_0` to `_2` (`arena_test` and `arena_make_refused_*`
              test the same typed allocation on `alloc::arena`), two `allocators_test`
              cases and seven mutation entries; `arena_bench` drops its `span_arena` cases
              (their numbers stay in the arena README). `alloc::arena` is the one arena
              type in the tree.
- From phase 12g, hello-web's (h), the showcase as its own document:
  - [ ] The router's `pull_body` frame (216 to 224 bytes) comes from the default pool
    on every request of a table with a body route and coroutine handlers
    (`hello_web_memory`); it could live in the request's arena, as a coroutine
    handler's frame does.
  - [ ] A request's arena is one block sized for the worst case any route could need
    (98,880 bytes for hello.cpp: the 64 KiB body, a handler frame and a fetch's body),
    while hello.cpp's routes use 64 to 4,160 bytes (`hello_web_memory`); size it per
    route, or grow it on demand, so a GET does not reserve a POST's body.
- From phase 12d, coroutine handlers (M), decision 0102:
  - [ ] A coroutine handler's awaited `vtr::task` callees take coro's default pool
    under GCC (elided into the handler's arena frame under Clang); a way to give them
    the request's arena without an allocator argument on each is open.
- From phase 12d, the host compositions and vtr_app (L):
  - [ ] Whether `alloc::arena` (which replaced the removed `arena_ref`, decision 0114) is
    a `frame_allocator_source` (the client's frames from the request's arena under
    GCC): not checked.

## Code size

- From phase 12g, (c) names in an image (decision 0107 item 10; 13j's T9):
  - [ ] The panic's image line and trace cost every VM image 1,410 bytes of text
    (`hello_minimal` kvm-x86_64: `_Unwind_Backtrace` 677, `vtr_image_line` 576, the
    walk and handler 147, `_Unwind_GetIP` 8); no option turns them off.
- From phase 12g, "`throw_trace_bench` remeasured on a quiet machine" (ticked):
  - [ ] The throw without the capture is a hand-linked copy (the bench's link
    command less its three wrap options), not a target: a `throw_trace_bench`
    variant linked without `vtr_throw_trace_capture` would let `collect.py --ab`
    rerun it from the build.

## The I/O path

- [ ] `net::stack::poll` constructs an `intrusive_list` on every call: about 5% of
  `m1_sim_week`'s time under ASan (`perf`, 2026-12-21; the sim-week self-review).
  Measure it on linux-clang before changing it.
- From phase 11b, After the verdict:
  - [ ] io_uring provided buffer rings and multishot receive (GAP-26):
    - `IORING_REGISTER_PBUF_RING` over the pool's memory, with headroom;
    - single-shot `IOSQE_BUFFER_SELECT` first, then multishot with a bounded queue that
      re-arms on `ENOBUFS`;
    - abandoned receives return their buffer;
    - exhaustion suspends rather than spinning;
    - leases are released on the owning core (checked in debug builds).

    With it, GAP-27's companion items:
    - multishot accept (1);
    - registered buffers for zero-copy sends and `block_file` (2);
    - one enter instead of two when a loop pass both submits and waits (4);
    - a registered ring descriptor (6).
  - [ ] Later, below the items above, each measured first:
    - direct descriptors and `IORING_OP_CLOSE` (GAP-27 item 5);
    - slot payloads per operation kind (item 8).

    Not recommended by the review, and not planned: SQPOLL and `MSG_RING` wakeups.
- From phase 11 (2026-12-17):
  - [ ] UDP segmentation and receive offload (`UDP_SEGMENT`, `UDP_GRO`) and multishot
        `recvmsg` in `uring::udp_socket`, measured with QUIC (GAP-27 item 3).
- From phase 11, "Gather writes in the stream contract" (ticked; its body in
  `plan/done/phase-11-http2-http3.md`):
  - [ ] TLS (phase 10) frames a gather into records without joining it first: its
        stream adapter does not exist yet.
  - [ ] The server's head (and buffered prefix) with a borrowed body still goes as its
        own send before the body's gather: putting it in the gather needs the gather
        table without a second response buffer while the prefix is held (M3 review
        M3N-11).

## HTTP and routing

- From phase 11, HTTP/1.1 pipelining and the shared send path:
  - [ ] **Benchmark.** `http_pipeline_bench` (sequential; pipelined with one and with
        eight coroutines; sends per request checked) and `http_bench` (server sends per
        eight pipelined responses) landed (their numbers moved to 13k, 2026-12-14); open:
        - [ ] contention, mixed streaming, bytes copied, executor hops and latency
              percentiles are not yet benchmarked; a single-buffer configuration needs a
              build option the client does not have (it always has two).

        Sequential, single-buffer pipelined and double-buffer pipelined
        configurations, measured at low load, under contention, and with mixed streaming:
        - requests per second;
        - sends per request;
        - bytes copied;
        - suspensions and executor hops;
        - latency percentiles.

        Numbers go in the `http` README. The note's "up to 2×" overlap is a bound to test,
        not a claim.
- From phase 11 (2026-12-17):
  - [ ] Verification that single-protocol builds carry none of the other protocols.
    - [x] HTTP/1.1 and HTTP/2: `http2_only_footprint`... (done: plan/done/phase-11-http2-http3.md)
    - [ ] HTTP/3 and QUIC, when they exist. QUIC's half: `http_hello_no_quic_footprint` and
          `http2_hello_no_quic_footprint`; check-deps forbids `http` and `http2` from
          depending on `quic`.
- From phase 12d (2026-12-17):
  - [x] `web`'s routing as fast as hand-written dispatch (the owner, 2026-12-16): the
        generated router takes 1.035 (Clang 20) and 1.026 (GCC 14) of the instructions of a
        hand-written dispatcher of the same 14 routes with the same duties (README
        "Benchmarks"; it took 1.07 and 1.08, and 1.25 against the bare twin), and an
        `accepts` group rates the Accept field once per request; hello_web's images shrank.
    - [x] The analysis: `plan/reviews/2026-12-16-web-routing-perf.md`, where the time goes
          per request (callgrind, both compilers) and the changes ranked, each prototyped
          in a scratch copy and measured; the items measured and not proposed are WRP-7.
          Given the router's duties, the twin is already 1.03 (Clang) and 1.09 (GCC) of the
          router in instructions; WRP-1 to 5 together take the router from 931 to 689
          instructions a request (Clang) and 927 to 715 (GCC).
      - [ ] Not measured (WRP-8):
        - [x] hello_web's kvm-x86_64 and qemu-aarch64 images: with WRP-1 to 4, -655 B
              (`.text` -752) and -396 B against main (`footprint.py diff --symbols`);
              hello_minimal, which routes with no predicate, unchanged on both;
        - [x] the query pass: `web_bench`'s `/search` requests (a `query_is` taking and
              refusing), 1,180 and 929 instructions generated against 1,084 and 848 for the
              twin with duties (Clang; GCC 1,126 / 888 against 1,061 / 869);
        - [x] the Host predicate: `/admin` with a Host taking and refusing, 980 and 667
              against 872 and 571 (Clang; GCC 912 / 651 against 807 / 579);
        - [x] wall time on a quiet machine: Clang, under the lock at load 0.97 to 1.00
              (2026-12-16), generated 107.8 ns a request against 98.9 for the twin with
              duties (1.09) and 84.6 bare (1.27), in the README.
          - [ ] GCC's wall time: linux-gcc is a debug preset, and the README's GCC
                instruction counts come from a one-file `-O2` build that has no target;
                an optimized GCC `web_bench` is needed first.
    - [x] The changes the owner picks from it, with `web_bench` instruction numbers.
          Picked (the owner, 2026-12-16): WRP-1 to WRP-4 and WRP-6, the goal being
          compile-time routing that comes close to hand-written routing. Done when, against
          WRP-6's twin with the same duties, the router is within a few percent of its
          instructions on both compilers and hello_web's images do not grow.
      - [x] WRP-1: an Accept value rates a negotiated group's types in one pass, once per
            request (`match_accepts`; `match_accept` its one-type case, the error page's two
            types one call, tchar a bit table). Instructions per request: Clang 1,064 to 922
            (the twin with duties 994 to 853), GCC 1,032 to 934 (955 to 855); the Accept
            requests 2,728 to 1,866 and 5,316 to 3,231 (Clang). hello_web -264 B on
            kvm-x86_64 and -116 on qemu-aarch64; hello_minimal unchanged. Equal to main's
            `match_accept` on two million random values (a scratch run), and to the
            reference on 20,000 in `web_accept_reference_test`.
      - [x] WRP-2: the router compares field names, a Content-Type's media type and a Host
            against its constants a word at a time (`equals_lower`: the constant's words and
            letter mask built while compiling; the predicates already refuse a capital in a
            constant, and `lower_text` makes one a compile error). Instructions per request:
            Clang 922 to 873 (the twin, given the same compare, 853 to 801), GCC 934 to 881
            (855 to 803); a JSON POST 717 (Clang). With WRP-1, hello_web -400 B on
            kvm-x86_64 and -228 on qemu-aarch64 against main; hello_minimal unchanged.
      - [x] WRP-3: the matcher's and binder's fold lambdas are inlined where called
            (`VTR_WEB_FOLD`, always_inline). Instructions per request: Clang 873 to 845, GCC
            881 to 841 (the twin unchanged, 801 / 803). `compile_time.py` at 200 routes,
            before and after (load 2 to 4): GCC 12.5 to 12.2 s, `.text` 104,884 to 98,338
            B; Clang 14.5 to 13.7 s, 91,974 to 89,586 B. hello_web against main with WRP-1
            and 2: -655 B on kvm-x86_64, -396 on qemu-aarch64; hello_minimal unchanged.
      - [x] WRP-4: the prepared heads list the handlers' statuses first (`head_code_set`),
            so `use_text_head` finds a 200 first. Instructions per request: Clang 845 to
            829, GCC 841 to 824 (the twin 801 / 803: 1.035 and 1.026); `GET /` 423 against
            387 (Clang). hello_web and hello_minimal unchanged by it on both images.
        - [x] The order is guarded: `web_heads_test`'s "a plain table lists its handlers'
              200 before the router's refusals" checks the first prepared head (a
              constexpr value checked at run time, so the mutant builds), and the
              reordering mutant is killed (`libraries/net/web/tests/mutations.json`).
        - [ ] The forced-inline folds are guarded by nothing a behaviour test sees (an
              instruction-count ratchet, `plan/tools.md`, would).
      - [ ] WRP-5: a single-pass Accept scanner on top of `match_accepts`: -11 / -14 a
            request, +555 / +198 bytes; for Accept-heavy tables only. Not picked (the owner,
            2026-12-16): left open, to be reconsidered if a table where Accept negotiation
            is the common path shows it in a measurement.
      - [x] WRP-6: `web_bench` has a second hand-written twin with the router's duties (the
            501, the '%' scan, a counter per refusal checked against the router's, a
            prepared head for every status), and routes and requests for a `query_is`, a
            `host` and a repeated Accept field (14 routes, 38 requests). Instructions per
            request: Clang 1,064 against 994 (1.07; the bare twin 859, 1.24), GCC 1,032
            against 955 (1.08; bare 824, 1.25).
- From phase 12d, the routing core (L), after 13h's caller-specified arenas:
  - [ ] The generated dispatcher is not yet equivalent to the hand-written one in
    `web_bench`: 1.25 times its time on both compilers (provisional, load 9), 1.16
    times its instructions, and 1.9 (Clang) to 2.8 (GCC) times its code. The README
    says where it goes: the generic field pass with repeat tracking, split-Accept
    reading, the '%' scan, `Allow` built in the arena (a quarter of the gap), the
    counters, one function per node. Next, in this order (the router self-review):
    `Allow` strings for each trie leaf's method set as constants (about a quarter of
    the instruction gap, and no arena on a 405), a `switch` on field-name length with
    repeats tracked only for Accept, then one `take` per handler signature (the most
    bytes, but it may add an indirect call: measure it last); or give the twin the
    same duties and compare again. Instruction counts by callgrind give ratios a busy
    machine cannot spoil.
    - [x] `Allow` strings for each trie leaf's method set as constants
          (`detail/allow.hpp`); a table where one path can reach two leaves still builds
          their union in the arena. Callgrind: Clang 953 to 928 instructions per request
          (1.25 to 1.22 times the twin's), GCC 967 to 944; hello_minimal on kvm-x86_64
          415 bytes smaller (`write_allow` no longer linked).
    - [x] Its wall time on a quiet machine (`web_bench`, both dispatchers, before and
          after), for the README's provisional table. Measured by the lead in a quiet
          window (load 0.96): generated 121.8 to 117.8 ns per request, hand-written 92.6
          to 91.1 (ratio 1.32 to 1.29); the README's Benchmarks.
    - Overlap (the cohesion review, 2026-12-17): "`web`'s routing as fast as
      hand-written dispatch" above took the router to 1.035 (Clang) and 1.026 (GCC) of
      the twin with the same duties, which this item's "give the twin the same duties
      and compare again" names as its alternative. What is left here is the gap to the
      bare twin and the code-size ratio; settle that, then tick this item or reword it.
- From phase 12d, web: the high-level framework (routing, middleware, service lifecycle):
  - [ ] Responses use prepared heads (the owner, 2026-12-15; decisions 0028 and 0048). Today
        neither `web` nor the web-host sets a prepared set, so every head is built per
        request (status digits by a `% 10` loop, the reason phrase looked up, `Server` and
        `Content-Type` written field by field), on HTTP/1.1 and HTTP/2 alike. The route
        table is a type and each handler's result type lists every outcome, so the heads
        are known at compile time:
    - [x] per (handler, outcome), a `constexpr` `http::prepare_response` image (status
          line, `Content-Type`, `Server` when the name is a constant, the host's always
          fields) and its `http2::prepare_response` HPACK image, one shared image per
          distinct (status, content type, fields) across the table: the router prepares
          one text head (status line and the default `Content-Type`) per status its
          routes declare (`web/detail/heads.hpp`), lists them as `prepared_heads`, and
          HTTP/2 sends a listed head as its HPACK image (`http2::head_pairs`);
          `web_heads_test`, `web_serve_test`, `web_h2_test`, `http_heads_test`,
          `http2_heads_test`.
      - [ ] `Server` and the host's always fields stay run-time fields: the server name
            is a run-time config string and always_fields a run-time view; a head with
            them needs the name as a type (a host template parameter).
      - [ ] a body type's own `Content-Type` (web-json's `application/json`, a
            `body_writer` specialization) and a handler that binds the response get no
            prepared head: their heads would come from the body type (web-json is
            another worker's component).
      - [ ] hello_minimal grows by 677 bytes on kvm-x86_64 (`.rodata` +448: six
            HTTP/1.1 images; `.data` +144: the head table; `.text` +96 net:
            `use_text_head`), which the brief asked not to happen: a program without
            HTTP/2 still pays for the HTTP/1.1 images it now sends. Smaller: drop the
            refusal heads, or keep the images and not the table.
    - [x] at run time only what varies: `Date` (formatted once a second and shared),
          `Content-Length` (through `charconv`), per-request fields such as
          `Retry-After`, and the body; the built-in refusals (400, 404, 405 with `Allow`
          for the path's routes, 406, 415, 501) prepared the same way: the router's
          400, 404, 405, 413, 415, 500 and 501, each predicate's failure status (406
          for `accepts`) and its OPTIONS 200 use their heads; `Allow` and `Retry-After`
          stay added fields; http's run-time head now writes `Content-Type` before
          `Server`, so a prepared head is the same bytes.
      - [ ] `Date` is still formatted per response (`http::date_field`), not once a
            second and shared.
    - [ ] evidence: `http_bench`/`web` benchmark requests per second and bytes written
          per head before and after, on a quiet machine; `footprint.py diff --symbols` on
          hello_web and hello_web_https (the read-only images against the head-building
          code removed); the twin and curl tests unchanged byte for byte on the wire;
      - [x] `footprint.py diff --symbols --base main` on kvm-x86_64: hello_web (which is
            the HTTPS and HTTP/2 image) +2951 bytes (`.rodata` +3168: ten HTTP/1.1 and
            ten HPACK images and the pair table; `.text` +1408: the router's `invoke`
            inlined twice, +842, and HTTP/2's lookup in `write_head`, +329), no
            head-building code removed (the run-time path stays for the heads not
            prepared); hello_minimal +677 (the gap above). The twin (60 cases) and
            `hello_web_linux` pass unchanged; the HTTP/1.1 wire order of `Server` and
            `Content-Type` changed (`Content-Type` first), which neither checks.
      - [x] prepared heads: http_bench before/after on a quiet machine, under the lock
            (`http_bench` "minimal GET, keep-alive, prepared head" against "minimal GET,
            keep-alive"; the lock did not grant at load about 11 while two workers
            built, and the run was stopped). Measured by the lead in a quiet window (load
            0.97 to 1.34, `collect.py --ab`, Clang 20): minimal GET keep-alive 471.9 ns
            before the change and 474.9 after with a run-time head, 445.5 with the
            prepared head (6.2% less per request); the other rows within 2%. In the http
            README's Benchmarks.
    - [x] after HTTPS and HTTP/2 are in hello.cpp (12g (f)), since it changes the same
          server paths.

## Benchmarks carried from 13k

- From phase 13k, Benchmark numbers for the phase 9 paths, on a quiet machine:
  - [ ] `tcp_bench`'s segment rows are 12 to 23% slower than the quiet run of
        2026-12-10 (747 against 605 ns end to end) while its congestion-control rows
        are unchanged: find what grew on the segment path.
  - [ ] `try_push_with` (`vtr/sync/rings.hpp`) has no benchmark case: `sync_bench`
        times push and drain, not it.
- From phase 13k, The parse regression recovered:
  - [ ] The round trips are still 5 to 29% slower than before both arenas (a
        minimal GET 3,352 instructions against 2,748, 477 ns against 383): the
        request's arena acquired, the head copied into it and the arena given back,
        238 instructions at d5389ca0, and 295 more from the commits after it (the
        handler boundary, awaited and pulling handlers, prepared heads). Find which
        of the later commits cost what, and recover what a request that uses none of
        them pays.
