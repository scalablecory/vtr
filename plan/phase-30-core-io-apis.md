# Phase 30: APIs from their examples, core and I/O

The part of [phase 12m](phase-12m-apis-from-examples.md) for the core libraries, I/O and the
runtime. 12m says how an item runs and when a component has reached its goal; it holds here
unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batch 1, core (from phase 12m)

*3 done: [in full](done/phase-12m-apis-from-examples.md).*

- [ ] `coro` ([guide](../libraries/core/coro/USAGE.md)): a started task that its owner can
      give up. For: a program that has an event loop, whose answers come as callbacks.
      Target example: examples/coro_errors.cpp. The earlier target is what the guide's own
      programs do now: `coro_example.cpp`, `coro_memory.cpp` and this one.
      - `page.handle().resume();` breaks 1: the start of a task that stays in its variable
        is spelled with a raw handle.
      - Holds 2: a refused frame is thrown, whether the task's or the start's, and what a
        task throws goes to the one handler.
      - Holds 3: any allocator takes the place of `fixed_frames` with no other change.
      - Holds 4: a callback takes no allocation, and all frames may lie in memory of the
        program's own.
      - Holds 5: since `coro-gheap` (2026-12-24) a class that is no allocator is a compile
        error where it is named, so no example checks that itself.
  - [x] The memory of the frames is named once, in the class whose members the coroutines are, and... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] A started task that its owner can give up, without a new function (2026-12-26): (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] A `task` that empties its variable before it destroys the frame, on assignment
          and at its end, costs `hello_web` 1300 bytes of symbols on kvm-x86_64 (485 of
          them the assignment's) and 328 on qemu-aarch64 (288).
    - [ ] A callback's awaiter that is kept in a variable and awaited with an explicit
          `co_await std::move(named)` still compiles, and its coroutine can go on while it
          is being destroyed. Awaited by its name it does not compile.
    - [ ] The address sanitizer sees a freed frame until its memory is taken again. It
          does not see one whose address a new frame has got, nor a frame from another
          allocator than `default_pool`. Freed blocks held back for a while under it would
          show the first; the price is the tests that count blocks.
  - [x] A task that is destroyed while it waits for one made elsewhere takes that one with
        it: `co_await` takes the task by value (`coro_lifetime_test`).
    - [ ] A `task_awaiter`, `when_all`, `when_any` or `with_scope` that is kept outside of
          the frame that waits, and awaited there, still goes on when that frame is
          destroyed. The last three cannot be taken by value, since their tasks hold their
          address; `task_awaiter` could, but has to be an awaiter itself, as the I/O
          concepts ask. `detached.hpp` says so. No caller in the tree does it.
  - [ ] Awaiters that do not let go when the frame that waits is destroyed: the operation
        ends later and resumes a freed frame. None bites while a program lets its tasks
        run to their end; each does once a task is given up during that wait. Found by
        reading:
    - [x] usb, lan95xx and sd panic by name when a coroutine is destroyed during its transfer or request... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] `io::packet_device`'s contract lets a receive be abandoned, with the buffer
            kept until the device is done with it. `ecm_device` and `lan95xx::device`
            panic there, and their READMEs say so. Sized by reading on 2026-12-26, not
            built: the transfer, its halt clear and its cancel link move from the frame
            into the device, about 35 lines more and 70 touched in each driver, before
            tests. Each device grows by about 400 bytes, and each frame that receives
            shrinks by as much. A second receive at a time would be refused, as in the
            other drivers; now it is queued. A frame that the cancel no longer stops is
            best dropped: kept, its buffer could outlive its pool.
            Why it is not built (2026-12-26): no program would use it. netstack's receive
            loop and every demo end their receive with a cancel token, which both drivers
            obey, and a program that abandons one is told by name. It becomes worth its
            bytes with the first program that gives up a task that receives from one of
            these devices.
    - [ ] `tls-stream`: a read lends the state's receive buffer to the transport, and
          `~stream_state` asserts that no write runs, but not that no read does. It takes
          a state destroyed while a read waits.
    - [ ] The examples' own: `sim_bell` in `examples/multicore-http/sim.cpp` and
          `examples/multiqueue-http/sim.cpp`, and `later` in `throw_trace_awaited.cpp`,
          which a reader may copy.
  - [x] `co_await vtr::callback<int>([&](auto done) { ... })` waits for anything that calls
        back, takes a failure through `done.fail`, and drops a late or second call
        (decision 0252 item 14).
    - [ ] A wait through `callback` makes a frame larger than a hand-written awaiter does:
          `one_question` of `coro_cost` has 168 bytes against 112 (GCC, debug) and 80
          (Clang, optimized).
  - [x] `vtr::start(task, handler)` starts a task that nobody waits for, with the frame
        around it from memory that the program names, and one way to hear of a refusal
        (decision 0252 item 13).
  - [x] `vtr::fixed_frames<3, 512>`: frames in memory of a fixed size (decision 0252 item
        15).
  - [x] `const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));`: the
        results of the tasks, and `when_all(std::allocator_arg, frames, ...)` for memory of
        the program's own (decision 0252 items 5 and 7).
  - [x] `running.destroy()` works in a `when_all` as well: the children that have not ended
        are destroyed with it (decision 0252 item 23).
  - [x] `vtr::coro` alone is enough to link: the page source comes with `vtr::allocators`
        in a hosted build (decision 0113 item 5; `tests/consumer/`).
