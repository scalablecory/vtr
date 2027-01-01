# Phase 16: out of memory is a crash

The work of [decision 0295](../../design/decisions/0295-out-of-memory-is-a-crash.md), from
[the plan](../phase-16-performance-loop.md). The owner, 2027-01-01: "The system should
crash when it runs out of memory. If you tell me that anything is handled any differently,
by any sort of error handling beyond a log message attempt, then you are failing at your
goal."

**Done when** every source of memory panics where it has none, nothing above it has a path
for that case, and a search for the old ways finds only what item 4 of the record keeps,
each with its reason in a list here.

- [x] 1. **Sort.** [The table](phase-16-out-of-memory-table.md) says for each component
      what means memory and goes, and what means something else (a full ring or card, a
      configured limit, a full volume) and stays. `no_buffer_space` keeps the one meaning
      "full"; memory has no code.
  - [ ] The kernel's `ENOMEM` and Windows' `ERROR_COMMITMENT_LIMIT` become the same code as
        a full queue (`ring.cpp`, `port.cpp`): to be told apart with step 3's row for the
        systems below.
- [ ] 2. **The bottom crashes.** Page source, page heap, pools, arena, general heap, frame
      allocation, and `operator new` in an image and in a hosted program. One message:
      what was asked for, how many bytes. A test for each source, in a program of its own
      that must die with that message, on Linux, on Windows and in an image. From here on
      no caller can see the old answers. What is done and what comes next, in order:
      [Where step 2 stands](#where-step-2-stands).
- [ ] 3. **What coped with it goes,** from the top down, one batch for each row, with the
      bytes of `hello_web`, `hello_minimal` and the shop before and after:
  - [ ] `web-server`, `http`, `http2`, `http3`, web-host and the examples: 503s for want of
        a buffer or a frame, refused spawns, the sweeps that refuse each block;
  - [ ] `quic` and `tls-stream`: held turns, the reserve buffer, a datagram sent without a
        place, retries after a refused buffer;
  - [ ] the network stack and its clients (`netstack`, `net-config`, `dns`, `mdns`, `dhcp`,
        `ntp`), as far as memory is meant and not a full card;
  - [ ] the systems below (`uring`, `iocp`, `rio`, `ioring`, the drivers), the executor and
        `coro`: `make_detached` and spawns return nothing that can say no;
  - [ ] formats, storage, media and the rest: `bad_alloc` in a `Throws:` line, and a
        `catch` for it.
- [ ] 4. **Texts:** the contracts in `async-io`'s concepts, `### Errors` in each README,
      the guides, 0096's list, and the exception slots that an image keeps "for a
      `bad_alloc` before all".
- [ ] 5. **A check** that refuses a new `bad_alloc`, `nothrow` or
      `get_return_object_on_allocation_failure` outside the list, so that it doesn't come
      back.

## Where step 2 stands

2027-01-01, on a branch that is not merged. Each commit's message names its tests.

Done: `core`'s `out_of_memory(source, bytes)`, `allocators`, `pools`, `arena`, `coro`'s
frames, `gheap` with `gheap-linux`, `gheap-windows` and `malloc-shim`, `uri`, `web`,
`web-json`, the twins of `web-app` and `hello-web`. Written, without a user yet:
`new_or_crash.hpp`, `end_on_bad_alloc` in `coro` and `failure_note`.

Left, in this order:

1. Finish `new` in a hosted program. Neither new header was compiled after its last edit
   (the dependency check refused `<cxxabi.h>` and `<malloc.h>`), so first run the three
   tests of `core` and `coro` that the commit names and `allocators_new_or_crash_test`, on
   Windows too; then all of `coro`, `throw-trace` and `core`, and the mutation entry for
   `end_on_bad_alloc`; write entries for `async_frame.cpp` and `new_or_crash.hpp`. Measure
   what an exception that leaves a coroutine costs: it is thrown once more there. Include
   the header once in each `main`: `platforms/web-host/linux/src/main.cpp`,
   `examples/web-app/linux_sockets.cpp` and `linux_tap.cpp`,
   `benchmarks/suite/servers/vtr/main.cpp`, `examples/fridge/linux.cpp`, the other example
   servers. A paragraph in the allocators' guide.
2. Image programs that die with the message, one for each source: a demo in
   `platforms/uefi-common/demo/` built once for each (as `guides_panic_demo.cpp` is), on
   kvm-x86_64 and aarch64. Boot `gheap_qemu` too, whose demo has changed.
3. Delete the tests that assert survival, with their helpers and mutation entries, in all
   components but the six below: `simulation` (`faulty_allocator`, `faulty_provider`),
   `netstack` (`room_for_others` goes too), `net-config`, `dns` (`race.hpp` uses
   `frame_try_allocate`), `mdns`, `dhcp`, `dhcp6`, `web-client`, `usb`, `sd`, `block`,
   `kept`, `fat`, `exfat`, `drive`, `postgres`, `memcached`, `neighbors`, `executor`,
   the drivers. Found with `git grep -lE
   'faulty_allocator|refusing_pages|refuse_nth|refused_frames|faulty_provider|refuse_after|\.refusals'`.
   They are red until then. `web_client_cost`'s output is out of date since `tls-stream`'s
   last change (59,184 bytes, 68 blocks).
4. Example servers with a fixed pool, which a client could end: `quic/examples/hq.cpp`,
   `iocp_echo.cpp`, `netstack_example.cpp`.
5. After the two other batches are on main: merge it (conflicts in the page heap, where
   `out_of_memory` also belongs at a commit that Windows refuses), then `http`, `http2`,
   `http3`, `web-server`, `tls-stream`, `quic`. Their survival tests are red now, and
   `malloc_shim_programs` with them, which runs two of http's. In the same turn:
   - `end_on_bad_alloc(what)` in each `handler_failed` of the three, for a handler that is
     no coroutine, and `new_or_crash.hpp` in the web server's guide;
   - three rooms of a fixed size that a peer can fill, and which end the program now:
     `next_request_complete` (`server_response.hpp`), `drain_head` (`pipeline.hpp`), and
     the client's heads with web-client's `head_memory`;
   - last of all `arena_stats::refusals`, `test_memory`'s faults, `refuse_nth.hpp`,
     `refused_frames.hpp`, `refusing_pages.hpp`, `frame_try_allocate` and the refusals of
     `counting_frames`.
6. Texts: decisions 0113 (item 11), 0205, 0096 and 0251 as far as `core` goes; the limits
   in netstack's README (its receive queues), with an item for `crew_ring`, which has none
   that can be set; rows for the table: drivers' rings, `start_detached` and `spawn`,
   which are always true now, web-host's refusal counters, each `catch` for a `bad_alloc`.
7. The cost: `insn.py` for the benchmarks of `allocators`, `pools`, `arena`, `coro` and
   `gheap` against main, and the bytes of the three images. Before the change (text, data,
   bss): `hello_minimal` 354,003, 5,016, 516,336; `hello_web` 1,832,558, 23,400, 583,520;
   `shop_uefi` 2,101,783, 33,848, 761,923.
8. Not run so far: clang-tidy and the release step from `uri` on, the twins on linux-clang
   and linux-asan, `uri`, `web` and `web-json` on windows-clang, the users of `coro`, any
   image on QEMU, `ci.sh deps`.
