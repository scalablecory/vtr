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
      allocation, and `operator new` in an image and in a hosted program. One message: what
      was asked for, how many bytes. A test for each source, in a program of its own that
      must die with that message, on Linux, on Windows and in an image. From here on no
      caller can see the old answers.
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
