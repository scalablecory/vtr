# Changelog: core

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `vtr::id_tree` (`vtr/core/id_tree.hpp`), records found by an ID that a peer
  chooses; it was HTTP/2's own.
  Usage guide unchanged: it is for who writes a protocol with many streams.
- New: `vtr::out_of_memory(source, bytes)` (`vtr/core/out_of_memory.hpp`), which ends the
  program with what had no memory and how much it was asked for (decision 0295).
  Usage guide unchanged: it is for who writes an allocator, and the allocators' guide
  shows it.
- New: `vtr::end_on_bad_alloc` (`vtr/core/bad_alloc.hpp`), for what catches every
  exception: a `std::bad_alloc` that arrives there ends a hosted program. `failure_note`
  calls it and no longer carries a `bad_alloc` to another core.
  Usage guide unchanged: it is for who runs other people's code inside a `catch`.
- New: `vtr::failure_note` (`vtr/core/failure_note.hpp`), what is kept of an exception to
  throw its like on another core of an image, where the exception itself may not go.
Usage guide unchanged: the note is for what runs a program on several cores.
- A program holds no function's name for its assertions, which no panic printed: `hello_web`
  has 85,256 bytes fewer of them, and 2,992 more of code. `vtr::panic(message)` prints what
  it did; its optional arguments are the file and the line in the place of a
  `std::source_location`.
  Usage guide unchanged: it calls `panic` with a message alone.
- New: with `VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 item 4) a hosted
  `vtr::panic` calls the weak `vtr_panic_async_trace` after its message, which
  throw-trace's capture defines to print the running task's chain. Off, `panic` is as it
  was.
- Usage guide unchanged: a panic's message is the same; what follows it is throw-trace's.
- New: `vtr::end_of_output(status, lost)` in `<vtr/core/output.hpp>`, for the last line of
  `main`: 1, or `lost`, with a message on stderr, when what the program printed was not
  all written.
- Known hazard (README):
  `end_of_output` sees only what reaches the system through `stdout`.
- New: `vtr/core/upcase.hpp`, `upcase` for the names of files, which `fat` and `exfat` compare.
  It searches its table for no letter of ASCII.
  Usage guide unchanged: it is for file systems, and gives the same capitals.
- New: `vtr/core/utf16.hpp`, `utf16_reader` and `utf16_size`: a UTF-8 text read as UTF-16.
  Not in the usage guide: the two are for file systems, whose guides show names in use.
- The example `core_example` looks at the name of a picture's first chunk, and gives no
  made-up size for a file that only begins like a PNG.
- The guide's first program, `core_example`, reads the size of the reader's own pictures,
  and asks for one when it is given none.
- `list_errors<error>("png", {{error::not_png, "not a PNG file"}, ...})` makes the
  `error_list` without a count, and a code of the enum that it leaves out does not compile
  where one is thrown; the message names it. `intrusive_list::insert(at, element)` puts
  one before another, and `back()` is the last.
- Fixed (decision 0256): a copy of an element that is in a list or a queue is in none, and
  assigning to an element leaves its links alone. Before, erasing the copy cut the list.
  An `intrusive_queue` is no longer copied, which gave two over the same elements, and it
  panics when it is destroyed with an element in it.
- New: `auto_unlink_hook`, which leaves its list when it is destroyed; `begin()` and
  `end()` of `intrusive_list`; `load_be64` and `store_be64`; every load and store at a
  place in a span, checked; `raise<Kind>()` with the kind's usual code; `error_list` and
  `errors_of`, a library's codes and texts written once.
- An error enum over 16 bits, and a kind of failure that has no usual code, stop the
  compiler with a sentence that says what to write. A loop over an `intrusive_list` panics
  when its body took the next element out.
- Known hazard (README): A checked load ends the program.
- Known hazard (README): A code that its library forgot to list.
- The guide and its examples use them.

- New: `vtr/core/crc32.hpp`, the CRC-32 that `partition` had, for `kept` as well.
- Usage guide unchanged: a checksum is no task that its reader comes with.
- `bytes.hpp`: `from_be`, `from_le`, `to_be` and `to_le` make a number of an array of
  bytes and back, and the compiler checks the length (decision 0243).
- A usage guide (`USAGE.md`) and six examples whose output is tested: `core_example` (a
  PNG picture's size), `core_codes`, `core_sessions`, `core_two_lists`, `core_dma` and
  `core_png_test`. The old `core_example` only exercised what `core_test` covers.
- Known hazard (README): A copied element copies its links.
- Known hazard (README): A queue destroyed with objects in it says nothing.
- Builds and passes its tests on Windows (decision 0210). `failure_kind` bounds a kind's
  size from `std::exception`'s own, which is 24 bytes in Microsoft's library. With
  libstdc++ the bound is the same 32 bytes on a 64-bit target, and 28 on a 32-bit one.
- `panic.hpp` refuses Clang on Windows, which can miscompile coroutines there, unless
  `VTR_CATCH_ON_STACK` is defined. vtr's Windows toolchain file cures the defects and
  defines it (decision 0210 item 9).
- `vtr::panic_hook`, on Windows only: asked before a panic prints, so that a console
  output can print it, or say that printing would never end (decision 0214). Known hazard:
  A Windows program can hang in a panic.

- Added (decision 0124): `errc::no_descriptors` ("no descriptors"), the process or system
  out of descriptors (EMFILE, ENFILE): a value of an accept, which waits for one of the
  server's connections to end.

- `vtr::raise` is the throw and nothing else: the weak `vtr_failure_raised` observer it
  briefly called is gone (throw-trace captures in the runtime's `__cxa_throw` instead,
  decision 0105). `core_raise_footprint` holds each instantiation to a copy of its throw.

- `vtr/core/failure.hpp` (decision 0096 items 9 to 11): `vtr::errc` (the I/O codes,
  moved from async-io, which keeps `io::error` as its alias, plus `malformed`,
  `protocol_violation`, `authentication`, `not_found`, `exists`, `not_empty`,
  `read_only`, `no_space`, `out_of_range`), `error_domain`, `failure` and its eight
  kinds, and `raise`. The first thing in the tree written to be thrown.

- `vtr/core/memory.hpp`: shared non-dereferencing byte-range overlap comparison,
  including empty/adjacent/top-address boundaries, reused by media workspaces.
- `vtr/core/address.hpp` (decision 0039): `phys_addr`, `bus_addr` and `dma_addr`, one type
  per address space with no conversion between them, `checked_end` for ranges that would
  wrap, and `address_window<From, To>`, the one way across.
- `vtr/core/printf.hpp`: the consoles' printf subset (`vprintf_to` over any char sink,
  `buffer_sink`), moved from hal/x86_64 so every machine backend shares it.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): unchecked loads and stores; intrusive elements must be unlinked before destruction.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `intrusive_queue::remove` and `queue_hook::queued()`: the last element points at an end marker instead of null, so whether an element is queued is a field read.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Tests for the little-endian helpers.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
