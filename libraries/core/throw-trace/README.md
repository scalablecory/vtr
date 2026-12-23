# throw-trace

Status: experimental (0.1.0). Decisions 0105, 0107 (items 1 to 3, 6 to 8 and 10) and 0230.

Names: target `vtr::throw-trace` (and the opt-in `vtr::throw-trace-capture`), include
`<vtr/throw_trace/...>`, namespace `vtr::throw_trace`.

The stack trace of a thrown exception, captured where it was thrown and found again by
the catch. The capture replaces the C++ runtime's throw at link time (the linker's wrap in
an image and on Windows, ELF interposition on Linux), so it sees every throw (a
`vtr::raise`, an application's own `throw`, the standard library's), and only a program
linked with `vtr::throw-trace-capture` has it: every other program, and `vtr::raise`
itself, holds nothing of it. It holds return addresses; naming them is the host's (web's
error page, decision 0105).

- A trace per throw, the frame that threw first, taken with the Itanium ABI's
  `_Unwind_Backtrace` (libgcc on Linux, `libraries/core/unwind` in an image) or the
  system's own walk on Windows.
- `find` matches by the thrown object's address, exactly: an exception allocated where an
  earlier one was forgets the earlier record.
- Rethrows (`throw;`, `std::rethrow_exception`, a copied `std::exception_ptr`) show the
  original throw; an exception never thrown (`std::make_exception_ptr`) shows none.
- Records follow exception lifetime: per-primary-pool-slot storage in images, and a
  bounded shared table on Linux and Windows. Later throws cannot overwrite a live record.
- The awaited part (decision 0107 items 1 to 3): when the exception first leaves a vtr
  coroutine's body, the coroutines awaiting it, outward, each by the function that names
  it (its destroy function), up to sixteen.
- Causes (decision 0107 item 8): `cause_of` walks the nest `std::throw_with_nested`
  builds, from an exception to the one it was thrown in place of, each with its own
  record; `made_around` names a nest by the class it was made around, not the runtime's
  `std::_Nested_exception<T>`.

