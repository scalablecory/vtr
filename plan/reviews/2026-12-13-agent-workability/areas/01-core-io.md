# libraries/core and libraries/io: agent-workability notes

Checkout: `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Read-only; nothing was
built or run. Paths below are relative to the checkout.

## Coverage

Read in full:
- buffer: README, `lease.hpp`, `shared.hpp`, `chain.hpp`.
- pools: README, `buffer_pool.hpp`, `object_pool.hpp`.
- coro: README, `frame.hpp`, `task.hpp`, `detached.hpp`, `when_all.hpp`.
- async-io: README, `concepts.hpp`, `cancel.hpp`, `error.hpp`, `completion.hpp`,
  `op_table.hpp`, `slot_awaiter.hpp`, `timer.hpp`, `stream_util.hpp`, `gather.hpp`,
  `testing/report.hpp`, `testing/failing.hpp`.
- executor: README, `executor.hpp`, `scope.hpp`, `event_loop.hpp`, `when_any.hpp`.
- simulation: README, `world.hpp`, `devices.hpp`, `tests/lifetime_test.cpp`.
- allocators: `allocator.hpp`, `provider.hpp`.
- core: `intrusive.hpp`, `panic.hpp`, `memory.hpp`, `endian.hpp`; time: `time.hpp`.
- every `CMakeLists.txt` in the slice (first 600 characters of each).

Read in part:
- allocators README (lines 1 to 150), `pool.hpp` (1 to 160, 255 to 455).
- async-io `testing/stream_contract.hpp` (1 to 230, 380 to 516); the first 14 lines of
  every other contract header.
- simulation `src/devices.cpp` (1 to 265, the streams), `tests/contracts_test.cpp` (1 to 170).
- executor `interrupt.hpp` (1 to 75); coro `tests/coro_test.cpp` (1 to 150).
- core README (1 to 60), `address.hpp` (1 to 40); time README (1 to 30), `timer_heap.hpp` (1 to 60).
- READMEs, first 24 to 30 lines: core-cache, sync, telemetry, random, fmath, linalg, wide.

Outline only (header comment and declaration list by `rg`): core-cache `core_cache.hpp`,
sync `sync.hpp` and `rings.hpp`, telemetry `counters.hpp`, random `entropy.hpp`,
`generator.hpp`, `hardware.hpp`, fmath `fmath.hpp`. Test-case names only:
`executor_test.cpp`, `buffer_test.cpp`, `pools_test.cpp`, `async_io_test.cpp`,
`family_test.cpp` (first 12), `contracts_test.cpp`.

Not opened: allocators `arena.hpp`, `heap.hpp`, `pages.hpp`, `single_instance.hpp`,
`std_adapter.hpp`, `allocators_test.cpp`; async-io `address.hpp`, `block.hpp`, the bodies
of the block, datagram, packet, segmentation and source contracts, `scripted_stream.hpp`;
simulation `world.cpp`, `memory.hpp`, `devices.cpp` after line 265; `linalg.hpp`,
`wide.hpp`, `tick_scale.hpp`, `printf.hpp`, `siphash.hpp` (except lines 55 to 68); sync,
core-cache, telemetry, random, fmath, linalg, wide and time tests; all benchmarks,
examples, CHANGELOGs. Findings about linalg, wide, fmath and the sync internals are
therefore README-level only.

## Summary

This is the best-documented part of the tree I would expect to find: the deep components
state their contracts where a caller looks. `io/concepts.hpp` opens with the five rules
every lease-taking operation follows; `op_table.hpp` gives the slot state machine;
`frame.hpp` gives the allocation order and the trailer encoding; `executor.hpp` and
`event_loop.hpp` state the destruction and idle rules. Test names are sentences about
behaviour. The files are small (largest header read in depth: 617 lines).

What costs an agent here is of a different kind:
- README claims that have drifted from the code (seven found in sixteen READMEs, a few
  more in header comments), mostly because the README is a second, hand-kept index.
- Names that collide or hide provenance: two `pool_stats`, two `address.hpp`, four
  unrelated "pool" families, `empty()` meaning two things on `lease` and `basic_slice`,
  and four components sharing plain `vtr` with no line saying so.
- Contracts stated in comments that the shared contract suites do not check (abandonment
  is checked only for the simulator and the bare op table).
- Two meanings of "spawned" in the executor, which `drain` silently depends on.
- Review and phase ids in comments and READMEs (73 hits in 31 files outside changelogs),
  several now stale.
- The sixteen READMEs use at least six different section sets.

## Findings

### 1. README statements drift from the code (high)

The README repeats what headers say, by hand, and the copies diverge. Verified cases are
in the table under "Wrong or stale comments and docs"; the ones that mislead navigation:

- `libraries/core/core/README.md:34` lists `load_be16/32/64`, `store_be*`. There is no
  `load_be64` or `store_be64` in `core/include/vtr/core/endian.hpp` (`rg -n be64
  libraries/core/core` returns nothing). An agent writes the call from the README and
  gets a compile error, or concludes it must add a local helper.
- `libraries/io/async-io/README.md:23` says the segmentation contract is passed by "the
  simulator's offload port". `libraries/io/simulation` has no such thing (`rg -i
  "offload|segmenting" libraries/io/simulation` is empty; `packet_port::capabilities()`
  returns `{}` at `devices.hpp:287`). It is `offload_port` in
  `libraries/net/netstack/tests/sim_network.hpp`.
- `libraries/io/async-io/README.md:53` lists the contract suites as "(stream, datagram,
  packet, clock)"; the directory also holds block and segmentation suites, described
  elsewhere in the same README. `timer.hpp` (`timer_service`, `pause_until`,
  `backoff_until`), `block.hpp`, `testing/failing.hpp` and `testing/report.hpp` have no
  entry under "Public API", though "Known hazards" spends 13 lines on `pause_until`.
- `libraries/core/telemetry/README.md` heads the format section "Text format (version 1,
  stable)"; `counters.hpp:5,23` say version 2 and `format_version = 2`.
- `libraries/io/simulation/README.md:89-91` puts the seed/trace determinism test in
  `contracts_test.cpp`; it is `lifetime_test.cpp:150` (the same README's line 41 is right).

Spread: 7 README errors found in the 16 READMEs, without reading 9 of them past line 30.
Recommendation: make the README carry only what the headers cannot (purpose, the file
map, hazards, verification, numbers) and point to the header for API lists; have the
release check (`ci.sh release`) verify that every backticked `name(` or `file.hpp` in a
README resolves with `rg` in that component.

### 2. `drain` waits only for `executor::spawn` tasks; scope children and `run`'s task are not counted (high)

`exec::drain` (`event_loop.hpp:86-94`) runs until `ex.stats().live_tasks == 0` and is
documented as "until no spawned task is left". `live_tasks` is incremented only in
`executor::spawn` (`executor.hpp:304-307`). `task_scope::spawn` (`scope.hpp:25-31`) and
`run` (`event_loop.hpp:72-80`) call `start_detached` with their own hooks, so their tasks
are invisible to `drain`. The executor README hazard ("Request the stop they observe,
then `exec::drain`") reads as covering all of them. An agent that moves a server's
children from `ex.spawn` to a scope keeps the `drain` call and gets a teardown that
returns early; the only backstop is `~task_scope`'s `VTR_ASSERT(live_ == 0)`.
Verified by reading; I did not check how compositions tear down.
Recommendation: say it in `drain`'s comment and `task_scope`'s ("join the scope; drain
does not see its children"), or count scope children in `live_tasks`.

### 3. The shared contract suites do not check the rule the concept comment leads with (high)

`io/concepts.hpp:10-11` states "Destroying a suspended awaiter abandons the operation:
the backend cancels it and keeps the buffer until terminal completion", and line 12-13
"a read canceled after receiving bytes reports them". Neither has a case in
`stream_contract.hpp` (16 cases, `stream_case_names` at line 459), nor in the datagram or
packet suites (`rg -i "abandon|destroy" libraries/io/async-io/include/vtr/io/testing`
matches only `scripted_stream.hpp`). Abandonment is tested for the bare table
(`async_io_test.cpp:65,189`) and for the simulator (`simulation/tests/lifetime_test.cpp:59`).
An agent adding a backend that does not use `slot_awaiter` passes "the contract" without
implementing the lifetime rule CLAUDE.md calls easy to break. Whether uring and virtio
test it in their own files I did not check.
Recommendation: add `abandoned_read` (fixture gains an optional `available()` like the
block suite's optional `lose_unflushed()`), or list in the concept comment which rules
the suite covers and which each backend must test itself.

### 4. Names that collide or mean two things (medium)

- `pool_stats` twice with different fields: `vtr::pool_stats`
  (`pools/buffer_pool.hpp:17`) and `vtr::alloc::pool_stats` (`allocators/pool.hpp:133`).
- "pool" is four families in three components: `pools` (`buffer_pool`, `object_pool`),
  `allocators/pool.hpp` (`bucket_pool`, `default_pool`), `allocators/single_instance.hpp`
  (`single_instance_pool`), `coro/frame.hpp` (`fixed_frame_pool`, `frame_pool_set`), plus
  `core-cache`. A task that says "the pool" needs a lookup; `pools/README.md` and
  `allocators/README.md` do not point at each other (core's README does, line 60).
- `empty()`: `lease::empty()` is "no storage" (`lease.hpp:63`), `basic_slice::empty()` is
  "size 0" (`shared.hpp:82`). A lease with storage and no data is not empty; a slice is.
  `chain::consume` relies on the slice meaning (`chain.hpp:48`), so `chain<lease, N>`
  would misbehave silently. Neither is commented.
- `address.hpp` twice: `vtr/core/address.hpp` (`vtr::address<Tag>`, physical/bus/DMA) and
  `vtr/io/address.hpp` (IP and MAC addresses, `endpoint`).
- `time`: `libraries/core/time` (`vtr::time`) and the area `libraries/time/`. The README
  says so (line 5); the collision remains for globs.
- `executor::yield()` and `executor::schedule()` are the same function
  (`executor.hpp:148-149`); `schedule()` has no comment and no caller
  (`rg "\.schedule\(\)" -g '*.{hpp,cpp}'` returns nothing; `.yield()` has 15).
- `sim::datagram_socket` the class and `io::datagram_socket` the concept; `sim::stream`.
  Intended, but `using namespace vtr;` in tests makes `io::`/`sim::` the only cue.

Recommendation: rename `vtr::pool_stats` to `buffer_pool_stats`; add `has_storage()` on
lease or comment both `empty()`; delete `schedule()`; add a "Not this: see X" line to the
pools, allocators and coro READMEs.

### 5. Where a name comes from: plain `vtr` and area inversion (medium)

Repo-wide, only four components open plain `namespace vtr {`: buffer (3 headers), core
(6), coro (4), pools (2) (`rg -l "^namespace vtr \{" -g '*.hpp' libraries hal platforms`).
Between them they put about 45 names there (`lease`, `task`, `buffer_pool`, `chain`,
`panic`, `intrusive_list`, `address`, `load_be16`, `fixed_frame_pool`, `when_all`, ...),
and core and coro share `vtr::detail`. Meanwhile `when_any` is `vtr::exec::when_any` and
`when_all` is `vtr::when_all`; the frame pools are allocators of the family but not in
`vtr::alloc`. Only four READMEs in the slice carry a `Names:` line (`rg -c "^Names:"`:
time, async-io, executor, simulation); allocators (`vtr::alloc`), buffer, coro and pools
do not, so the README never says that `vtr::lease` is buffer's.

Directory area does not imply layer: `libraries/core/sync` depends on
`libraries/io/executor` (`core/sync/CMakeLists.txt`: `DEPS executor`), and
`core/core-cache` on sync, so two "core" components sit above async-io and the executor.
`exec::when_any` needs only coro and `io::cancel_source` (`when_any.hpp:7-9`), nothing of
the executor.
Recommendation: a `Names:` line in every README (the release check can require it), and
one table in `libraries/README.md` of the plain-`vtr` names by component. Moving sync and
core-cache to `io/` is the owner's call.

### 6. Review, phase and milestone ids in comments; several are now stale (medium)

73 hits in 31 files outside CHANGELOGs, READMEs included (regex over `P13B-C1`, `M3N-4`,
`review CA-3`, `phase N`, `M1b`, `M1` to `M5`; counted with `rg -o`; a few `M1` hits name
the composition, not history). Top: `fmath.hpp` 11, `fmath_test.cpp`
8, `stream_contract.hpp` 6, `async-io/README.md` 4. Examples: `stream_util.hpp:83`
"(as write_all does; M3 review M3N-4)", `concepts.hpp:69` "(M1b: TCP send without the
ring copy)", `pool.hpp:54,276,318` "review CA-3/CA-4", `allocator.hpp:48` "review CA-10",
`async-io/README.md:112-116` (P13B-C1, P13B-C2, with dates). In each case the sentence
already states the reason; the id adds a lookup into `plan/reviews/` that returns history.
Ids naming future work rot: see the stale table (phase 7, phase 9, "IPv6 later", the
`coro-alloc` branch).
Recommendation: a lint that rejects `review [A-Z0-9]+-\d+`, `P\d+\w*-\w+`, `phase \d+`
and `M\d[a-z]?\b` in `.hpp/.cpp` comments (decision numbers stay: they are stable
documents); ids belong in commit messages and CHANGELOGs.

### 7. Things that must change together, with only a count to guard them (medium)

- Contract case tables: each suite has a name array and a second array of
  `{name, function}` (`stream_contract.hpp:459-492`; the same in datagram, packet, block,
  segmentation and the two source suites), tied by `static_assert` on the count only. A
  third copy lives in every backend's test file, one `TEST_CASE` per case with its own
  sentence (`simulation/tests/contracts_test.cpp:210-248`). Adding a case means editing
  the suite twice and every backend's test (sim, uring, netstack, tls-stream, ...);
  a backend that is not edited silently does not run the new case unless it also calls
  `run_stream_contract`. Recommendation: one table, and a helper that fails when a
  backend's test file names fewer cases than the suite has.
- `VTR_ALLOC_MAX_CPUS` / `VTR_ALLOC_CPU_CHUNK_BYTES` must match in every translation
  unit; this one is done well (inline namespace plus a link symbol, `pool.hpp:53-72`).
- Telemetry text format: `counters.hpp:5-7` names its readers (`tools/soak/summary.py`,
  `/stats`), which is the right way to record a mirror.
- `sim::encode`/`decode` (`devices.hpp:61-63`) define the slot result convention
  "negative is `-(io::error)`"; `op_slot::result` says only "backend-defined"
  (`op_table.hpp:48`). Each backend reinvents it (suspected for uring; not checked).
- `gather::scratch_size` assumes `struct iovec` is two words (`gather.hpp:32-34`): a
  portable header sized for one backend's type, stated in a comment only.

### 8. Dead or leftover code (low)

- `sim::op_payload::kind` (`devices.hpp:24`): never read or written (`rg kind
  libraries/io/simulation/src/devices.cpp` is empty).
- `stream_cases::fill` (`stream_contract.hpp:23-27`): never called; the same byte pattern
  is then written out six times (lines 26, 74, 92, 116, 147, 203).
- `executor::schedule()` (finding 4).
- `write_all_gather` has `(void)a;` twice (`stream_util.hpp:97,113`), the second in a
  branch that then never uses `a` either: the range-by-range path does not pass the
  caller's allocator on, though the header comment (lines 3-5) says frames of "the
  helpers it calls" come from `a`. True there only because it calls `s.write` directly.
- `lifetime_test.cpp:117` "pool exhaustion surfaces as no buffer" builds a stream pair it
  never uses and tests only `buffer_pool`.

### 9. Public headers exposing internals (low)

`datagram_network::impl()` and `ethernet_segment::impl()` return `detail::` pointers
publicly (`devices.hpp:179,269`); `executor::mutable_stats()` (`executor.hpp:318`) exists
for `event_loop`; `bucket_pool::push/pop/mutable_stats` are public for `default_pool`
(used at `pool.hpp:330,334,453`). None is marked "internal: for X". An agent cannot tell API from
plumbing. Recommendation: a one-line `// For event_loop only.` convention, or friends.

### 10. `pool.hpp` interleaves three build shapes (low)

`allocators/pool.hpp` (617 lines) switches on `__STDC_HOSTED__` and
`VTR_ALLOC_MAX_CPUS` at lines 70, 74, 295, 316, 347, 406, 412, 434, 548, with hosted
thread-local state and freestanding per-CPU state defining the same function names
(`this_state`, `current_state`). The top comment explains it well, but an edit to the
freestanding path is only compiled by the QEMU presets. Recommendation: split the
per-environment state into `pool_state_hosted.hpp` / `pool_state_freestanding.hpp`.

## Wrong or stale comments and docs

All verified against the code unless marked.

| Where | Says | Code does |
|---|---|---|
| `libraries/core/core/README.md:34` | `load_be16/32/64`, `store_be*` | No `load_be64`/`store_be64`; big-endian is 16 and 32 only, little-endian has 64 |
| `libraries/core/core/include/vtr/core/endian.hpp:1` | "Network byte order loads and stores" | Half the file is little-endian |
| `libraries/io/async-io/README.md:23` | segmentation contract passed by "the simulator's offload port" | Not in `simulation`; it is netstack's test `offload_port` (`netstack/tests/sim_network.hpp`) |
| `libraries/io/async-io/README.md:53` | contract suites "(stream, datagram, packet, clock)" | Also block, segmentation, socket source, stream source |
| `libraries/io/async-io/README.md:91` | "Cross-core cancellation or completion (phase 7)" | Phase 7 is done; still unsupported, the pointer is dead |
| `libraries/io/async-io/include/vtr/io/concepts.hpp:102-103` | endpoints are "IPv4 today, IPv6 later" | `ipv6_endpoint` exists (`address.hpp:135`) |
| `libraries/core/telemetry/README.md` section heading | "Text format (version 1, stable)" | `format_version = 2` (`counters.hpp:23`) |
| `libraries/io/simulation/README.md:89-91` | seed/trace determinism is in `contracts_test.cpp` | `lifetime_test.cpp:150` |
| `libraries/io/simulation/README.md:68` | "A `segment` is a hub" | The class is `ethernet_segment` |
| `libraries/io/simulation/tests/contracts_test.cpp:63-64` | "as it will over phase 9's IPv6 sockets" | Phase 9 is closed |
| `libraries/core/pools/README.md:21,35` | "Per-core caches and remote frees are phase 7" | Delivered as `core-cache`; no pointer to it |
| `libraries/core/sync/include/vtr/sync/sync.hpp:4-5` | "phase 7 adds cross-core queues as separate types" | They exist: `sync/rings.hpp` |
| `libraries/core/allocators/README.md:3` | "The allocator family is unreleased (the `coro-alloc` branch)" | It is on main; no such branch (`git branch -a --list '*coro-alloc*'` is empty) |
| `libraries/core/coro/include/vtr/coro/frame.hpp:22-25` | trailer holds `&ops<A>` | The object is `detail::ops_for<A>` (line 76) |
| `libraries/core/buffer/include/vtr/buffer/shared.hpp:126` | `share` "Requires headroom() >= share_headroom<Counter>" | Asserts `>= sizeof(shared_control<Counter>)` (line 130), a weaker bound |
| `libraries/io/executor/include/vtr/exec/event_loop.hpp:86` | drain runs "until no spawned task is left" | Only `executor::spawn` tasks are counted (finding 2) |
| `libraries/io/async-io/CMakeLists.txt` vs `fuzz/address_fuzz.cpp` | target `address_text_fuzz` | File is `address_fuzz.cpp` (name mismatch, not an error) |

## Public-API comment coverage

Estimates from reading each header top to bottom; "sufficient" means a caller could use
the item without reading its body.

| Component | Items with a comment saying what they do | Of those, sufficient | Gaps |
|---|---|---|---|
| buffer | about 55% (file and class comments strong; `trim_front/back`, `set_region`, `storage`, `chain::push_back`, `segment`) | about 90% | `release_fn`'s arguments (the storage base, not the active region); the two `empty()`; that `share` overwrites the first bytes of headroom |
| pools | about 60% | about 90% | `pool_ptr` moved-from state; `object_pool::create` vs `acquire` choice |
| coro | `frame.hpp` about 95%; `task.hpp` about 40% of members | about 95% | `task`: await once, rvalue only, and what destroying a suspended task does are in the README (lines 72-74), not the header |
| async-io | `concepts.hpp`, `op_table.hpp`, `slot_awaiter.hpp`, `timer.hpp`, `gather.hpp` about 90% | about 95% | `cancel_registration` lifetime (must outlive nothing: asserted in `~cancel_source`, stated only there); `op_slot::result` encoding |
| executor | about 75% | about 90% | `schedule()`, `fire_timers`, `next_timer`, `deadline::expired`, `mutable_stats` |
| simulation | `world.hpp` about 70%, `devices.hpp` about 50% | about 85% | `datagram_socket::bind` with port 0; `io_backend` table size 1024 (unexplained); `impl()` accessors |
| allocators (`allocator.hpp`, `provider.hpp`, top of `pool.hpp`) | about 90% | about 95% | `is_pow2`/`align_up` live in `provider.hpp` though the whole family uses them |

## Inconsistencies between components

| Job | Variants with examples | Suggested standard |
|---|---|---|
| README sections | API list: "Public API" (buffer, async-io, executor), "API" (coro, simulation), unheaded bullets (pools, allocators), none (time, core). Ownership: "Ownership and lifetime" (8), "Ownership" (allocators, pools), "Ownership, cancellation, allocation" (core-cache, fmath, linalg, random, telemetry, wide). Numbers: "Benchmarks" (13), "Performance" (fmath, linalg, wide). "Files" in 6 of 16; async-io (22 headers) has none. "Not supported" before or after "Limits" | The executor README's set and order: Files, Public API, Ownership and lifetime, Cancellation, Locality and concurrency, Allocation, Limits and frames, Known hazards, Not supported, Verification, Benchmarks; checked by the release tool |
| Naming the namespace | `Names:` line in 4 of 16 READMEs | Every README |
| Exhaustion result | empty lease (`buffer_pool::try_acquire`), `nullptr` (`object_pool::create`, the allocator family, `op_table::allocate`), `false` (`timer_heap::insert`, `chain::push_back`, `gather::add_*`, `executor::arm`), `io::error::no_buffer_space` (operations), `std::expected<span, alloc_error>` (providers), panic (frame allocation) | Keep by layer, but write the table once (in `core/README.md` or `design/`) so a new component picks deliberately |
| Statistics | `X_stats` struct plus `stats()` (executor, op_table, buffer_pool, bucket_pool, heap, core-cache, hardware); nested `stats_t` (`sim::packet_port`); loose accessors (`fixed_frame_pool::in_use/high_water`, `frame_pool_set::allocations/fallbacks/largest`, `object_pool::live`). Counter types mix `std::size_t` and `std::uint64_t` within one struct (`executor_stats`) | `X_stats` + `stats() const`, `std::uint64_t` for counts that only grow, `std::size_t` for levels |
| Contract suite entry points | `run_X_case` + `run_X_contract` (stream, datagram, packet, block); `run_X_case` only (segmentation, socket source, stream source); other shapes for clock, provider, entropy (not read) | Both functions everywhere |
| Nested type suffix | `spawn_hook_t`, `hook_t`, `stats_t` vs `executor_stats`, `op_payload` | No `_t` |
| Type case | `wide::UInt<Bits>`, `Int<Bits>` vs snake_case everywhere else | Record why in wide's README, or rename |
| Example file names | `<name>_example.cpp` (11) vs `ticker.cpp`, `keys.cpp`, `confidence.cpp`, `fit_line.cpp`, `exact_sums.cpp` | Either; descriptive names are better if the README names them (they do) |
| Test fixtures | `struct env` in `executor_test.cpp:20`, `lifetime_test.cpp:15`, `sync_test.cpp:20`, each different; `*_fixture` for contract fixtures | Fine; do not share |

## Duplicated helpers

| Helper | Copies |
|---|---|
| Printing a failed contract `report` ("contract case '%s' failed") | 44 occurrences in 32 files repo-wide (some are the suites' own messages), e.g. `libraries/io/simulation/tests/contracts_test.cpp:23`, `hal/linux/uring/tests/uring_test.cpp` (4 copies in one file), `libraries/net/netstack/tests/netstack_test.cpp` (4). `rg -c "contract case" -g '*.{cpp,hpp}'`. Belongs in `vtr/io/testing/report.hpp` |
| Test byte pattern `(seed + i) * 2654435761u >> 24` | `stream_contract.hpp:26,74,92,116,147,203`; once each in `hal/linux/uring/tests/uring_test.cpp`, `storage/fat/tests/fat_test.cpp`, `storage/exfat/tests/exfat_test.cpp` |
| `load_le64` | `core/include/vtr/core/endian.hpp` and `random/include/vtr/random/siphash.hpp:62` (random depends on core and does not include it) |
| Big-endian readers and the Internet checksum | `async-io/include/vtr/io/testing/segmentation_contract.hpp:32-55` (`be16`, `be32`, `put16`, `put32`, `sum16`, `fold`) beside `core/endian.hpp`; local byte-order loaders also in 14 other files outside the slice (crypto `bytes.hpp`, nvme, tls `wire.hpp`, devicetree, http2 `frame.hpp`, usb, hatproto) |
| Stream read delivery | `simulation/src/devices.cpp:77-83` and `124-130` |
| Slot result to completion (`finish`), and `fail` | `devices.cpp:145-149`, `devices.hpp:237-241`; identical `fail` at `devices.hpp:136,225,242,312` |
| Free list threaded through blocks (`node{next}`, push, pop) | `pools/buffer_pool.hpp:88-107`, `coro/frame.hpp:234-243`, `pools/object_pool.hpp:94-98` |
| splitmix64 seeding | `sim/world.hpp:19-26`; outside the slice at least 9 copies under `libraries/time/*/tests` (`rg 0x9e3779b97f4a7c15`) though `random::seeded_source` and `sim::rng` exist |

## Good exemplars

- `libraries/io/async-io/include/vtr/io/concepts.hpp:1-15` and each concept's comment
  (`51-57`, `168-185`): the rules common to every operation, then per-operation meaning of
  status, the lease on error, and the failure codes, in the place a backend author and a
  caller both open.
- `libraries/io/async-io/include/vtr/io/op_table.hpp:1-16`: the slot's life as a state
  walk, including the retained path. `slot_awaiter.hpp:10-19`: the policy an
  implementer must supply, with what each function may and may not do.
- `libraries/core/coro/include/vtr/coro/frame.hpp:1-29`: resolution order, a table of the
  trailer encodings, and the reason for each; `static_assert` messages that say what to do
  (line 111).
- `libraries/io/async-io/include/vtr/io/testing/*_contract.hpp` headers: "Fixture
  requirements" as a signature list, with optional members marked
  (`block_contract.hpp:5-13`).
- `libraries/core/allocators/include/vtr/allocators/pool.hpp:53-72`: a must-match-across-
  translation-units rule turned into a link error, with the comment saying how it fails.
- Test names that are the behaviour: `executor_test.cpp:88` "join does not return while a
  child spawned after the wakeup lives", `pools_test.cpp:43`, `lifetime_test.cpp:59`. Also
  comments that give the reason for a test trick (`coro_test.cpp:54-55`, noinline against
  HALO).
- `libraries/core/core-cache/include/vtr/core-cache/core_cache.hpp:16-20`: the teardown
  order written as steps.

## Suggested rules or checks

1. **README claims are checked.** In the release check: every backticked identifier
   followed by `(`, every `*.hpp` path and every test name in a component README must be
   found by `rg` in the repository. Catches five of the seven README errors above.
2. **One README section set**, with `Files` and a `Names:` line required; the tool lists
   headers missing from `Files`.
3. **No plan or review ids in source comments** (lint regex in finding 6). Decision
   numbers are allowed. "Later", "today" and "phase N will" are flagged too.
4. **A contract rule has a contract case.** When a concept comment states a rule, the
   suite either has a case for it or the comment says who tests it. Review question for
   the `adversarial-review` skill: "which sentences of the concept comment does no shared
   case cover?"
5. **Mirrors are named at both ends.** A table, constant or format that another file must
   match carries a comment naming that file (as `counters.hpp` does), and where possible a
   `static_assert` on content, not count.
6. **Same word, same meaning.** Before adding a type, `tools/check.py list NAME`; a name
   already used elsewhere in `vtr::` or a sibling namespace needs a different one or a
   line saying why (`pool_stats`, `empty()`, `address.hpp`).
7. **Helpers used by more than one test live in `testing/`.** `new-library` skill: before
   writing a byte pattern, checksum, loader or report printer in a test, search for one.
8. **Internal-but-public members say so**: `// For X only.` on accessors that exist for a
   sibling header.