- [ ] `gheap` ([guide](../libraries/core/gheap/USAGE.md)): what it has from the system is
      one number, a heap over one's own memory is one line, and Windows has a ready heap
      (decision 0256 items 24 to 26). What is left is the memory that a few small blocks
      keep.
      Target example: examples/gheap_cache.cpp.

  Its whole text: [plan/adhoc/phase-12m-details.md](adhoc/phase-12m-details.md).
  - [ ] The game server's table in `gheap-linux`' README and guide (389 and 39 MiB resident)
        is from before its vectors reserved their room: take it again on a quiet machine.
  - [ ] `gheap::pages_in` belongs in `allocators`, beside `span_provider`, which joins
        nothing that comes back though its name does not say so; and a canary in its test
        kills the mutation that survives by a weak reason. (Self-review of 0256.)
- [ ] `gheap-windows` ([guide](../hal/windows/gheap-windows/USAGE.md)): the ready heap for
      a Windows process, new with decision 0256.
      Target example: examples/gheap_windows_burst.cpp.
      - "Large pages of 2 MiB" breaks 4: wanted large pages, where the account may have
        them; with `allocators-windows`' item.
      - Holds 1: the heap has a name and needs no setting up.
      - Holds 2: a refusal is a null pointer or `std::bad_alloc` when it is asked for, and
        `footprint()` is what the heap has in memory.
      - Holds 3: other `store_options` go in a type derived from `windows_heap_system`.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] Its benchmark beside `malloc` (`gheap_windows_bench`) waits for a quiet machine; the
        README has a first look on a machine at work.
