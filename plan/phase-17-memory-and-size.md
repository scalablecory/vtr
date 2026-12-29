# Phase 17: Memory and code size

*Milestone numbers in the items are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

What hello-web and the libraries under it hold in memory, and the bytes of code in their
images: pools, arenas, coroutine frames, sections. From phase 12h.

**Reached when** each item is closed by its number: won, or not worth it and said why. A
trace of [phase 16](phase-16-performance-loop.md) that asks for one of them takes it earlier.

## Items

### Memory: pools, arenas and frames (from phase 12h)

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
        - [ ] No image run shows a chunk given back: the memory report at idle
              (kvm-x86_64, 2026-12-17) read "default pool: 1 chunks held, 0 given back",
              the run's frames fitting the executor core's first chunk. A load past two
              chunks (512 KiB of frames on one core) would show it: a burst case in
              `hello_web_qemu` that reads `/metrics`' `memory.default_pool` (decision 0116
              amendment A3, which replaced the report) before and after.
        - [x] Giving a chunk back no longer walks all of the CPU's free lists (decision
              0235, 2026-12-24): done by sorting, not by the per-chunk mask of buckets
              first proposed here. The frees of a burst move free blocks to lists in their
              own chunks' headers, a bounded number each, and a chunk leaves with its
              blocks. At most 1.07 blocks looked at a free for small blocks and 2 for
              large ones, 1024 in one free (`allocators_burst_test`); `allocators_bench`
              has two rows for a burst, their numbers in the README.
          - [ ] What still costs more than before it (quiet machine, ns a block): a burst
                freed in order 12.1 (11.4), a block merged from another thread and reused
                3.1 to 3.2 (2.8 to 3.0) in batches of up to 4096.
        - [ ] `default_pool::prepare_cpu` counts its probe block (a block left counted
              would pin the CPU's first chunk); only the no-OS SMP platforms call it and no
              test checks the count it leaves.
        - [ ] `hello_web_qemu` on kvm-x86_64 failed once in five runs (2026-12-17): "no
              mDNS address line reports the ULA SLAAC address added (2 added in all, 0
              unnamed; the image has 3)"; the four reruns passed. The cause is not known.
      - [ ] `storage_demo_uefi` on qemu-aarch64 hung once in the firmware (no line from
            the image in 340 s, exit status None) and passed in 13 s on the rerun; the
            cause is not known (AAVMF's boot order over the test's disks is a guess).
      - [ ] The page heap gives many runs back in quadratic time when they are freed in a
            scattered order: `chunk_page_heap::give_back` walks every free run of the
            heap, under its lock, each time a 2 MiB chunk is all free. 4 KiB pages from
            `alloc::pages`, shuffled (2026-12-24, Ryzen 9 5950X under WSL2, g++ 14 -O2,
            shared machine): 100 MB take 5 ms, 800 MB 1.3 s; 27, 101 and 202 runs looked
            at a free at 100, 400 and 800 MB. While it walks, another core that frees or
            grows may wait on the lock, and one that allocates finds the lists empty and
            takes new pages.
        - A user meets it through `paged_buffer_pool`, whose slab goes back when its last
          buffer does: the native stack's TCP buffers (`tcp_buffer_pools`) when very many
          connections close in another order than they opened. Leased and released, ms and
          runs looked at a slab, at load 8 to 15:

          | Buffers | 100 MB in order | 100 MB shuffled | 400 MB in order | 400 MB shuffled |
          |---|---|---|---|---|
          | 512 bytes, 4 KiB slabs | 16, 5.7 | 40, 27 | 67, 6.2 | 516, 103 |
          | 4096 bytes, 16 KiB slabs | 12, 13 | 14, 36 | 58, 14 | 143, 110 |

          At 25 MB it is 3 to 7 ms in all. `default_pool`'s chunks do not meet it (at most
          0.12 runs a free up to 800 MB: runs of 256 KiB, few to a chunk).
        - The program (`tools/probe.py`; the runs were counted in a copy of
          `chunk_heap_impl.hpp` with a counter in `give_back`'s first loop):
          `vtr::paged_buffer_pool<> pool(512); std::vector<vtr::lease> v(819200);`, fill
          it with `pool.try_acquire()`, `std::shuffle` it with `std::mt19937(3)`, then
          time `for (auto& b : v) b = {};`. For pages: `alloc::pages::allocate(4096)`.
        - A fix is tested by a count of runs looked at, as decision 0235 item 6 has it for
          `default_pool`: linear in the runs freed, with a bound for one free.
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
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [ ] The buffer pool's free-list node lives in the buffer, and there is no batch call
    (WR-C2, M): `try_acquire`'s `free_ = n->next`
    (`libraries/core/pools/include/vtr/pools/buffer_pool.hpp`) reads the buffer's first
    line. Measure first: receive on virtio with a cache-cold pool. On x86 the device
    writes into the cache, so the miss may not exist; move the node out of the buffer or
    add a batch call only if the number shows it.
- From phase 12l, dhcp6's guide (2026-12-24):
  - [x] The states of `dhcp::client` and `dhcp6::client` share decision 0040's block with
    Clang too. `run`'s frame under linux-clang: dhcp6 30,648 bytes to 392, dhcp 4,952 to
    336. All frames at once (`dhcp6_cost`, `dhcp_cost`): Clang 30,728 to 3,280 and 5,000
    to 1,616, GCC 7,064 to 2,464 and 2,720 to 2,224. The tests `dhcp6_frames` and
    `dhcp_frames` hold each state to `tests/frames.json`.
    - Cause: `vtr::task` is marked `coro_await_elidable`, so Clang puts the frame of a call
      that is awaited at once into the caller's, once for each call site, side by side, and
      never asks the promise's `operator new`. `run` now makes the task in a variable and
      awaits that. The states were large in themselves because each held several copies of
      a received message (about 400 bytes, two DUIDs of 131 in it) and up to four copies of
      `transact`: one of each per state now, and `parse` runs in a plain function.
    - `hello_web` on kvm-x86_64, `/metrics` 3 s after `hello_web_qemu`'s requests, one run
      each: page heap 309 pages held to 295 (56 KiB less), 512 taken in both. It has no
      gauge of the peak.
    - [ ] The images' code grew with the fixes, the new states and `start_over`: `.text` of
      `hello_web` +1,904 bytes on kvm-x86_64 (1,253,450 to 1,255,354) and +2,048 on
      qemu-aarch64 (1,132,008 to 1,134,056), of `hello_minimal` +496 and +1,804. Each
      state has a `destroy` function of its own now (365 to 500 bytes), and
      `single_instance_pool::replace` is linked (593).
  - [ ] The helper lets the next client do it again: `single_instance_over` accepts an
    elidable `vtr::task` in silence. Proposal: a task type without the mark for a state's
    coroutine, as `web::handler_task` is, or a promise whose `operator new` refuses this
    allocator for an elidable task at compile time. `http`, `mdns` and `ntp` use the helper
    too, so it waits for their owners. There (linux-clang) the block is unused as well
    (`mdns` is done, below), but each has one call site: `ntp`'s `run` 1,304 bytes and
    `run_named` 1,424, `http`'s `connection::run` 44,896 in its test, of which 37,776 are
    the test's own handler.
  - [x] USB and SD hold the frames of a bring-up, a recovery and a card's search only while
    they run, with Clang too. The most frame memory at once over the simulated hosts, on
    linux-clang: `msc::disk::start` 49,200 bytes to 2,952, a read 9,856 to 1,976;
    `hub_watcher` waiting 14,680 to 1,296; `cdc::supervisor` watching 7,080 to 1,040
    (13,984 to 1,592 behind a hub); a read of `sd::card` 5,872 to 1,944, of
    `high_speed_card` 10,456 to 2,168. No transfer takes more allocations. The GCC numbers
    and the counts are in the two READMEs; `usb_frames`, `usb_mass_storage_frames` and
    `sd_frames` hold the sizes, and `usb_refused_test` and `sd_refused_test` show what a
    refused frame leaves.
    - Fixed with it, each with a test that fails on the old code: a refused frame left
      `msc::disk` and both cards in use for good, a card in a data state, a stick without
      the recovery it needed; it ended `hub_watcher::run` and `cdc::supervisor::run`; and a
      device whose `enumerate_port` it broke off answered at address 0 for the next one.
    - [ ] The images' code grew, since each such step has a `destroy` function of its own.
      Sum of the symbols on qemu-aarch64-kernel: `kernel_usb_demo` +1,904 bytes, the
      hot-plug demo +5,540, USB storage +6,892 (over xHCI +5,204), `rpi_3b_sd` +4,712,
      `web_app_rpi_3b` +7,252, `web_app_rpi_3b_lan` +6,168. `.text`, which grows in steps
      of 2 KB: +2,048 to +8,192. An image without USB or SD: +0.
    - [x] A refused frame ends no loop of a driver that must go on. In `libraries/platform`,
      `libraries/storage` and `hal/` there are five such loops, and each of their awaits
      that takes a frame is in a `try` (the others, `submit` and `io::pause_until`, are
      awaiters without one): the `run` of `cdc::supervisor`, `hub_watcher`, `ecm_device`,
      `hid::keyboard` and `lan95xx::device`. The last three ended, and the two network
      devices then counted a request as in flight for good, so that `detach()` timed out
      (`usb_refused_test`, `lan95xx_refused_test`). All other loops with an await belong to
      one operation, whose caller gets the exception; `fat`'s and `exfat`'s too.
    - [x] `lan95xx::device` holds the frames of a register access, a PHY interrupt and a
      halt's clear only while they run (linux-clang): `start` 33,376 bytes to 3,808, `run`
      13,856 to 400; `lan95xx_frames` holds them. With Clang a `start` takes 75 frames, not
      2. Fixed with it: a refused frame could take the scratch lease along, or leave a
      device `ready()` whose `start` had failed.
      - [ ] The LAN image grew by 2,384 bytes of symbols (`.text` +2,048);
        `web_app_rpi_3b` by 40.
    - [ ] The new counters `no_memory` of the supervisor, `ecm_device` and
      `lan95xx::device` are not in the statistics that `examples/web-app/rpi_usb.hpp`
      writes.
  - [x] The same cause in storage: nine coroutines of `exfat` and seven of `fat` keep a frame
    of their own (`noinline`), so a caller's no longer holds one for each call it makes. What
    the pool gives an operation at once, linux-clang (`exfat_cost`, `fat_cost`): `exfat`'s
    `repair` 58,440 to 13,552, `rename` 48,592 to 21,872, `open` 47,936 to 19,184, `mkdir`
    33,312 to 17,520, `mount` 10,400 to 4,336; `fat`'s `repair` 42,688 to 9,280, `open`
    37,824 to 14,272, `mkdir` 28,912 to 13,888, `remove` 20,720 to 12,864.
    - [ ] It costs code where a volume is used over several devices: `storage_demo_uefi`
      (`fat` over three) +7,892 bytes of symbols on qemu-aarch64 and +1,114 on kvm-x86_64;
      `kernel_xhci_storage_demo` (both libraries, one device) +5,204 on
      qemu-aarch64-kernel.
    - [ ] And two frames from the pool for each sector that is not cached: `exfat`'s `stat`
      in a directory of 1000 names +2.8 to 3.9% instructions, `fat`'s operations up to
      +1.8% (linux-clang, a device in memory; GCC's `exfat_bench` is unchanged). In time
      `exfat`'s `stat` takes 3.8 to 5.4% longer: the last of 1000 names of one length 130.7
      us, not 124.4; of mixed length 98.1 us, not 93.1; the 64th long name 6.98 us, not
      6.73 (2026-12-25, linux-clang, a Ryzen 9 5950X under WSL2, quiet at a load of 1.6 at
      most, pinned, the median of three alternating runs of `exfat_bench --filter stat`;
      the runs after the change differ by up to 7%). `fat`'s time is not measured.
  - [ ] Libraries whose operations change something in steps, and which nobody has tried
    with each coroutine frame refused in turn: `usb`, `sd`, `dhcp`, `dns`, `executor`. A
    frame refused half way is where `exfat` left two names for one file, and each device
    error at the same place did it too. The tool is
    `vtr/allocators/testing/refuse_nth.hpp` with `vtr_test(... REFUSES_NTH)`; the pattern
    is `libraries/storage/exfat/tests/exfat_step_test.cpp`. GCC is the compiler to try,
    which takes a frame for every inner call. `partition` writes nothing to a device, and
    `flash` and `sdio` keep no structure over several writes (by reading).
  - [ ] The new counters (`send_errors`, `unusable_acks`, `no_addresses`,
    `address_refused` and dhcp6's `send_no_buffer` and `send_short_buffer`) are shown
    neither by `examples/web-app/report_net.hpp` nor by the web host's `/metrics`
    (`metrics_fill.hpp`).
- From phase 12l, `mdns`'s and `linklocal`'s guides (2026-12-24), defects of behaviour
  and not of memory, here because the services' other findings are:
  - [x] `mdns::responder::run`, called again on one object, begins anew: it probes for the
    name, announces it and says goodbye (`mdns_rerun_test.cpp`).
  - [x] What strangers and a lost address do to `mdns` (a sceptical reader's findings): an
    asker from off the subnet is answered to the group and not by unicast (RFC 6762 11);
    a goodbye goes only out of an address that the machine still has. A question from
    another port on the link stays unlimited: RFC 6762 6.7 wants an answer to each, and a
    neighbour can write to its victim without us.
  - [x] `mdns` sends what passes one packet of `config::mtu` as several messages, and never
    in IP fragments (RFC 6762 17): probes name by name, the rest record by record, over
    both families (`mdns_split_test`). The other way, to refuse the set, would have kept a
    machine from offering what a list of services can say in two packets. Refused is only
    a service whose own probe passes a packet. Each part goes to everybody on the link.
    - [ ] `config::mtu` is 1500 unless the composition says otherwise, and no web host
      sets it. On a link with a smaller MTU a full message is still sent in fragments.
  - [x] `mdns::responder` sets the TTL when `run` starts, and not in its `noexcept`
    constructor. A socket that refuses it ends `run` by an exception (`mdns_rerun_test`).
  - [x] `mdns::responder::run` awaits its steps from the shared block of decision 0040
    under Clang too. Most frame bytes at once in `mdns_cost` (a name; a name and a
    service), and frames taken in 23 hours: Clang 20 optimized 3,752 and 4,568 to 2,440
    and 2,688, 24 to 26 taken; GCC 14 debug 4,064 and 4,200 to 3,648 and 3,776, 38 to 33.
    - [ ] It costs code. The whole batch (`footprint.py diff --symbols` on kvm-x86_64)
      added 2,816 bytes of text to `web_app_uefi` and 3,200 to `hello_web`. In
      `web_app_uefi` 593 are the shared block's `replace`, and about 1,300 the functions
      that begin and end the steps' frames, which Clang had left out.
    - [ ] With Clang two of the four calls of `goodbye` are still in `run`'s frame (488
      bytes, `tools/frames/frames.py list`). Making the task in a variable first does not
      change that; one call for all four would.
  - [x] `dhcp::client::run`, called again on one object that had an address, asks for one
    at once, and `dhcp6::client::run` too (batch `dhcp-frames`).
  - [x] `mdns::valid_hostname` takes letters, digits and hyphens alone, no hyphen first or
    last (RFC 1123 2.1). Only configuration goes through it, no name from the network.
  - [ ] The web app's `--hostname` (`examples/web-app/linux_common.hpp`) and
    `web::mdns` (`mdns_option.hpp`) name only the length when they refuse a name.
  - [x] `linklocal` counts the conflicts that lead to the rate limit anew after an address
    that was held for a minute.
- From phase 12l batch 5's self-review, its list of what to try on a network service
  (batch `protocol-list`, 2026-12-24):
  - [x] `simulation` has sweeps that stop a run, or let something happen to it, at every
    moment (`vtr/net/testing/stop_sweep.hpp`), each fault of a toy found by them.
  - [x] `dns`, `dhcp`, `dhcp6`, `mdns` and `linklocal` are held to the list
    (`tests/<name>_sweep_test.cpp`). One defect: `dns`'s doubled wait overflowed after 32
    rounds of servers that fail at once. What is left out, and why, is in the READMEs.
  - [x] `dns` remembers a failure and asks a server three times at most (RFC 9520, its
    matrix `research/protocols/compliance/rfc9520.md`; decision 0236).
    - [ ] The web hosts' `lease_resolver` and `listed_resolver` call `set_servers` only when
      the servers' addresses change. When a link returns with the same server, a name whose
      lookups failed while it was away fails for up to 30 s more: the hosts should call
      `flush` when the link or an address is back.
  - [x] `dhcp` and `dhcp6`, stopped between a Request and its answer, wait for the answer
    (4 s and 1 s at most) and give the lease back.
    - [x] `dhcp6` sends its Release, and its Decline after a stop too, up to four times,
      until the Reply, with the address off the interface (RFC 8415 18.2.7, 18.2.8; its
      matrix's rows 28 and 38 to 40). With a server that is gone a stop takes up to 18.5 s;
      `config::release_limit` shortens it.
    - [ ] `dhcp`'s RELEASE is sent once and lost with its packet, or when the server's
      hardware address takes longer than `release_linger` to learn.
- From phase 11, Request bodies over HTTP/3 stream to the pulled kinds:
  - [ ] `http3::server`'s `Frames` supplies only the handler tasks' frames; the
        quic driver's and `serve`'s still come from the default pool.
- From phase 11, /metrics counts HTTP/3's answers (decision 0116 amendment A6):
  - [ ] HTTP/3's datagram buffers and request streams are not in the boot report's
        worst case: no limit of the report bounds them.

### Code size (from phase 12h)

- [ ] One HTTP/1.1 server for both ports. The owner asked on 2026-12-25 whether it is compiled
      twice "because we don't type erase the source stream", and whether that gains anything:
      nearly nothing (`research/http1-per-stream-type.md`). An erased stream whose awaiters
      allocate nothing, with one handler type, in `https_server` alone: hello_web.efi is
      73,216 bytes (4.0 %) smaller, for 1 % more instructions of a small request over TCP
      and none over TLS; a program with one kind of stream pays nothing. The document lists
      what the prototype (0b7769715, off main) leaves out.
- [ ] TLS's handshake keyed by the hash, not by the cipher suite: AES-128-GCM's and
      ChaCha20-Poly1305's copies are the same code, about 34 KB (the same document).
- From phase 12g, (c) names in an image (decision 0107 item 10; 13j's T9):
  - [ ] The panic's image line and trace cost every VM image 1,410 bytes of text
    (`hello_minimal` kvm-x86_64: `_Unwind_Backtrace` 677, `vtr_image_line` 576, the
    walk and handler 147, `_Unwind_GetIP` 8); no option turns them off.
- From phase 12g, "`throw_trace_bench` remeasured on a quiet machine" (ticked):
  - [ ] The throw without the capture is a hand-linked copy (the bench's link
    command less its three wrap options), not a target: a `throw_trace_bench`
    variant linked without `vtr_throw_trace_capture` would let `collect.py --ab`
    rerun it from the build.
- From phase 12g, T1 (closed by the owner's delegation, 2026-12-21: residual bytes go to M6):
  - [ ] Two coro symbols are larger than pre-T1's by a few bytes in a program
        without the capture, so "identical" in the Done-when holds for frames
        and per program, not per symbol: on `coro_example` GCC
        `when_all_child::promise_type::final_awaiter::await_suspend` +2 and
        Clang `run<>` `.resume` +3 (both below the synthetic zero overall:
        Clang -44, GCC -103). Cause: the child reaches the state through the
        tagged link, so a member pre-T1 read at offset 0 takes a displacement
        byte. Any link the walk can tell from a frame address costs that; the
        alternatives (a sentinel word in the state, a second boundary) cost
        more. Closing T1 with this residual is the owner's call.
  - [ ] The race children's residual in a program without the capture, so
        pay-for-use is not met for them on Clang: Clang `connect` `.resume` +16
        (`hello_web_events`) and +32 (`dns_connect_dual_test`) bytes against
        the synthetic zero, from storing the group's address plus
        `async_end_tag` at each `race_start` (register allocation around the
        tagged address); GCC `race_child::promise_type::final_awaiter::
        await_suspend` +2 (a displacement byte reading through the tag, as the
        `when_all` residual above). `footprint.py diff --symbols` also lists
        `vtr_coro_store_exception` at +91 (GCC) / +75 (Clang) bytes: an alias at
        `vtr_coro_keep_exception`'s address, 0 bytes in `.text` (section deltas
        above), but a symbol name in every program that links coro's boundary,
        which symbol-summing tools count at its target's size (the showcase's
        parts table: Runtime 45.6 to 45.8 KB). A program with the capture pays
        the walk's end-link test: `hello_web` kvm-x86_64 `.text` +16 bytes
        (`throw_trace::walk_from` 186 to 202), file size unchanged (1,435,648
        bytes; the showcase rewritten).
- From phase 11b, L1. Buffer waiting removed (decisions 0120, 0122, 0123 and 0121's waits, superseded by 0124) (the owner, 2026-12-22):
  - [ ] hello_minimal on linux-gcc grows by `reserve_descriptors` (241 bytes; `.text`
        +320 with its call), the descriptor check the lead directed; no other host
        grows.
- From phase 11b, One shared accept loop instead of six hand-written ones (http's serve_with, http2's server, web-host bulk.hpp, detail/https_server.hpp twice, the UEFI host, examples/https/https_app.hpp) (the owner, 2026-12-22):
  - [ ] The gate grows the images instead of winning back L3's growth (`footprint.py
        diff --symbols --base 7109ad4d5`, the whole batch): hello_minimal `.text`
        +1024 (kvm-x86_64), +0 (qemu-aarch64; symbols +880), +2816 (linux-gcc, most
        of it the growing table); hello_web +1696, +2048, +2496. `accept_wait`'s
        constructor, `after` and `wake` are 534 bytes on kvm-x86_64; each loop grows
        100 to 450 bytes with the larger awaiter in its frame. An out-of-line wait (one
        non-template body per executor type) is the likely saving: an inline
        retry-at-once fast path and an out-of-line sleeping path. Before M5's last
        line: the growth is in every image.
- From phase 11b, L3. A coroutine frame that cannot be allocated fails its spawn, not the process (the owner, 2026-12-22):
  - [ ] L3 costs hello_minimal the accept loop's catches (L1 and L3 together against
        fc653aa4, `footprint.py diff --symbols`): `.text` +160 on kvm-x86_64, +0 on
        qemu-aarch64, +960 on linux-gcc (of which L1's +320); hello_web stays smaller
        (`.text` -3520, +0, -2112).
- From phase 11b, L4. HTTP bodies and responses beyond one buffer (the owner, 2026-12-22):
  - [ ] The cost of L4 in programs whose responses fit, against 9a183b934 (`.text`
        bytes): hello_minimal +5904 on kvm-x86_64, +6288 on qemu-aarch64, +5067 on
        linux-gcc; hello_web +14320, +12288, +7104. About 3.1 KB is the cold out-of-line
        growth every server links (on kvm-x86_64: `response_more::append` 656,
        `spill_chunks` 422, `response_more::add` 345, `start_gather` 259, `make` 218,
        `spill_room` 197, `write_long_head` 158, `next_piece` 154), accepted as the
        design (decision 0124). The rest is inline in the coroutines (hello_minimal
        kvm-x86_64: `respond` +959, `buffered_request` +668, `read_body` +264,
        `send_error` +252) and, in hello_web, the error page (+2065, its cut) and
        `write_time_status` (+1506). One pass moved the reply's teardown out of line and
        pinned `json::basic_writer::value` out of line (hello_web +38560 before it). A
        footprint gate on one hello_web metrics lambda's size would keep that inlining
        from coming back unseen.
- From phase 11b, A streaming handler that sets a status outside 200 to 599 and returns without finish() gets its 500 (counted in invalid_status) behind any held response, then the close (the owner, 2026-12-22):
  - [ ] Its code, against 039a31ae (`footprint.py diff --symbols`): `hello_web`
    +102 symbol bytes on kvm-x86_64 (.text +96), all in `stream_request`.
    qemu-aarch64 and linux-gcc not measured.
- From phase 11b, A response held for the next pipelined request goes out on every end of that request on the ordinary server (the owner, 2026-12-22):
  - [ ] The fix's code, against 1061b42c (`footprint.py diff --symbols`):
    `hello_web` +136 symbol bytes on kvm-x86_64 (.text +96; the `.efi` +512 bytes),
    +160 on qemu-aarch64 (.text +0), +186 on linux-gcc (.text +128), in
    `stream_request`, `send_error` and `one_request`; `hello_minimal` -67 on
    kvm-x86_64 (.text -80) and +48 on qemu-aarch64 (.text +0).
- From phase 12g, The feed and /log (decision 0116 amendment A2) (the owner, 2026-12-22):
  - [ ] The option costs `hello_web` +83,760 B of symbols on kvm-x86_64
    (`footprint.py diff --symbols --base main`; .text +84,560), about 57,750 B once
    the second console formatter is gone (the sub-item below; 83,760 less its
    26,005, not measured as one diff). Most of what is left is `http`'s and
    `http2`'s streaming paths, which any events route pulls in.
    - [x] One console formatter: with `web::live_log` the UEFI host's
      `paced_console` and `log_feed_sink` both format through `log::text_target`
      (an output chosen at run time), so `console_sink` and the message formatter
      are instantiated once. `footprint.py diff --symbols --base main hello_web`:
      kvm-x86_64 −25,766 B (with the paced restart's +239: −26,005 for this
      change), qemu-aarch64 −21,012 B (+144: −21,156); `hello_web.efi` 1,451,008
      → 1,424,896 bytes (`readme_image.py measure`). An image without the
      live log keeps the window output it had: no image links the paced console
      without `web::live_log` today, so the zero cost holds by type identity, not
      by a diff. The serial path pays an indirect call per `console_chunk`
      bytes: `insn.py` on linux-clang's `log_bench`, a console line into an
      out-of-line output (the paced window's shape) 3,548.5 instructions, through a
      `text_target` 3,550.5. An inlined output takes 3,024.4, but no host's console
      is one.
    - [ ] The Linux host's stderr console and the feed's sink are still two
      instantiations (`console_sink<fd_out>` and `console_sink<text_target>`):
      Linux processes are not size-bound, so the change stopped at the images.
- From phase 12g, The Linux process and the twin name a coroutine's frames (the owner, 2026-12-22):
  - [ ] Measure what dropping `-rdynamic` (ENABLE_EXPORTS) from the TRACES Linux
    process and the twin saves (the dynamic symbol table's size), and whether the
    dladdr fallback is still needed for anything but the shared libraries' frames
    (libstdc++'s, libc's) and a stripped executable.
  - [ ] The Linux and sim `app.hpp` include `hosted_symbols.hpp` (and so
    throw-trace-linux's header) in every build: include it only in TRACES builds,
    so a program without the error page does not compile it (from the hosted
    frame-names self-review, 2026-12-16).
- From phase 12g, Retain the server's first public handshake failure before cleanup (2026-12-19) (the owner, 2026-12-22):
  - [ ] Selected Linux M1 diagnostic byte cost remains open: GCC text +3904,
    rodata +192, bss +32 bytes; Clang text +1936, rodata +272, data +208,
    bss +48 bytes. Existing footprint budgets were not raised.
- From phase 11, Request bodies over HTTP/3 stream to the pulled kinds:
  - [ ] hello_web's .rodata grows about 4.6 KB with the pulled bodies on both
        presets, which the symbol diff does not attribute (likely the image's name
        table). Suggested: `llvm-readelf-20 -S` on the base and head ELFs, the
        input `.rodata.*` sections in an lld `-Map`, and `llvm-strings-20` diffed
        for new panic or assert texts.
- From phase 11b, Multishot accept (IORING_ACCEPT_MULTISHOT):
  - [ ] Every uring program pays for the deferred-close wake: on linux-gcc
        hello_minimal `ring::ring` +50 bytes (the `freed_` source), `ring::reap` +86
        (the F_MORE check), `ring::close_now` +40.
- From phase 11b, Admission is a policy:
  - [ ] linux-gcc grows: hello_minimal .text +992, hello_web_events +1280 (both with
        the multishot listener the host now uses); the loop alone was +384 and +448,
        GCC at -Og keeping the admission lease's move and reset out of line on the
        admitted path (`accept_loop`'s resume 2635 bytes against `serve_with`'s 2327).
        Suggested fix: split the replying policy into `bool admit(...)` and `lease
        reply()`, called only after a refusal, so the admitted path touches no lease
        (about 30 lines: the concept, the loop, http's `serve_policy`, web-host's
        `plain_policy`); diff linux-gcc and kvm-x86_64, which is -80 today.
