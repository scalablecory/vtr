# core

Status: preview (0.4.0). Decisions 0039, 0096, 0256.

Names: target `vtr::core`, include `<vtr/core/...>`, namespace `vtr`.

The few facilities every other library needs, and nothing else: how vtr reports a
failure, bytes in a given order, intrusive lists, addresses that are not pointers.
Header-only and freestanding; nothing allocates but a throw, in the C++ runtime.
[USAGE.md](USAGE.md) shows it in use.

- `VTR_ASSERT` and `vtr::panic` for broken invariants, and `vtr::out_of_memory` for who
  has no memory to give.
- One root exception, `vtr::failure`, with eight kinds, a code for each failure and a
  library's own codes beside it; `vtr::raise` throws them.
- An intrusive list, with a hook that leaves it by itself, and a first-in, first-out queue
  that can say whether an object is in it.
- Big- and little-endian loads and stores on unaligned bytes, usable at compile time, at a
  place that is checked or through a pointer that is not, and numbers of arrays of bytes
  with the length checked by the compiler.
- Physical, bus and DMA addresses as types that do not convert into one another.
- A printf subset for consoles without a C library, and a test for overlapping memory.
- The CRC-32 of zlib, gzip and GPT, against accidents and not against people.
- `return vtr::end_of_output(0);` as the last line of a program that prints: output that a
  full disk did not take is a failure with a reason. Hosted only.

API: `vtr/core/output.hpp`, `vtr/core/failure.hpp`, `vtr/core/panic.hpp`,
`vtr/core/endian.hpp`, `vtr/core/intrusive.hpp`, `vtr/core/address.hpp`,
`vtr/core/printf.hpp`, `vtr/core/memory.hpp`, `vtr/core/bytes.hpp`, `vtr/core/crc32.hpp`.
Each header's comments are the reference.

Examples: `examples/core_example.cpp` (the size of a PNG picture),
`examples/core_codes.cpp` (errors with names of their own), `examples/core_sessions.cpp`
(sessions in the order they were last heard), `examples/core_two_lists.cpp` (an object in
two lists), `examples/core_dma.cpp` (a packet at the address a device uses) and
`examples/core_png_test.cpp` (a test).

Untrusted input: none.
Footprint gate: `core_footprint`.

## Files

- `include/vtr/core/panic.hpp`: `vtr::panic`, the `vtr_panic_handler` a platform
  supplies, `VTR_ASSERT` and `VTR_DEBUG_ASSERT`; on Windows `panic_hook`.
- `include/vtr/core/out_of_memory.hpp`: `vtr::out_of_memory`, how a program ends when a
  source of memory has none (decision 0295).
- `include/vtr/core/bad_alloc.hpp`: `end_on_bad_alloc`, for what catches every exception:
  a `std::bad_alloc` that arrives there ends a hosted program.
- `include/vtr/core/failure.hpp`: `errc` (`io::error` is its alias), `errc_name`,
  `to_string`, `error_domain`, the `library_error` concept (a library's enum with
  `domain_of` and `to_errc`), `list_errors`, `error_list` and the `listed_error` concept
  (an enum with `errors_of`, its codes and their texts), `failure` and its kinds
  (`io_failure`, `connection_failure`, `protocol_failure`, `malformed_data`,
  `authentication_failure`, `state_conflict`, `invalid_argument`, `out_of_space`), the
  `failure_kind` concept and `raise`.
- `include/vtr/core/failure_note.hpp`: `failure_note`, what is kept of an exception to
  throw its like on another core.
- `include/vtr/core/detail/enumerators.hpp`: which values of an enum have a name, for
  `list_errors`.
- `include/vtr/core/intrusive.hpp`: `list_hook`, `auto_unlink_hook`, `intrusive_list`,
  `queue_hook`, `intrusive_queue`.
- `include/vtr/core/id_tree.hpp`: `id_tree`, records found by a number that a peer
  chooses (a connection's streams), however many there are; its links lie in them.
- `include/vtr/core/memory.hpp`: `memory_overlaps`, whether two byte ranges overlap on a
  flat-address machine (no dereference, no overflowing end address; an empty range
  overlaps nothing).
- `include/vtr/core/endian.hpp`: `load_be16/32/64`, `load_le16/32/64`, `store_be16/32/64`
  and `store_le16/32/64`, constexpr, each at a pointer (unchecked) and at a place in a
  span (checked).
- `include/vtr/core/crc32.hpp`: `crc32`, and the same in pieces: `crc32_init`,
  `crc32_update`, `crc32_final`.
- `include/vtr/core/upcase.hpp`: `upcase`, the capital of a UTF-16 unit by the table that
  exFAT recommends and Windows has, for names of files (714 bytes).
- `include/vtr/core/utf16.hpp`: `utf16_reader`, a UTF-8 text read as UTF-16 a unit at a
  time, and `utf16_size`.
- `include/vtr/core/bytes.hpp`: `from_be`, `from_le`, `to_be` and `to_le` between an
  integer and an array of its bytes, or a span of fixed length (decision 0243).
- `include/vtr/core/printf.hpp`: `vprintf_to`, the machine consoles' printf subset over
  any char sink, and `buffer_sink`; its tests are `x86_64_console_test`.
- `include/vtr/core/output.hpp`: `end_of_output`, what `main` returns when all that it
  printed was written, and when not. In an image the header declares nothing.
- `include/vtr/core/address.hpp`: `phys_addr`, `bus_addr`, `dma_addr`, `checked_end`, and
  `address_window<From, To>`, the one way from one address space to another.
- `examples/png_size.hpp`: the picture reader that two of the examples share.

## Ownership, cancellation, allocation

Intrusive containers never own their elements: an element stays at one address while it is
linked, and is unlinked before it is destroyed, by its owner or its `auto_unlink_hook`.
The links are its place and not its value: a copy is in no list, and an assignment leaves
them. A loop over a list may take out the element it is at, and no other. Loads and stores
at a pointer check nothing, and those at a place in a span panic outside it. Nothing waits
or can be cancelled, and nothing is synchronized: one owner at a time. Only a throw
allocates: one `malloc` in the hosted runtime, a static slot or a piece of the page heap
in an image.

A hosted panic prints and calls `abort()`; on Windows it first asks `panic_hook`, if one
is set, whether to print (`log-windows` sets it; decision 0214). A freestanding one calls
`vtr_panic_handler`, which the platform defines.

### Errors

Nothing here throws but `raise`, whose purpose it is: `raise<Kind>(code)` throws `Kind`
with an `errc`, `raise<Kind>()` with the kind's usual one (`state_conflict` and
`connection_failure` have none), and `raise<Kind>(e)` with a library's code (its
`to_errc`, or for a listed code the usual one, its domain and the value as the detail). A
kind is at most 24 bytes beside its `std::exception` (24 in all on 64-bit Linux, 12 on
32-bit), owns nothing and copies without failing (`failure_kind`), so it fits an image's
exception slot, which is there when no memory is, and outlives any arena the throwing code
used. `what()` is a static string (the domain's description, else the code's name), never
written to a peer. Which failures throw and which stay values is decision 0096 item 4; how
to use these is `.claude/rules/errors.md`.

