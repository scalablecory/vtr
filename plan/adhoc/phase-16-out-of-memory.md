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
  - [ ] `web-server`, `http`, `http2`, `http3`, web-host and the examples: 503s for want
        of a buffer or a frame, refused spawns, the counters that stay 0 (`no_buffer`,
        `no_response_buffer`, `arena_refusals`, `frame_refusals`, `no_frame`,
        `table_refusals`, `refused_requests`), each `catch` of `out_of_space` in their
        `detail/` headers. `http` asks a fixed pool `can_lend()` first and then waits,
        writes without a front or sends no reply (`tight()`, `try_hold`, `busy_reply`). In
        `http3`, `wake(s)` in `run_ended` has no test without a refused head: needed?
  - [ ] `quic` and `tls-stream`: held turns, the reserve buffer, a datagram sent without a
        place, retries after a refused buffer. `quic`'s driver asks a datagram pool
        `can_lend()` first, so that one which doesn't grow is waited for; its tests of
        that are still there and go with it. `tls-stream`'s `lose_output` has no test now;
  - [ ] the network stack and its clients (`netstack`, `net-config`, `dns`, `mdns`,
        `dhcp`, `ntp`), as far as memory is meant and not a full card. In `netstack`,
        without a test now: what follows a refused chunk, connection buffer or frame (a
        place taken back, a cookie's ACK dropped, output that waits for a frame), and the
        guide's "out of memory" branches;
  - [ ] the systems below (`uring`, `iocp`, `rio`, `ioring`, the drivers), the executor
        and `coro`: `make_detached` and spawns return nothing that can say no; `uring`'s
        `buffer_ring` and its streams' `no_buffer_space`, whose tests are gone; the retry
        of `simulation`'s `exchange_stream`;
  - [ ] `usb`, `xhci`, `dwc2` and `lan95xx`: the retries after a refused frame and their
        counters (`no_memory`, `no_buffer`, `root_memory_period`), and what their headers
        and `usb`'s README say of refused frames;
  - [ ] storage: `block`'s `write` and `read`, which halve their buffer, and
        `simulated_disk`; `drive`'s `broken_off_` with `settle()`, and what waits in the
        cache alone in `exfat`'s `second_set` and `fat`'s rename: without a refused frame
        only a device that throws gets there, and no test does; `no_buffer_space` for an
        empty pool in `spi-nor`, and in `chip.hpp` of `i2c` and `spi`, with their guides;
  - [ ] `neighbors`: a stranger can announce services without end, and its list keeps them
        "while memory lasts". Its README says so beside `most`, which a program sets; no
        default limit (the owner: no limit that nobody configured). Then `refused()` in `service_group_impl.hpp` goes, with the tests and the fuzz target
        whose own memory refuses (`neighbors_book.cpp`, `neighbors_model.hpp`);
  - [ ] `postgres` (`detail/pool.hpp`, `detail/calls.hpp`, `batch.hpp`, `src/batch.cpp`),
        `memcached` and `passwords`' `keeper.hpp`: what follows a refused frame or block,
        without a test now;
  - [ ] the drivers: `no_buffers` and `no_memory` of `virtio`, `e1000` and `cadence` at a
        start; `raspberry-pi`'s `network_socket_impl.hpp`, which waits after a refused
        buffer or frame; `hyperv` (`guest_error::no_memory`, `kept_adapter`, `kept_lanes`,
        the bus's offers without memory for them, `netvsc`'s lanes without memory for
        theirs) and `hyperv-board` (`time_on_bus.hpp`, `power_button.hpp`);
  - [ ] formats, media and the rest: `bad_alloc` in a `Throws:` line, and a `catch` for
    it.
- [ ] 4. **Texts:** the contracts in `async-io`'s concepts, `### Errors` in each README,
      the guides, 0096's list, and the exception slots that an image keeps "for a
      `bad_alloc` before all".
- [ ] 5. **A check** that refuses a new `bad_alloc`, `nothrow` or
      `get_return_object_on_allocation_failure` outside the list, and a look whether what
      `try_acquire` gave is empty, so that it doesn't come back. `lent(pool)`, which stands
      in four fuzz targets, gets one home in step 3.

## Where step 2 stands

2027-01-01, on a branch that is not merged. Each commit's message names its tests.

Done: `core`'s `out_of_memory(source, bytes)`, `allocators`, `pools`, `arena`, `coro`'s
frames, `gheap` with `gheap-linux`, `gheap-windows` and `malloc-shim`, `uri`, `web`,
`web-json`, the twins of `web-app` and `hello-web`, `new` in a hosted program
(`new_or_crash.hpp`, which the servers' `main` files include, and `end_on_bad_alloc` in
`coro` and `failure_note`), and the three rooms of a fixed size that a peer could fill:
http's look at the next request, the drain of an abandoned response, and the heads that
come before an answer, in both clients and in `web-client`. Of the six servers' parts:
`http`, `http2` and `http3`, with `end_on_bad_alloc(what)` in each `handler_failed`,
`web-server`, `tls-stream` and `quic`. Of the other components' tests: `usb`, `xhci`,
`dwc2`, `lan95xx`, `block`, `kept`, `sd`, `drive`, `fat`, `exfat`, `spi-nor`, `i2c`,
`spi`, `executor`, `async-io`, `simulation`, `uring`,
`netstack` (whose UDP queue no longer looks for room for others), `dns`, `dns-linux`,
`dhcp`, `dhcp6`, `ntp`, `mdns` and their three guide programs, `net-config`,
`tls-connect`, `dns-over-tls`, `web-client`, `memcached`, `postgres`, `neighbors`,
`passwords`, `virtio`, `cadence`, `e1000`, `raspberry-pi`, `hyperv`, `hyperv-board`.

Left (the numbers are those of the brief's list, not an order):

2. Done on kvm-x86_64 for the page heap and a buffer pool (`out_of_pages_qemu`,
   `out_of_buffers_qemu`; `gheap_qemu` passes). Left: the same on aarch64, and the other
   sources (the general heap, an arena, `fixed_frames`, the cores' stacks), which have
   hosted tests, but for the stacks.
3. Done: every test that was red. For step 3: the branches for an empty pool in `dns`,
   `dhcp`, `dhcp6`, `ntp`, `mdns` and `net-config` (its frames that wait for a buffer
   between cores too; their counters `no_buffer`, `send_no_buffer` and
   `receive_no_buffer`, the guides' lines "this machine has no buffer free") and `dns`'
   refused frames in `race.hpp`, which have no test now.
5. With step 3, once no code asks: `arena_stats::refusals`, `test_memory`'s faults,
     `frame_try_allocate` (`http3`'s `server.hpp`, `quic`'s `together.hpp`, `dns`'
     `race.hpp`), the refusals of `counting_frames` (two of `executor`'s tests),
     `faulty_allocator` and `faulty_provider`, `xhci`'s tests of a host without pages, and
     the tests that refuse `operator new`: `json_memory_test`,
     `crypto_passphrase_memory_test`, `audio`, `audio-effect`, `dns-windows`' hosts file,
     `hello-web`'s pool registry. They pass today. (`refuse_nth.hpp`,
     `refused_frames.hpp`, `refusing_pages.hpp` and `REFUSES_NTH` are gone.)
6. Texts, with step 4: decisions 0096 (its list), 0100, 0102 and 0124, and the limits
   in netstack's README (its receive queues), with an item for `crew_ring`, which has none
   that can be set; rows for the table: drivers' rings, `start_detached` and `spawn`,
   which are always true now, web-host's refusal counters, each `catch` for a `bad_alloc`.
7. The cost in bytes on kvm-x86_64 against the merge base (`.text`, `.rodata`; `.data` and
   `.bss` are as they were): `hello_minimal` -240, +336; `hello_web` -3,920, +272;
   `shop_uefi` -14,080, +240.
8. Not run: `insn.py` for the other libraries, aarch64's images, the footprint tests.
9. More for step 3's table. Callers that still look at what `start_detached` or `spawn`
   returns: `storage-demo`'s `uefi.cpp`, `designware_freezer_pico2.cpp`, `dwc2_keys.cpp`,
   `hyperv-board` (`power_button.hpp`, `time_on_bus.hpp`, `testing/board.hpp`),
   `uring_udp.cpp`, `iocp_echo.cpp`, `ioring_copy.cpp`, `rio_echo.cpp`,
   `throw_trace_awaited.cpp`, `async-io`'s examples, `executor`'s `event_loop.hpp`,
   `sim_network.hpp`, `world.cpp`, `http3_test.cpp`, `net-config`'s `machine_impl.hpp`,
   `phy_task.cpp`, `quic_first.cpp`, `usb`'s `typed_alone.hpp`. `new (std::nothrow)` in
   `uring`'s `buffer_ring.cpp`. In `web-host`: `pools_unlisted`, `h3_service`'s
   `slot_refusals`, the refused slot in `https_server`, `refusals()` in `delivery.hpp` and
   `memory_gauges.hpp`. `net-config`'s `has_room` has a branch that no test reaches.
10. No test shows that the program ends when `smp.cpp` has no memory for the cores'
    stacks.
11. Suspected, not shown: `gheap_linux_idle_runs` waits 4 s for its idle thread, too short
    on a busy linux-tsan (12 of 12 pass alone, 24 of 24 fail with 24 at once; main was not
    tried).