- An image's embedded name table (`TRACE_NAMES`, decision 0107 item 10): the reader of the
  front-coded function and type names `tools/image-builder/trace_names.py` writes into an
  image that refers to it, so the image names its own frames with no tool, and tells the
  application's functions from the platform's (item 10a); a hosted program's table is
  appended to its file, after a footer `name_table::appended_at` places
  (throw-trace-linux's `appended_names` reads it).

API: `vtr/throw_trace/trace.hpp` (`record`, `find`, `counters`);
`vtr/throw_trace/names.hpp` (`name_table`: `open`, `open_at`, `function_at`, `type_at`,
`classed`, `application_at`) and `vtr/throw_trace/causes.hpp` (`cause_of`, `cause`,
`made_around`), which need no capture. To opt in, link `vtr::throw-trace-capture`
(`vtr_app(... TRACES)` does for a web application). It adds
`-Wl,--wrap=vtr_coro_keep_exception` (coro's boundary, `src/awaited.cpp`) everywhere. In
an image it adds `-Wl,--wrap=__cxa_throw,--wrap=__cxa_allocate_exception`; on Linux it
links `hal/linux/throw-trace-linux`, which makes the program's own `__cxa_throw` and
`__cxa_allocate_exception` the capture's and calls libstdc++.so's through
`dlsym(RTLD_NEXT)`, so the throws inside the standard library reach the capture too. On
Windows it links `hal/windows/throw-trace-windows`, a capture of its own. A program that
calls `find` without it fails to link (`undefined symbol: __real___cxa_allocate_exception`,
or `find` itself on Windows) rather than finding no trace.

```cpp
try {
  mount();
} catch (const std::exception& e) {
  if (const auto trace = vtr::throw_trace::find(e))
    for (std::uint8_t i = 0; i < trace->count; ++i)
      log(trace->frames[i]); // return addresses, the throw first
}
```

Example: `examples/throw_trace_example.cpp` (a raise two calls deep and its addresses).

Untrusted input: an image's name table and an appended table's footer (`name_table` checks every offset against its size): `throw_trace_names_fuzz`.
Footprint gate: `throw-trace_footprint`.

## Files
- `include/vtr/throw_trace/trace.hpp`: the record, its limits, `find` and the counters.
- `src/capture.cpp`: `__wrap___cxa_throw`, `__wrap___cxa_allocate_exception`, the storage
  and `find`; `detail::attach_awaited`, the awaited part's writer. Windows has its own
  (`hal/windows/throw-trace-windows/src/capture.cpp`).
- `include/vtr/throw_trace/attach.hpp`: `attach_awaited`'s declaration, between the two
  captures and awaited.cpp; not for applications.
- `src/awaited.cpp`: `__wrap_vtr_coro_keep_exception`, the coroutine boundary's capture:
  an archive member of its own, so only a program with coroutines and the capture has it.
- `include/vtr/throw_trace/names.hpp`: `name_table`, the reader of an image's embedded
  name table, and `appended_at`, the footer of one appended to a file; its layout is
  `tools/image-builder/trace_names.py`'s.
- `src/names.cpp`: the table's checks, the binary searches and the front-coded decode.
- `include/vtr/throw_trace/causes.hpp`: `cause_of` and `cause`, an exception's cause in a
  `std::throw_with_nested` nest; `made_around`, the class a nest was made around.
- `src/causes.cpp`: `cause_of` and `made_around` (which reads the Itanium ABI's type-info
  layout), an archive member of its own (only a program that asks for a cause links it,
  and the runtime's `std::nested_exception`).
- `src/causes_microsoft.cpp`: the same two on Windows, from the Microsoft ABI's layout.
- `include/vtr/throw_trace/microsoft_abi.hpp`: where the Microsoft ABI keeps a thrown
  exception's record and what a `std::exception_ptr` points to, for that file and the
  Windows capture; not for applications.

## Ownership, cancellation, allocation
Storage is static: images have one record per exception slot per configured core;
Linux has `hosted_slots` (16) entries shared by all threads, protected by a lock, and
Windows 32, since a held or rethrown exception is a copy there with a record of its own.
Nothing allocates of its own. Backtrace and awaited walks happen outside the lock.
On Linux the throw installs a destructor trampoline only when a free entry exists;
final release removes it before invoking the original destructor outside the lock.
Null destructors and destructors that themselves throw and catch are supported.
`find` returns a synchronized copy, including when an exception_ptr crosses threads
or outlives the thread that threw it. `cause_of` reaches a cause by rethrowing it:
the C++ runtime takes one
more exception (in an image, a pool slot) until it returns, and a full pool panics there.
On Windows it rethrows nothing: it reads where the cause is from the throw's own record.
The cause it returns is the nest's own object, valid while the outer exception lives.

### Errors
Nothing throws of its own: `find` and the allocation wrap are `noexcept`; the throw wrap
throws what it was given. A stack the unwinder cannot walk past a frame ends the trace
there (fewer frames, not an error). `find` answers `std::nullopt` for an exception never
thrown, or whose hosted capture was dropped because the table was full.

## Limits and frames
- `max_frames` (16) per record; a deeper stack keeps the innermost and sets `truncated`;
  a longer chain of awaiting coroutines likewise, `awaited_truncated`.
- `slots` (4) records per core in ordinary images: the exception pool's four per core
  (decision 0096 item 9). A test-only typed five-slot runtime provisions the lifetime
  stress image; it does not change ordinary images.
- Linux and Windows admit at most `hosted_slots` live traced exceptions across all threads
  (on Windows each copy counts). Further throws have no trace; `stats::dropped` counts
  them. Releasing a traced exception restores admission capacity.
- Counters are 32-bit and wrap independently of record identity and lookup. Hosted
  counters remain per calling thread; image counters count all cores.

## Known hazards
- Image exception references stay on their throwing core, as cxxabi requires. Storage
  is per configured core, so a selected multicore profile reserves records for every
  configured core even before it starts them.
- A coroutine's machine frames are the resume path, not who awaited it; the awaited part
  says who did, but only once the exception leaves a coroutine's body: one caught in the
  coroutine that threw it has none (the full tier, 0107 item 4, is not built).
- A record's awaited part is written at the first boundary the exception crosses;
  hosted table exhaustion can leave the exception without a record.
- A group child (dns's race children: no async frame header, decision 0107 item 1) is
  not such a boundary: a throw in a task it awaits records the task and the child, but one
  made in the child's own body records no chain at the child (its resume function is in
  the machine frames) and gets the chain of the coroutine that rethrows it, the connect's
  (`dns_connect_trace_test`).
- `made_around` knows the nest types of libstdc++ (`St17_Nested_exceptionI`) and
  Microsoft's library (`_With_nested`) by their mangled names; another standard library's
  nest is named as it is.
- On Windows `cause_of` finds the nest's own object through a `std::exception_ptr`, whose
  two words point to a record of the exception and to its reference count. Microsoft's
  headers describe the record but not those words (their source is the toolset's
  `crt/src/stl/excptptr.cpp`), and a newer runtime can change them. `cause_of` compares the words with each other before it follows one,
  and the record's marks before it reads the rest. Where one differs, the cause is there
  without a name (`nested`, and a null `exception`). `throw_trace_causes_test` fails on
  such a runtime.
- On Linux, a C++ runtime that binds its own throws inside the library (built with
  `-Bsymbolic`) throws them untraced; `throw_trace_test`'s `vector::at` case fails on one.

## Not supported
- Names in a record: it holds addresses; a host names them (Linux's dynamic symbols, an
  image's embedded table through `name_table`, or `tools/symbolize/symbolize.py` offline
  from the ELF, with the line). The table's names are short (template arguments as
  `<...>`, parameters as `()` or `(...)`), its size gated per image
  (`hello_web_trace_names_size`).
- Throws in a shared library the program loads (hosted) other than the C++ runtime: traced
  only if it calls `__cxa_throw` through its PLT, as libstdc++.so does.
- A hosted program that opts in and links libstdc++ statically (`throw-trace-linux`'s
  README).
- Naming a Windows trace offline: `tools/symbolize/symbolize.py` reads ELF files, not a PDB
  (`throw-trace-windows`'s README says how `llvm-symbolizer` does it).

## Verification
- `throw_trace_test` (16 cases): a raise through two named functions, an application's
  own throw, `std::vector::at`'s throw from the standard library, a catch of a base at
  another address, truncation at 16, `throw;` and a copied `exception_ptr` rethrown (the
  original throw's trace), a caught exception replaced by another (the replacement's), a
  newer throw caught inside a catch, `make_exception_ptr` (none, at a reused address), a
  retained record, four exceptions across eight later throws, bounded exhaustion and
  restored capacity, null destructors, a reentrant original destructor, the counter.
  linux-gcc, linux-clang (optimized), linux-asan, windows-clang; on
  Linux the standard library's throw is libstdc++.so's own, reached by interposition.
- `throw_trace_awaited_test` (7 cases): the chain from three awaits deep, innermost first,
  ending at the detached starter, or at the top task when it is resumed by its handle; a
  `when_all` child's through the runner to the awaiting task; a `task_scope` child's up to
  its starter, kept through join's rethrow, without the joining task; none for a throw
  caught where it was thrown; exactly sixteen kept whole, a longer chain cut and said so.
  linux-gcc, linux-clang and windows-clang (each frame read as the walk reads it, elided or
  not).
- `throw_trace_image_test` (3 cases): actual image capture and slot accessor sources
  over two portable runtime pools, with a stand-in platform index and final throw
  handoff. Identical slot indices on distinct cores keep independent records;
  dependents name their primary; foreign-core access and an invalid platform index
  panic. This complements the five real image profiles and preserves core locality.
- `throw_trace_causes_test` (11 cases): two wraps give three exceptions, each with its own
  trace (the cause's deeper); a cause found twice is one object, whole after the call,
  also where the `std::exception` is not at its start or is a virtual base, or a copy of
  the cause would throw; none outside a nest or in a nest made outside a handler; a cause
  of another type is there, unnamed; each level named by the class it was made around, an
  application's own `nested_exception` class by itself; a failure kind (final) thrown with
  `throw_with_nested` drops its cause. linux-gcc, linux-clang and windows-clang.
  `windows_error_page_test` (`tests/windows/`) renders web's error page there.
- `throw_trace_causes_microsoft_test` (2 cases, windows-clang): with one word of a real
  nest's `exception_ptr` or record changed, the cause is there without a name.
- `throw_trace_windows_test` (throw-trace-windows): how records follow Windows' copies.
- `throw_causes_qemu` (`tests/freestanding/throw_causes.cpp`) wraps twice in an image and
  prints three traces, each level named by its class, the nest holding three pool slots
  and none after: kvm-x86_64,
  qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and qemu-cortex-m.
- `coro_exceptions_qemu` (coro's image, with the capture) prints a caught exception's
  awaited part, eleven frames from nine awaits deep to the detached starter, each named
  from the ELF by `tools/symbolize/symbolize.py`, on the same five profiles.
- `throw_lifetime_qemu` (`tests/freestanding/throw_lifetime.cpp`) retains four primaries
  across eight more throws, compares every original frame, checks dependent-to-primary
  slot identity, exact five/four/zero pool occupancy, and never-thrown absence on all
  five profiles. Only this image selects the typed five-slot runtime and capture.
  `throw_lifetime_capacity_refused` checks a mismatched six-slot accessor cannot link.
- `throw_default_lifetime_qemu` additionally retains three primaries across eight
  throws in the ordinary four-slot runtime on all five profiles. It selects the
  test-only `VTR_THROW_DEFAULT_LIFETIME` source variant of throw_causes.cpp; the
  original cause image remains a stable footprint control.
- `throw_lifetime_without_tests` configures the real root with tests disabled and
  checks ordinary compositions remain while all new lifetime/stress targets are absent.
- `throw_trace_needs_capture`: a program that calls `find` without the capture does not
  link.
- `throw_trace_names_test` (13 cases) on the table `trace_names.py --fixture` writes:
  every function by any offset inside it, gaps and ends, a 255-byte name and a short
  buffer, types by exact offset, refused headers, a cut name, a restart past the end,
  `open_at`, the application's functions in a classed table and none in an unclassed one,
  an appended table's footer placed and refused (`appended_at`);
  `throw_trace_names_fuzz` with its seeds (a table, and one appended to a file). The
  writer's own tests are `tools/tests/test_trace_names.py`; in an image,
  `hello_web_qemu` (names on the page); appended to a Linux program, throw-trace-linux's
  `throw_trace_linux_appended_test`, `hello_web_twin` and `hello_web_linux`.
- The example runs, and the footprint gate holds it to throw-trace's closure.
- Without the capture: `web_footprint_unused`, `hello_minimal_footprint_no_trace` (no wrap,
  none of the capture) and core's `core_raise_footprint` (`vtr::raise` is its throw alone).
- Through web: `web_error_test`, `hello_web_twin`, `hello_web_linux`, `hello_web_qemu`.
- Mutations: `tests/mutations.json`; the ones that survive by design say why there.

## Benchmarks
`throw_trace_bench`, 2026-12-19, Intel Core i7-4810MQ (2.80 GHz, 8 hardware threads,
not pinned), linux-clang (Ubuntu Clang 20.1.2, optimized),
`tools/bench/collect.py --runs 5 throw_trace_bench`, fastest median of five, under the
measurement lock in a lead quiet window. One-minute load: 0.66 at start, 0.71 at end.

| Benchmark | ns/op |
|---|---:|
| throw-trace: raise and catch, the trace captured | 3119.9 |
| throw-trace: find a caught failure's record | 20.4 |

These measure the current lifetime table and destructor trampoline. There is no
before/after comparison or instruction-count claim for this implementation.
