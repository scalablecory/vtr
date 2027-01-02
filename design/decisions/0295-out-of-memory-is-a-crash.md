# 0295: Out of memory is a crash

- Status: accepted (the owner, 2027-01-01)
- Date: 2027-01-01
- Phase: 16
- Governs: `libraries/core/allocators/`, `libraries/core/pools/`, `libraries/core/coro/`,
  `libraries/core/arena/`, `libraries/core/core/`, `libraries/core/gheap/`,
  `hal/linux/gheap-linux/`, `hal/linux/malloc-shim/`, `hal/windows/gheap-windows/`,
  `libraries/io/async-io/`, `libraries/net/netstack/`, `libraries/net/tcp/`,
  `libraries/io/executor/`, `libraries/net/http/`, `libraries/net/http2/`,
  `libraries/net/http3/`, `libraries/net/quic/`, `libraries/net/web-server/`,
  `libraries/net/postgres/`, `libraries/net/uri/`, `libraries/net/web/`,
  `libraries/net/web-json/`, `hal/linux/uring/`, `hal/windows/iocp/`, `hal/windows/rio/`,
  `libraries/platform/usb/`, `platforms/web-host/`, `examples/web-app/`, `libraries/security/tls-stream/`,
  `plan/rules-memory.md`

## Context

The owner, 2027-01-01, after a report that a quiet connection which finds no memory would
be answered with a 503 or closed:

> The system should crash when it runs out of memory. If you tell me that anything is
> handled any differently, by any sort of error handling beyond a log message attempt, then
> you are failing at your goal. Adjust whatever rules you need to ensure this is your
> understanding from this point on.

Before, 0124 item 3 answered it with a value: a refusal, a 503, `no_buffer_space`, a spawn
that says no. So each layer has a path for it, and each path has tests, mutation entries,
bytes in every image and faults of its own: fresh readers of the last batches found
several in exactly those paths.

## Alternatives

- A value for the one operation that met it (0124 item 3): replaced by the owner.
- An exception (`std::bad_alloc`, `out_of_space`): refused by the same words. Somebody
  could catch it and go on.
- A reserve that keeps a part of the program alive: error handling too.

## Decision

- **1. The program crashes.** Where memory can't be had, the code that hands it out panics,
  with one message that says what was asked for and how much. It tries to log that and
  nothing else: no value, no throw, no retry, no wait, no smaller way to go on, no answer
  to a peer, no clean-up first.
- **2. In one place for each source of memory,** the lowest: the page source and page heap,
  the pools, arenas and general heap over them, the coroutine frame's allocation, and
  `operator new`. What they return is always memory. *Claude's reading:* so says a fixed
  pool too when it has nothing to give, because pools are no limits (the owner,
  2026-12-15): who wants a bound configures connections, streams or sizes.
- **3. What coped with it goes:** the branches, the values and the codes that only they
  used, reserves, held turns, slower ways without a frame, sweeps that refuse each block,
  and the text that promises any of it. A `try_` form stays only where "no" means
  something else than memory.
- **4. What is not memory running out** stays as it is. *Claude's reading, all of it:* a
  limit that the program configured (the connection limit's 503, a body that is too
  large, a head that is too long); a full ring, card, socket or device queue; a full
  volume; a peer's window; a size from a peer or a file that is refused before anything
  is allocated for it. Giving back memory that a pool keeps unused, before a request for
  pages is found impossible, is part of handing out memory and no handling of a failure.
- **5. The log is an attempt.** It allocates nothing, waits for nothing, and the crash does
  not depend on it.

Replaces 0124 item 3 and the part of 0096 item 4.4 that makes exhausted memory a value;
amends 0113 (a refused page) and 0205 (`new` throws `std::bad_alloc`). 0124's other items
stand: resources grow, and only configured protocol limits bound work.

## Consequences

- Anybody who can make a server hold memory without a limit can end it. That is the
  owner's choice, and was before ("If nobody configures a limit, the expectation is the
  app will crash from OOMing"); a server on a network needs its limits configured, and
  each README says which.
- The code above the sources gets smaller and has fewer states. The saving is counted for
  each image when the work lands, not promised here.
- On Linux the system may end a program before an allocation fails (overcommit): also a
  crash, without our message.
- Until the work in `plan/adhoc/phase-16-out-of-memory.md` is done, older code still
  handles it, and its README says what the code does today.

## Evidence

Files outside tests that name the old ways, counted on main at 74610a365: `no_buffer_space`
197, `try_acquire` 201, `bad_alloc` 86. Not each is about memory: the plan's first step
sorts them.