## Limits and frames

Fixed limits: a library's own code fits 16 bits (`library_error`). No container has a
capacity, and there are no coroutines. A `list_hook` is two pointers and a `queue_hook`
one; `intrusive_list::size()` and `intrusive_queue::remove()` walk the elements.

## Known hazards

- **Unchecked loads and stores.** The byte-order helpers that take a pointer do no bounds
  checks; every caller checks lengths first (the parsers are fuzzed).
- **A checked load ends the program.** `load_be32(bytes, at)` panics when the place is not
  in the bytes. Input from a stranger can be short: check its length first and refuse it,
  or the stranger ends your program.
- **A code that its library forgot to list** does not compile, but for one above 255,
  which reads "unknown error".
- **A Windows program can hang in a panic.** A console that is stuck (its user selects
  text, or nobody reads it) never takes the message, and the process does not end. A
  program with `log-windows`'s console output does not.
- **`end_of_output` sees only what reaches the system through `stdout`.** A network drive
  may take every byte and fail when the file is closed. A program whose reader has gone
  (`| head`) is ended by SIGPIPE on Linux before it gets there. After
  `std::ios::sync_with_stdio(false)`, `std::cout` has a buffer of its own: flush it first
  and look at its state.
- **Intrusive elements must be unlinked before destruction.** A list or a queue asserts
  that it is empty when destroyed, but an element destroyed while linked is not detected.
  `auto_unlink_hook` takes it out of a list; a queue has no such hook.

## Not supported

- Containers that own or allocate (by design; see `pools` and `allocators`).
- Hooks for several threads or cores (the queues of `sync` cross cores).
- Going through a queue without taking its elements out, and through a list backwards.
- Big-endian hosts (the loads and stores are written for any host, but only
  little-endian ones are built and tested).

## Verification

- `tests/core_test.cpp`: the lists and the queue, byte order, the address types and their
  windows, `memory_overlaps`, `crc32`, `upcase` against the checksum in exFAT's
  specification, UTF-8 read as UTF-16 and where it is malformed, that a misused list
  panics, and what a panic prints. `tests/core_panic_refused.cpp`: what does not compile.
- `tests/core_intrusive_test.cpp`: elements copied, assigned, destroyed and taken out in a
  loop.
- `tests/core_failure_test.cpp`: each kind thrown and caught, its code, domain, detail and
  text, and `is()` between two libraries. `tests/core_failure_refused.cpp`: what does not
  compile.
- `tests/core_failure_note_test.cpp`: 5 cases: every kind through a note, a `bad_alloc`,
  which ends the program, the words of another exception and where they are cut.
- `tests/core_bytes_test.cpp` and `tests/core_bytes_refused.cpp`: numbers of bytes and
  back, in each size and order, and what does not compile.
- `tests/core_output_test.cpp`: `end_of_output` with a full disk, a reader that has gone,
  no buffer, and a failure in the middle; `tests/core_output_refused.cpp`: an image has
  none.
- `tests/core_out_of_memory_test.cpp` (5 cases): what `out_of_memory` says, the longest
  number and name included, and for which exceptions `end_on_bad_alloc` ends the program.
- `core_raise_footprint`: `raise` is no larger than the throw in it, at each preset's
  flags.
- The examples' output, compared line for line.
- The freestanding link probe links it with no hosted runtime, and every other library's
  tests exercise the hooks and loads.
- Mutations: `tests/mutations.json`, each killed.

What each covers is in `tests/README.md`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), clang 20 optimized
(linux-clang), pinned to CPU 2, median of 5 runs at a 1-minute load average of about 2
(`core_bench --cpu 2`):

| Benchmark | ns/op |
|---|---|
| read a TCP header's fields at offset 34 | 3.59 |
| write a TCP header's fields at offset 34 | 4.67 |
| intrusive_queue push and pop (64 queued) | 1.44 |
| intrusive_list push_back and remove (64 linked) | 4.71 |
