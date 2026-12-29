# Phase 17: Memory and code size

*Milestone numbers in the items are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

What hello-web and the libraries under it hold in memory, and the bytes of code in their
images: pools, arenas, coroutine frames, sections. From phase 12h.

**Reached when** each item is closed by its number: won, or not worth it and said why. A
trace of [phase 16](phase-16-performance-loop.md) that asks for one of them takes it earlier.

## Items

### Memory: pools, arenas and frames (from phase 12h)

*8 done: [in full](done/phase-17-memory-and-size.md).*

- From phase 12g (2026-12-17):
  - [ ] Pools draw pages on demand (the owner, 2026-12-16; `plan/rules.md`, "Pools take
    pages on demand"): buffer pools, object pools and arena sources get memory dynamically
    from a page-level provider, akin to VirtualAlloc, not from static arrays or a fixed
    carve. Found in hello_web on kvm-x86_64 (.bss 10.9 MB): `tcp_memory` (7,077,888 bytes,
    48 connections' buffers), the host's `rx_pool` (787,008), `conn_buffers` (655,616),
    `tx_pool` (524,736), `resp_buffers` (164,096), `reasm_pool` and `dhcp_pool` are static
    arrays sized at compile time, and the boot code carves `heap_bytes` (16 MiB by
    default, 4 MiB in the web host) for the system page heap, which cannot grow past it.
    - [x] A decision record, proposed for the owner: (done: plan/done/phase-17-memory-and-size.md)
    - [x] (a) Chunk providers free what they give (0113 item 2): (done: plan/done/phase-17-memory-and-size.md)
    - [x] (b) The system page heap grows by 2 MiB chunks and gives wholly free ones back with one spare... (done: plan/done/phase-17-memory-and-size.md)
      - [x] default_pool gives its per-CPU chunks back (0113's question, decided by Claude under the... (done: plan/done/phase-17-memory-and-size.md)
        - [ ] The cost recovery's final code (allocators, arena, pools) has no footprint
              diff on either arch (`footprint.py diff --symbols` against 1996f63b on
              hello_web, kvm-x86_64 and qemu-aarch64); the last, before its final short
              paths, was hello_web .text -160 on kvm-x86_64.
        - [ ] hello_web grew (`footprint.py diff --symbols` against main, 2026-12-17):
              .text +1,888 on kvm-x86_64 and +4,096 on qemu-aarch64 (symbols +1,708 and
              +2,364), the give-back's four functions 463 and 532 bytes of it.
        - [ ] No image run shows a chunk given back: the memory report at idle
              (kvm-x86_64, 2026-12-17) read "default pool: 1 chunks held, 0 given back",
              the run's frames fitting the executor core's first chunk. A load past two
              chunks (512 KiB of frames on one core) would show it: a burst case in
              `hello_web_qemu` that reads `/metrics`' `memory.default_pool` (decision 0116
              amendment A3, which replaced the report) before and after.
        - [x] Giving a chunk back no longer walks all of the CPU's free lists (decision 0235, 2026-12-24): (done: plan/done/phase-17-memory-and-size.md)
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
    - [x] (c) No-MMU builds keep one region, all free RAM between .bss and the stack, from the linker... (done: plan/done/phase-17-memory-and-size.md)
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
    - [x] (d) paged_buffer_pool<A> (0113 item 7): (done: plan/done/phase-17-memory-and-size.md)
      - [x] The paged pool's code measured in hello_web and shrunk: (done: plan/done/phase-17-memory-and-size.md)
        - [x] The paged pool's members in hello_web shrunk from 2,152 to 1,355 bytes on kvm-x86_64 (nm... (done: plan/done/phase-17-memory-and-size.md)
          - [ ] Still above 0113 item 14's estimate of about 600 bytes: `release` (467 and
                396) and `take_slab` (287 and 284) are most of it. Since (2026-12-17, `nm`
                on kvm-x86_64): doubly linked slab lists (no walk to unlink; `give_slab`
                unlinks) and a 32-bit index division: `release` 327, the destructor 93,
                `grow` 161, `give_slab` 146 (+32), `take_slab` 287: 1,029 bytes with the two
                record functions (was 1,204); `pools_bench`'s slab case 931.9 against 937.9,
                acquire and release 65.8 equal. qemu-aarch64 not measured. Tried and
                reverted: `take_slab`'s loop over locals (278, -9 bytes, +1 instruction).
        - [x] A slab taken and given back, looked at after the shrink (insn.py --by-function, linux-clang... (done: plan/done/phase-17-memory-and-size.md)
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
    - [x] (e) TCP buffers as leases (0113 item 8): (done: plan/done/phase-17-memory-and-size.md)
      - [ ] `netstack_bench` has no benchmark of a data segment, so the brief's
            before-and-after of one was not taken.
    - [x] (f) The web hosts' and examples' static pools are paged pools (0113 item 13's list, and... (done: plan/done/phase-17-memory-and-size.md)
      - [x] From (d)'s self-review: (done: plan/done/phase-17-memory-and-size.md)
        - [x] hello_web's committed memory measured in the running image: (done: plan/done/phase-17-memory-and-size.md)
          - [ ] The gauge leaves out runs above half a chunk (taken from the source
                directly; counting them costs every heap a field), and a slab's record in
                `default_pool` is in the gauge's held pages but in no pool's line.
    - [x] (g) Object and frame pools (0113 item 9): (done: plan/done/phase-17-memory-and-size.md)
    - [x] (h) The twin under a refusing allocator (0113 item 11, sim::faulty_allocator): (done: plan/done/phase-17-memory-and-size.md)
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
      - [x] The web-app twins (m1_sim*) run under the refusing allocator: (done: plan/done/phase-17-memory-and-size.md)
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
      - [x] The design, in 0113 item 15: (done: plan/done/phase-17-memory-and-size.md)
      - [x] (i1) Run-time limits, tables sized once: (done: plan/done/phase-17-memory-and-size.md)
      - [x] (i2) Connection slots in chunks: (done: plan/done/phase-17-memory-and-size.md)
      - [x] (i3) The scans that ran per SYN or per open became lists or indexes: (done: plan/done/phase-17-memory-and-size.md)
        - [ ] MEASURE: the 1,000,000-slot benchmarks in a quiet window, before and after:
              `netstack_bench --filter "1,000,000"` on the before binary (main plus the
              bench, commit eb7d69c9) and the after binary (this branch), both linux-clang;
              the README's table holds the unquiet numbers.
        - [ ] The index's cost on the SYN path (`insn.py --by-function`, linux-clang,
              against the merge base's `netstack_bench`): a SYN at a full stack answered
              with a cookie 2,348.2 instructions against 2,324.1 (+1.0%), a SYN at an empty
              1,000,000-slot table 6,545.8 against 6,528.2 (+0.3%): a hash and a probe
              where the old scan read one or two listeners. A pure ACK is unchanged
              (1,439.1 at 1 and 32 connections); a segment to no connection 1,501.1 against
              1,541.1 (-2.6%), an open, abandon and SYN 10,251.8 against 10,422.1 (-1.6%).
      - [x] (i4) The configured limit: (done: plan/done/phase-17-memory-and-size.md)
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
      - [x] The design, recorded as a decision before the code: (done: plan/done/phase-17-memory-and-size.md)
      - [ ] The code, in 0114 item 9's six steps: the libraries/core/arena component
            (`alloc::arena`, `arena_memory`, src/arena.cpp, testing/memory.hpp); the servers
            without their `Arenas` parameter, each composition giving an `arena_memory` (the
            hosts' over `arena_pages`, heap pages of a host option's size), a refused
            allocation answered 503 in `http` and `http2` (431 stays for a head over
            `max_head`); `web`, `uri`, then the parser and clients taking `alloc::arena&`;
            the old types removed. `http_bench`'s heads and `hello_web_memory`'s peaks
            retaken (its table gains pages and runs); `footprint.py diff --symbols` on
            hello_web, both arches.
        - [x] Step 1: libraries/core/arena (vtr::arena): (done: plan/done/phase-17-memory-and-size.md)
          - [x] An adversarial review of libraries/core/arena (adversarial-review): (done: plan/done/phase-17-memory-and-size.md)
            - [x] ARR-1: http2 reads nothing of the request's head after a take: (done: plan/done/phase-17-memory-and-size.md)
              - [ ] A pulling handler that takes the arena before its body's end
                    (`http::request::take_arena`) gets no trailers: the head struct is in
                    the arena it took. Moving the head struct into the stream slot (a
                    `request_head` per slot, about 100 bytes) or deferring that take as
                    `body_reader::take_arena` does would keep them.
            - [ ] ARR-9: `arena_test` runs on no 32-bit target (`vtr_test` skips
                  freestanding presets, and this machine has no 32-bit hosted libraries for
                  `g++-14 -m32`); the 32-bit sizes are checked by reading only (a Known
                  hazard in the README).
            - [x] The fixes' cost recovered (insn.py --base the merge base 1996f63b's binary, linux-clang... (done: plan/done/phase-17-memory-and-size.md)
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
        - [x] Step 2: the servers and their users. (done: plan/done/phase-17-memory-and-size.md)
          - [ ] The UEFI host's arena page size is `default_arena_page_bytes` alone: the
                UEFI hosts read no load options or other start-up configuration, so an
                option there needs that mechanism first ((i4) found none either: its
                connection limit is set in the application's `run` call; what the
                mechanism needs is under (i4)'s load-options sub-item).
          - [x] hello_minimal's growth of .text +2,224 and .bss +29 on kvm-x86_64 (allocate_more 828... (done: plan/done/phase-17-memory-and-size.md)
            - [ ] `default_take` and `default_give` each inline `default_pool`'s small path
                  (1,057 bytes together); one out-of-line `allocate` and `deallocate` in
                  allocators that both call would save about half. Not measured; not tried
                  (2026-12-17): they are the only run-time-size callers in hello_web, so an
                  out-of-line copy moves the bytes rather than sharing them, unless a second
                  caller appears.
          - [x] hello_web_qemu reads the serial log by position: (done: plan/done/phase-17-memory-and-size.md)
            - [ ] Run 7 of those 10 failed "GET /now (http): not NTP's time after 30 s"
                  (44.4 s): the image added both pool servers (fd00:76:74::1 and
                  192.168.100.1) at 08:58:46 and logged no NTP line after, quality
                  stayed "rtc". Find whether the lab's chronyd answered (capture the
                  lab's port 123) or the client stopped polling.
          - [ ] Not rerun after the last merge of main into step 2: the http and http2
                gates and the linux-gcc set (qemu-aarch64's `hello_web_qemu` and `m1_uefi`
                passed on main after the merge, 21.2 s and 27.7 s).
          - [ ] MEASURE: http_bench's round trips in wall time against the merge base, on a
                quiet machine: build http_bench on linux-clang at 033c1dc0 (a detached
                worktree, `tools/check.py build -p linux-clang http_bench`) and here, then
                `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs 5 --ab
                BASE/build/linux-clang/vtr/http/http_bench
                build/linux-clang/vtr/http/http_bench`. The instruction counts are in the
                http README's Benchmarks.
          - [ ] MEASURE: `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs
                5 arena_bench` (linux-clang), its nanoseconds per operation into the
                README's Benchmarks; the instruction counts are recorded there.
        - [x] Steps 3 and 4: (done: plan/done/phase-17-memory-and-size.md)
          - [x] uri_bench's cases make one arena over their room and rewind it after each operation (rewind, 53... (done: plan/done/phase-17-memory-and-size.md)
            - [ ] normalize and resolve stay 30 and 11 instructions over the numbers through
                  `arena_ref` (whose cases made a `span_arena` per operation, three stores,
                  where these rewind, 53); not broken down by function. With the cheaper
                  `rewind` (2026-12-17, measured before `release`'s last short paths, not
                  remeasured): normalize 3,329.2 (target 3,312.3), resolve 1,451.2 (at
                  target 1,453.2), decoding 1,039.1.
        - [x] Step 5: the parser (head_parser, response_parser, parse_trailers, parse_response_trailers... (done: plan/done/phase-17-memory-and-size.md)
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
        - [x] Step 6: allocators loses arena.hpp (arena_operations, span_arena), arena_ref.hpp... (done: plan/done/phase-17-memory-and-size.md)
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
  - [x] The states of dhcp::client and dhcp6::client share decision 0040's block with Clang too. (done: plan/done/phase-17-memory-and-size.md)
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
  - [x] USB and SD hold the frames of a bring-up, a recovery and a card's search only while they run... (done: plan/done/phase-17-memory-and-size.md)
    - [ ] The images' code grew, since each such step has a `destroy` function of its own.
      Sum of the symbols on qemu-aarch64-kernel: `kernel_usb_demo` +1,904 bytes, the
      hot-plug demo +5,540, USB storage +6,892 (over xHCI +5,204), `rpi_3b_sd` +4,712,
      `web_app_rpi_3b` +7,252, `web_app_rpi_3b_lan` +6,168. `.text`, which grows in steps
      of 2 KB: +2,048 to +8,192. An image without USB or SD: +0.
    - [x] lan95xx::device holds the frames of a register access, a PHY interrupt and a halt's clear only... (done: plan/done/phase-17-memory-and-size.md)
      - [ ] The LAN image grew by 2,384 bytes of symbols (`.text` +2,048);
        `web_app_rpi_3b` by 40.
    - [ ] The new counters `no_memory` of the supervisor, `ecm_device` and
      `lan95xx::device` are not in the statistics that `examples/web-app/rpi_usb.hpp`
      writes.
  - [x] The same cause in storage: (done: plan/done/phase-17-memory-and-size.md)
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
  - [x] mdns sends what passes one packet of config::mtu as several messages, and never in IP fragments... (done: plan/done/phase-17-memory-and-size.md)
    - [ ] `config::mtu` is 1500 unless the composition says otherwise, and no web host
      sets it. On a link with a smaller MTU a full message is still sent in fragments.
  - [x] mdns::responder::run awaits its steps from the shared block of decision 0040 under Clang too. (done: plan/done/phase-17-memory-and-size.md)
    - [ ] It costs code. The whole batch (`footprint.py diff --symbols` on kvm-x86_64)
      added 2,816 bytes of text to `web_app_uefi` and 3,200 to `hello_web`. In
      `web_app_uefi` 593 are the shared block's `replace`, and about 1,300 the functions
      that begin and end the steps' frames, which Clang had left out.
    - [ ] With Clang two of the four calls of `goodbye` are still in `run`'s frame (488
      bytes, `tools/frames/frames.py list`). Making the task in a variable first does not
      change that; one call for all four would.
  - [ ] The web app's `--hostname` (`examples/web-app/linux_common.hpp`) and
    `web::mdns` (`mdns_option.hpp`) name only the length when they refuse a name.
- From phase 12l batch 5's self-review, its list of what to try on a network service
  (batch `protocol-list`, 2026-12-24):
  - [x] `dns` remembers a failure and asks a server three times at most (RFC 9520, its
    matrix `research/protocols/compliance/rfc9520.md`; decision 0236).
    - [ ] The web hosts' `lease_resolver` and `listed_resolver` call `set_servers` only when
      the servers' addresses change. When a link returns with the same server, a name whose
      lookups failed while it was away fails for up to 30 s more: the hosts should call
      `flush` when the link or an address is back.
  - [x] dhcp and dhcp6, stopped between a Request and its answer, wait for the answer (4 s and 1 s at... (done: plan/done/phase-17-memory-and-size.md)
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
    - [x] One console formatter: (done: plan/done/phase-17-memory-and-size.md)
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