- [x] core (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `crypto` (`bytes.hpp`), `hyperv` (`storvsc_message.cpp`), `netstack`
        (`steering.hpp`) and `devicetree` each have a `load_be64` of their own, which
        `core`'s can replace.
- [x] allocators (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `coro`'s `testing/counting_frames.hpp` and `simulation`'s `faulty_allocator` count
        and refuse as `testing::counting<>` does; one of them could serve all three.
- [x] buffer (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] No library, driver or application uses `share`, `chain` or `line_reader`
        (`git grep`, 2026-12-25; `io_vector` had no user either and is gone): only
        `lease.hpp` is included outside `buffer`. Use them where a body is sent to many, a
        head arrives in pieces or a peer sends lines, or remove them. hello-web's log page
        is no such place (decision 0256 item 34). Looked for again (2026-12-28) in
        `libraries/` and `hal/` without `http`, `http2`, `web`, `quic`, `tls*`, `netstack`
        and `async-io`: no place becomes simpler. What reads lines there gets one
        character at a time and keeps time between them (`serial-port`), checks a frame
        with a checksum (`nmea`, and `hatproto` over it), or has the whole text (`dns`'s
        `hosts` and `resolv.conf`, `topology-linux`, `log-linux`). No component there
        counts owners of a buffer, and none keeps a list of leases to read as one text.
        What is left are the components not looked at.
- [ ] `sync` ([guide](../libraries/core/sync/USAGE.md)): a task can await what another
      thread sends. Target example: examples/sync_levels.cpp: the sound thread's levels
      awaited by a task. For: a program of tasks on the executor, and with the rings for
      any two threads.
      - Holds 1: a thread that takes from a ring sleeps in one call, `levels.wait(bell)`.
      - Holds 2: a value that could not be sent is still the caller's, with `send` as with
        `try_send`.
      - "an awaitable cross-core channel is not provided" breaks 4: wanted a `channel`
        between two executors.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/rings_test.cpp`.
  - [x] A primitive may be destroyed after it woke a task and before that task runs (found by a reader... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] sync::mailbox<T, N>: (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] A task awaits room in another loop's box: `sender::send` blocks its thread, and
        with it that thread's whole loop, so between two executors the sending side has
        `try_send` alone. Room is made on the other core, so the sender's own machine
        would need a doorbell in the box (decision 0283, "Consequences").
  - [ ] A mailbox between two cores of an image, where there are no threads: `mailbox.hpp`
        is an `#error` there that names the rings.
  - [x] The mailbox's and the workers' numbers on a quiet machine (2026-12-28, sync_bench, load 0.99 to... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] `const auto turn = co_await site.take(stop);` gives its unit back by itself, and
        `mutex::lock(stop)` can be called off; a time limit goes around either (decision
        0252 item 16).
  - [x] `co_await m.lock();` without a name, which unlocks in the same statement, is a
        warning with GCC as with Clang, and so is a dropped `take` or `send` (item 19 of
        the decision; `sync_dropped_1` to `_3`).
  - [x] `channel::try_send` answers `sent`, `full` or `closed`, and leaves the value with
        the caller unless it was sent (item 20 of the decision).
- [ ] `log` ([guide](../libraries/core/log/USAGE.md)): set up in one line, nothing lost at
      the end, a value read by its name and type. Target example: examples/log_target.cpp
      (new): the greenhouse with a logger that writes its last lines itself, and a
      gardener who asks for `"degrees"` as a `double`.
      - `log::logger<log::config, log::sinks<console>> night(time::clock_ref(clock),`
        breaks 1: wanted `log::logger night(clock, console(screen{}));`.
      - `night.drain_some(64); // write what has been logged` breaks 3: wanted that the
        logger writes what is left when it ends.
      - `if (field.name == "degrees" && field.value.real < coldest_)` breaks 3: wanted
        `event.get<double>("degrees")`, an `optional`.
      - `events.template debug<heating, "{degrees} degrees">(degrees);` breaks 1: wanted a
        logger whose type does not name its sinks, and no `template`.
      - "Changing the level or categories at run time" breaks 2: wanted a level per
        category that can change, for those who choose it.
      - Holds 4: a console, a UART, a display, a recording and one's own sink are all here,
        and what a remote one needs (`send`) is.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] A logger with a sending sink cannot be flushed (found by a reader, 2026-12-24):
        `drain_some` does not compile with one ("no matching function"), and `log::drain`
        returns when it is stopped with events still in the rings. The program: a sink
        with `task<void> send(const log::record&, io::cancel_token)`, one `info`, then
        `drain_some(64)`. Wanted: `co_await log::flush(events, ex)`.
  - [ ] `config::core()` is trusted (found by a reader, 2026-12-24). A number not below
        `cores` indexes past `rings_` and crashes, unchecked: `my_number = 3` with `cores
        = 3`. Two threads with one number share a ring in silence and lose events: 20,000
        from each of two threads that both say 0. Check the range (one compare, in
        programs with `cores` above 1 only), and in a debug build remember which thread
        uses which ring. The guide's example checks the range itself.
  - [ ] Whether a `__float128` is a field depends on the compiler's options (found with the
        `__int128` fix, 2026-12-24). `std::floating_point<std::remove_cvref_t<T>> ||` in
        `field_arg` holds for it with `-std=gnu++23`, where `out.real` rounds it, and not
        with `-std=c++23`, where the call does not compile. Wanted: one answer. `json` has
        the same (Batch 3); a concept that names `float`, `double` and `long double` may
        serve both.
- [ ] `arena` ([guide](../libraries/core/arena/USAGE.md)): a list that grows in an arena,
      one way to say no, and late reads that a debug build shows. Decision 0251. The target
      examples are the guide's own: `arena_example.cpp`, `arena_large.cpp`,
      `arena_guests.cpp`.
  - [x] `alloc::arena_vector<T>`: a list that grows, in the order of its elements.
  - [x] `if (!x)` for all calls: `make_array` gives an `arena_array`.
  - [x] A Debug build overwrites what goes back.
  - [ ] `arena_memory`, the older name of `page_supply`, goes: convert `http`, `http2`,
        `http3`, `web`, `platforms/web-host`, `examples/` (`hello-web`, `web-app`,
        `https`, `reverse-proxy`, `multicore-http`, `hosted-http-client`),
        `tests/freestanding/` and `hal/bcm2835`'s test, then delete the alias from
        `arena.hpp`. First `libraries/net/http/tests/http_pipeline_client.cpp`, which
        people read (http3's examples, which people read too, name `page_supply`). It is
        the Linux lead's file.
  - [x] Where an arena's memory comes from is plain in the first program. (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] rewind takes a mark of another arena without a word (found by a reader, 2026-12-24): (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] An arena over a fixed pool fell back to the heap in silence when the pool was
        empty (found by a reader, 2026-12-24). The two are named apart: `then_heap` and
        `only`, with no default.
  - [ ] The guide says that clang-tidy warns falsely when an `arena_array` is returned as a
        `std::span`; and `arena_test.cpp` (994 lines) is split before it gets more cases.
- [ ] `pools` ([guide](../libraries/core/pools/USAGE.md)): bytes go into a buffer in one
      call, the pool says how many are out, and old bytes do not look new. Decision 0251.
      Target example: examples/pools_example.cpp, the guide's first.
      - "An object pool is slow with 100,000 objects alive." breaks 4: wanted one that is
        never slower than the general heap.
      - Holds 1: text goes in with `append(text)`, and `in_use()` says how many are out.
      - Holds 2: an empty lease or handle is the one answer for "none left".
      - Holds 3: a `buffer_pool&` is a pool that grows or one that does not.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `letter.append(text)`, for text and bytes (`vtr::lease`).
  - [x] `envelopes.in_use()`, as an object pool has `live()`.
  - [x] A Debug build overwrites what comes back.
  - [ ] `object_pool` is slower than the heap when objects go back in random order, and
        when a long queue of large ones goes back oldest first (2026-12-24, Ryzen 9 5950X,
        `-O2`, GCC 14, quiet, best of 9; Clang 20 alike). One object given back and
        another taken, in ns:

        | Alive | Goes back | 20 B: pool, `new`, `gheap` | 1500 B: pool, `new`, `gheap` |
        |---|---|---|---|
        | 1 | the same | 6.3, 10.1, 11.3 | 5.1, 26.0, 11.8 |
        | 1000 | the oldest | 9.7, 9.9, 8.8 | 9.4, 16.7, 7.0 |
        | 1000 | any | 18.9, 10.2, 9.7 | 16.6, 18.6, 18.1 |
        | 100,000 | the oldest | 9.1, 10.0, 6.6 | 25.1, 16.9, 17.0 |
        | 100,000 | any | 56.8, 28.6, 20.3 | 115.1, 91.5, 59.2 |

        `INTENT.md` names pools for things of one size that are reused constantly, so both
        count: a queue of packets is the second. A slot of 20 bytes takes 64.
        **Oldest first:** measured, the pool turns slower than `new` between 20,000 and
        30,000 objects of 1500 bytes, which is where they outgrow the 32 MiB of L3 that
        this machine's cores share; `new` stays at 18 ns, and both make the next object
        where the last one was.
        The probes are `op_fair.cpp` and `op_queue.cpp` in `research/object-pool-order/`,
        with the numbers in the `results-` files there. Every allocator must construct the
        same object: a first measurement zeroed the pool's and not the heap's.
    - [x] With 1000 alive the cost was the four list moves a pair (a full slab gets a free buffer, the... (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] With 100,000 alive about half of the time is address translation: in pages of 2
          MiB the pool takes 26 to 28 ns for 20 bytes, in those of 4 KiB 50 to 70, and
          `new` 28. The hosted page source (`hal/linux/allocators-hosted`) gives 4 KiB
          pages; `gheap` asks for huge ones itself. To settle there, not in `pools`: when
          a source that has given out many slabs may ask for huge pages.
    - [ ] The queue of 100,000 objects of 1500 bytes: 23 to 34 ns against 17 for `new`
          (2026-12-28, quiet). Neither guess holds: the pool misses the second
          cache 1.73 times a pair and `new` 1.63, and huge pages gain about 1 ns.
    - [x] The guide's table on a quiet machine, all columns on one day (2026-12-28).
  - [x] The times of arena_bench and pools_bench before and after decision 0251 (1a7571b73 against... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] `fixed_buffer_pool<0, N>` does not compile, and a pool made with a size of 0
        panics; the first use divided by zero (found by a reader, 2026-12-24).
  - [x] A buffer that is handed out starts with the free list's words, the address of another buffer... (done: plan/done/phase-12m-apis-from-examples.md)

### Batch 2, I/O and the runtime's corners (from phase 12m)

- [ ] `executor` ([guide](../libraries/io/executor/USAGE.md)): a program is its tasks, and
      starting, ending and limiting them takes a line each. Target example:
      examples/executor_shop.cpp. That of decision 0252 became the guide's own programs:
      `executor_launch.cpp`, `executor_limit.cpp`, `executor_beacon.cpp`,
      `executor_engines.cpp` and this one, over real sockets.

  Its whole text: [plan/adhoc/phase-12m-details.md](adhoc/phase-12m-details.md).
  - [x] exec::run(launch) on Linux and Windows, exec::run(machine, launch) on a ring, a port, a board's... (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] No image boots with `exec::run(machine, launch)`: `vtr_freestanding_probe` links
          it on the no-OS presets, and the demos under `platforms/` still use the old `run`.
    - [ ] The panic of a program that threw while spawned tasks run gives their number, not
          their names (see the item on `stalled` below).
  - [x] A limit around a task in one call: `io::within` takes a call that returns a `bool`,
        an optional or nothing (decision 0252 items 4 and 10).
  - [x] `exec::when_any(calls)` and `exec::first_answer(calls)` give the winner's result, and
        a task that was only stopped wins no `first_answer`; `exec::when_all(calls)` gives
        all results.
  - [x] `exec::with_scope` stops its tasks and waits for them, however it is left.
  - [x] exec::run over sim::world spun for ever when every task waited for something that cannot happen. (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] The message cannot name tasks that wait for each other (an event, a queue, a
          `when_all`): it counts those of `executor::spawn`. Naming them needs a list of
          live tasks in the executor, which a program that did not ask would pay for.
  - [x] exec::run, world::run and sim_network::run throw out_of_space when their starter's frame is refused. (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] hello-web's `sim/` (`hyperv_link.hpp`, `memory_test.cpp`, `twin_pages.cpp`)
          still ignores its answer (`uring`'s `udp_echo.cpp`, which did too, is removed).
  - [x] The stall threshold does not see what a task does before its first wait. Its
        comment, the README and the guide say so. Timing the first step would cost every
        spawn 17 instructions (Clang, +6 %; GCC 15, +2 %), threshold or not.
  - [x] A lone task that computes and yields held up timers. A yield now ends the pass once
        those that were ready have run: 324 ms became 9 ms, with 5 ms between the yields.
        A pass that resumes one task costs 1 % more under Clang and less under GCC.
    - [ ] With 64 and more such tasks the 1 ms sleep is as late as before (639 ms at 64,
          5.3 s at 1,000), since each ready task has its turn first. Letting a woken timer
          go before the queue would change the order every test's trace depends on.
  - [ ] The end of the old forms (decision 0252): one call for one thing. Each old form is
        converted and retired, or narrowed to a use that the new one has not, one by one:
        `exec::task_scope` (to `with_scope`, or kept for a scope that is a member),
        `vtr::start_detached` with a hook (to `vtr::start`), `exec::when_all` and
        `exec::when_any` with a source (to the calls), `semaphore::acquire` with `release`
        (to `take`). Who converts: the Linux lead the network libraries, the hosts, the
        platforms' demos and the applications; this lead `coro`, `executor`, `sync`,
        `storage`, `platform` and the drivers under `hal/`. `git grep` for the name lists
        the callers.
- [x] simulation (guide): (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] The loops over seeds of our own, 117 in 36 components on 2026-12-28, take
        `sim::search` when somebody next works on them. Not all of them should:

        | Loops | Where | What to do |
        |---|---|---|
        | 5 | one each of `net-config` and `tcp`, two of `quic`, one of `http3`: the item below | first: they break within 300 seeds |
        | 8 | `netstack` (2 to 20 seeds) | the patch has an outage that they miss, and that `tcp`'s own tests do not |
        | 27 | `ntp` (12), `quic` (4), `http3` (3), `linklocal` (3), `mdns` (2), `neighbors` (2), `http2` (1) | convert when somebody is there: those of them that were tried hold for 300 seeds |
        | 10 | `net-config` (7), `tcp` (2), `net-config-testing` (1) | the same, with a `sim::trial`; their machines are fixtures of their own |
        | 16 | the applications' twins, `hello-web` (6) and six others | keep the few seeds, a run is long; a `sim::trial` for the story |
        | 2 | `network-testing` | its searches end the program at a bad seed; `sim::search` need not |
        | 30 | `block`, `drive`, `exfat`, `fat`, `kept`, `flash`, `partition` | leave: they cut the power at every write, where a seed only makes the bytes, and with 1,000 seeds nothing was lost in them (two of `fat`'s were ended after 15 minutes, with no failure until then). What they could not ask, days on end on one card, `drive_bad_days_test` asks with a `sim::search` |
        | 19 | `gpsdo`, `clocksim` and four others, `sync`, `random`, `hyperv`, `hyperv-board` | leave: numbers in, numbers out, and no messages to tell of |

        Those of `mdns`, `neighbors` and `net-config` were to be done with the batch of
        2026-12-28, which did not come to them; its own new tests have searches.

        And 140 files make a `virtual_clock` by hand, 73 with a loop of their own that ends
        with their task: a `sim::test_bench` is both.
      - [ ] Five of our loops say more than is so. 19 of them, all over a lossy network,
        ran in a scratch copy with 300 seeds in place of their 2 to 16 (three of
        `net-config` with 60; 2026-12-27, g++-14); 14 held. What the five were:
        - [x] "machine: a cable that loses every tenth frame costs time and nothing else"... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] Beside it, by a reader of the repair: (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] After a power cut a home router gives an address at once and says SERVFAIL or REFUSED until its... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] A hundred lookups at once on a machine, or a thousand, are all answered. (done: plan/done/phase-12m-apis-from-examples.md)
          - [ ] One lost packet is lost for all who wait for a name, until it is asked
            again after 2 s: with a request each 100 ms, a limit of 1 s and a server that
            takes 20 to 100 ms, 504 to 543 lookups fail. When a second lookup waits for an
            open question, its repeat could leave after 0.5 s: the same packet from the
            same port, one of the three askings and not a fourth, the last wait longer by
            as much. By a sum none would fail then, and a lookup alone would pay nothing.
            It needs a way from the lookup that joins into the wait inside
            `resolver::ask`, and a server must not count as silent after 0.5 s.
          - [ ] A question could keep its port until its end, and none would move: all
            four faults that readers found in the hand-over between ports could not exist
            then. The price is a weaker bound under a flood, 4.65 s for a port's age in
            place of 2.0 with 12 ports, 9.6 in place of 3.3 with 4. If a fifth fault turns
            up there, take the moving out in place of a repair.
          - [ ] `neighbors` has a copy of `mdns`' `take_block` and `give_block`: 1,034
            bytes more in an image with both (`fridge_home_uefi`), half of what its
            search's limit was raised by; the rest is the NSEC records. One pair in
            `allocators` would give them back. Then the limits in
            `examples/fridge/CMakeLists.txt` go down by as much.
        - [ ] A router without a line that gives an address of its own for every name:
          nothing in the answer tells it from a right one, and a machine remembers it for
          as long as it says. Is there a router that does so, and with what TTL? Not
          looked for yet.
        - [ ] What is left of these: "nobody answers there" in 1 to 3 starts of 1000 at 10
          %. `dns::connector`'s `attempt_timeout` of 5 s is three SYNs for an address.
        - [x] web::client's within begins with the call, also on a machine whose first address may take 40 s... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] "tcp: paced transfers under loss and reordering complete, both ways, every seed"... (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] "quic lossy link" (`connection_test.cpp`, 12 seeds) and "quic tls: lossy
          links" (`tls_test.cpp`, 6) say more than is so at 10 % loss: in seed 101 the
          client's first four packets, at 0, 1, 3 and 7 s, all fail, and the handshake
          ends at the library's 10 s. No fault: 3 of 10,000 at 10 % loss, none at 5 %.
          Beside it a small fault of the endpoint, QBL-01: a damaged first packet keeps a
          slot for 10 s and shuts its client out. Both wait as a patch for the Linux lead
          (`plan/reviews/2026-12-27-quic-bad-link.patch`, the text beside it).
        - [ ] "http3 server: answers_acknowledged..." (`http3_streams_test.cpp`, 16 seeds)
          says more than is so at 30 % loss: nine probes in a row found no way there and
          back, each after twice the time, and the tenth was due after the idle timeout
          of 30 s (seed 95; 72 and 175 are the same, and end). No fault: it is RFC 9002
          6.2.1's rule, the client had everything, and none of 3000 runs at 10 % took
          over 1.7 s. A polite stop is bounded: with the network dead after the last
          answer, `serve` returned after 5.1 to 7.0 s. The patch gives the test 100 seeds
          at 10 %.
        - [x] Three more of our own, in scratch programs with 300 seeds each. (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] The name servers of the simulated office (net-config-testing) have a script and a delay each... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] A search has no limit in real time: a run that computes for ever ends with the
        test runner's limit, and its seed is not named. 60 s for a run was considered; it
        would be the one answer that depends on the machine.
      - [ ] Several threads for a search: 200,000 evenings take 0.7 to 0.9 s on one thread
        and 0.25 s on eight. A rule that adds to a variable of its test would have to
        promise that it does not. Nobody asks for it yet.
      - [ ] A fuzz input as the dice of a run, each byte a draw, so that coverage guides
        it. It changes what `sim::rng` draws, on which every test's trace depends.
      - [ ] Code that takes a `buffer_pool&` goes past `sim::buffers`, whose `try_acquire`
        it does not call. A pool whose free buffers a test can take away would do for it.
      - [ ] `if (!paper) { // no memory now, perhaps in a second` breaks 2: wanted a
        `receive_from` that answers `no_buffer_space` for an empty lease. Today it waits,
        and the next datagram comes truncated to nothing, a success of size 0; the
        guide's own shop baked a pizza for one. The `datagram_socket` concept does not
        say what an empty lease does, so the cure is async-io's, for every backend.
- [ ] `async-io` ([guide](../libraries/io/async-io/USAGE.md)): a protocol reads a line and
      writes text over any `byte_stream` in one call each. Target example:
      examples/async_io_target.cpp (new): the greeting with `read_line` and `write_text`,
      no cast, no buffer taken by hand and no code mapped to an outcome.
      - `text = {reinterpret_cast<const char*>(got.bytes().data()), got.size()};` breaks 1:
        wanted `got.text()`.
      - `while (!text.contains('\n')) {` breaks 4: wanted
        `co_await io::read_line(stream, buffers, longest_name, stop)`; `io::reader` reads
        lines over the `stream` prototype, which a `byte_stream` becomes only through
        `byte_stream_as_stream` and a buffer source.
      - `answer.append("hello, ");` breaks 1: wanted
        `co_await io::write_text(stream, buffers, "hello, ", name, "\n")`.
      - `co_return ended_by(read.status.error());` breaks 2: wanted a read and a write
        result whose type holds only its values (`canceled`, `no_buffer_space`, and
        `write_all`'s `io_failure`).
      - `co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});`
        breaks 1: wanted `co_await io::accept_each(listener, loop, welcome)`, the accept
        loop's back-off without `accept_loop`'s policy of five members.
      - `vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});`
        breaks 1: wanted `io::ipv4_address::loopback()`, as IPv6 has.
      - The empty lease of a `receive_from` (`simulation`'s item above) is this
        component's to say, for every backend.
      - Holds 3: the same `greet` runs over io_uring and a scripted stream, unchanged.
      - Holds 5: no example reaches into `detail/` or works around a defect.
- [ ] `throw-trace` ([guide](../libraries/core/throw-trace/USAGE.md)): one call prints
      where an exception was thrown. Target example: examples/throw_trace_target.cpp
      (new): the bakery's order with `vtr::throw_trace::print(e);` and no header of its
      own, each line with file and line number where the program has its debug
      information. The API is decision 0257's.
      - "A hosted program that opts in and links libstdc++ statically" breaks 4: wanted a
        capture for it, `vtr::throw-trace-capture-static` (0257 item 9; tried in 12
        combinations of compiler, linker and static form, not built).
      - Holds 1: one call prints, and one line of CMake gives it the names and lines.
      - Holds 2: asking gives the trace or nothing, and a forgotten capture does not link.
      - Holds 3: the same calls work in an image, on Linux and on Windows, and for tasks.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `print(e)` and `print(e, line)` write the exception, its trace with files, lines
        and inlined functions, its causes and its tasks, on Linux, on Windows and in an
        image (`throw_trace_print_test`, `throw_print_detached_qemu`).
  - [x] `print` and `find` take a `std::exception_ptr`, so any exception in `catch (...)`.
  - [x] Every throw has a trace however many are held: the hosted table grows
        (`throw_trace_test`, `throw_trace_linux_test`).
  - [x] A function that begins with an inlined call is classed by its own file, not by the inlined... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] A throw waits for no other thread on Linux: the table of traces has no lock, so a
        child of `fork()` that throws, and a signal handler that calls `find`, get on
        whatever other threads were doing (`throw_trace_linux_test`).
  - [x] An exception that leaves a detached task, a `noexcept` function or a thread is
        printed with its trace before the program ends, where the program calls
        `print_uncaught()` (`throw_trace_print_test`, `throw_print_terminate_qemu`).
  - [x] `vtr_trace_names` says when it configures that an LLVM tool is missing, with the
        package's name, and that a link with `-s` leaves nothing to write.
  - [ ] A 32-bit image prints addresses alone: it has no table of names and lines, which
        `tools/image-builder/elf2efi.py` writes for UEFI images only. `symbolize.py` names
        them afterwards.
  - [x] A coroutine without parameters is `bill()` in GCC's builds as in Clang's: GCC's
        clone takes the frame's pointer, and `trace_names.py` names the coroutine itself.

- [x] unwind (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] A guide's example prints a trace from an interrupt. The HALs have no plain call
        for "interrupt me in 100 ms": the timer belongs to the idle source, and a program
        writes to its registers, as `tests/freestanding/interrupt_hook.cpp` does.
- [x] cxxabi (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] An exception of another runtime that its handler rethrows, and that a handler
        inside the same one catches, is never deleted (`end_catch` in
        `libraries/core/cxxabi/src/runtime.cpp`): the inner handler's end takes it off the
        list as one in flight. No image has a second runtime. Count a foreign one's
        handlers in its record, as a native one's are.
- [x] charconv (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `std::format("{}", cc::fixed(x, 2))` needs `.view()`: a formatter in a header of its
        own, for hosted programs, where decisions 0005 and 0038 allow `<format>`.
  - [ ] GCC 14 says nothing of a pointer kept from a text that is gone
        (`const char* s = cc::fixed(x, 2).c_str();`); Clang does. GCC has no attribute for
        it: look again with the next one.
  - [ ] `theme`'s `finding.hpp` and theme-studio's `link.cpp` and `paste.cpp` may take
        `digits`, `hex` and `fixed` in place of an array and a length; none has to.
  - [ ] The Linux lead's callers may take the one-number texts (decision 0253 item 3) in
        place of an array, a length and a `string_view`; none has to: `log`
        (`log/text.hpp`, `detail/text_impl.hpp`), `json` (`detail/writer_impl.hpp`),
        `color` (`hex.hpp`), `http` (`detail/request_head.hpp`,
        `detail/server_response.hpp`, `handler.hpp`), `http2` (`detail/server_answer.hpp`),
        `mdns` (`detail/responder_impl.hpp`, twice) and `web` (`fetch.hpp`,
        `src/time_page.cpp`). Compare the image's size with each: a text object has a
        length and a zero that a bare array has not.
- [x] parse (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] The first parser of a program costs 2,246 bytes with Clang and 2,570 with GCC, not
        the 1,120 to 1,500 that the record wanted; each further one 1,119 and 470.
- [x] wide (guide) and wide-text (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `std::format("{}", wide::text(x))` needs `.view()`, as `charconv`'s texts do.
- [x] fmath (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] Student's t distribution, for the average of a few measurements and for the range
        of a fit's answer.
  - [ ] `fmath.hpp` split by topic, before anything else is added to it.
  - [ ] Nobody has timed the functions for `float` on a chip without `double`; phase 15's
        boards can.
- [x] linalg (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] How wrong one new answer of a fit can be (`typical_miss()` does not say it): it
        needs Student's t distribution, which `fmath` does not have.
  - [ ] A line's fit is 1,802 bytes of code with Clang and 2,023 with GCC (x86-64, `-Os`),
        where decision 0253 hoped for about 900.
