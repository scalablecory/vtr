# throw-trace-linux

Status: experimental (0.1.0). Decision 0107 (items 7 and 10a).

Names: target `vtr::throw-trace-linux`, include `<vtr/throw_trace/linux.hpp>` and
`<vtr/throw_trace/appended.hpp>`, namespace `vtr::throw_trace::linux_runtime`:
throw-trace's capture on Linux, and a program's own name table.

throw-trace (`libraries/core/throw-trace`) records the stack of every throw in a program
that opts in (`vtr::throw-trace-capture`). In an image the linker's `--wrap` sends
`__cxa_throw` through the capture; on Linux the C++ runtime is libstdc++.so, whose own
throws a wrap cannot reach, so the program interposes instead: it defines `__cxa_throw`
and `__cxa_allocate_exception` as the capture's entry points, and this component calls the
runtime's definitions, found with `dlsym(RTLD_NEXT)`. Nothing else uses it: an
application opts in through `vtr::throw-trace-capture` (`vtr_app(... TRACES)`), never by
linking this alone.

- Every throw reaches the capture: the program's own, and libstdc++.so's (`vector::at`'s
  `out_of_range`, `operator new`'s `bad_alloc`), with libstdc++ linked as a shared object.
- The runtime's definitions are looked up at the first call and kept: a throw during
  static initialization works.
- A sanitizer's interceptor of the throw (compiler-rt's ASan and TSan) stays in the path.
- Any thread may throw: the capture keeps one table of `hosted_slots` (16) records for all
  threads (throw-trace's `src/capture.cpp`), without a lock, so no throw waits for
  another thread, also in a child of `fork()`.
- A program's own name table (`appended_names`, header-only): the table
  `tools/image-builder/trace_names.py --append` writes after the executable's last byte
  (CMake's `vtr_trace_names`), mapped read-only from the file, so a trace's frames are
  named and classed as in an image (web-host's `hosted_symbols` reads it). A file with no
  table, or a damaged one, gives none; `strip` and `objcopy` drop it.

API: `vtr/throw_trace/linux.hpp` (`linux_runtime::next_definition`,
`definition_or_abort`); `vtr/throw_trace/appended.hpp` (`linux_runtime::appended_names`:
constructed from a path, `table()` a throw-trace `name_table` or none). Linking it is
`vtr::throw-trace-capture` on a hosted preset (`vtr_throw_trace_linux_capture` in
CMakeLists.txt): `--defsym=__cxa_throw=__wrap___cxa_throw` and the same for
`__cxa_allocate_exception`, both exported, and this library linked whole.

```cmake
target_link_libraries(my_server PRIVATE vtr::throw-trace-capture)  # every throw traced
```

Example: `examples/interpose_example.cpp` (a `vector::at` throw caught with its trace, and
where the runtime's `__cxa_throw` was found).

Untrusted input: a program file's appended name table (throw-trace's
`name_table::appended_at` and `open` check it): `throw_trace_names_fuzz`. Footprint gate:
`throw-trace-linux_footprint`.

## Files
- `include/vtr/throw_trace/linux.hpp`: the interposition's contract, `next_definition`
  and `definition_or_abort`.
- `src/interpose.cpp`: `next_definition`, `definition_or_abort`, `__real___cxa_throw` and
  `__real___cxa_allocate_exception`.
- `include/vtr/throw_trace/appended.hpp`: `appended_names`, a file's appended name table,
  mapped (header-only).

## Ownership, cancellation, allocation
Two atomic pointers, written once each at the first call (racing threads store the same
value). Nothing allocates of its own; the dynamic linker's lookup may. An
`appended_names` owns its read-only mapping of the file's last pages (the table and the
page it starts in) and unmaps it when destroyed; its `name_table` views it. It opens the
file, reads the footer with `pread` and closes the file in its constructor.

### Errors
`next_definition` is `noexcept` and answers `nullptr` when no other definition is loaded.
`__real___cxa_throw` throws what it is given; `__real___cxa_allocate_exception` allocates
as the runtime does (it terminates when the emergency pool is gone too). When the runtime
has no definition to forward to (a program whose C++ runtime is linked statically), the
first throw or allocation writes `throw-trace: no C++ runtime definition of ...` to
standard error and aborts: nothing can be thrown, and calling the program's own definition
would recurse.

## Limits and frames
No limits; no coroutines.

## Known hazards
- A C++ runtime built with `-Bsymbolic`, or with its throw bound inside the library,
  keeps its own throws from the program's definition: they are thrown untraced.
  `throw_trace_linux_test`'s `vector::at` and `bad_alloc` cases fail on such a runtime.

## Not supported
- A statically linked C++ runtime (`-static-libstdc++`, `-static`): the program's
  definitions collide with the runtime's at link time, or the first throw aborts (above).
- Throws in a shared library the program loads: they reach the program's definition only
  if that library calls `__cxa_throw` through its PLT, as libstdc++.so does.

## Verification
- `throw_trace_linux_test` (12 cases): the runtime's `__cxa_throw` and
  `__cxa_allocate_exception` found in libstdc++.so, a name defined only before the caller
  found by the default search, the caller's own definition never answered, an unknown name
  not found, and with no definition the line on standard error and the abort (in a child
  process), `vector::at`'s and `bad_alloc`'s throws from inside libstdc++.so caught with
  their traces, eight threads each finding all 2,000 of their own throws, 300 children of
  `fork()` that throw while six threads of the parent do, 3,000 signals whose handler
  finds a trace while its thread throws, and a retained trace found after the producing
  thread exits, with its final release on another thread. linux-gcc, linux-clang,
  linux-asan, linux-tsan.
- `throw_trace_linux_appended_test` (5 cases): a table after a program part read from the
  file (mapped from inside a page); none for a file without a footer, with the footer cut
  off, shorter than a footer, or missing; none for a footer whose size runs past the file
  or disagrees with the table's own, or a table whose header is wrong; and the test's own
  executable, whose table `vtr_trace_names` appended, naming and classing one of its
  functions at its offset from `__ehdr_start`.
- throw-trace's `throw_trace_test` runs with this capture on every hosted preset.
- Mutations: `tests/mutations.json`; the four that survive by design say why there (the
  kept lookup, ASan's interceptor, a size check pread(2) repeats, and the unmapping no
  case can see).

## Benchmarks
`throw_trace_linux_bench`, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, not pinned),
linux-clang (clang 20, optimized), under the measurement lock at a 1-minute load of 0.92
to 1.06, `tools/bench/collect.py --runs 5`, fastest median of five: `vector::at`'s throw
from inside libstdc++.so and its catch, interposed and traced, 5.11 us; one
`next_definition` lookup of `__cxa_throw`, 104 ns (paid once per program and function).
A throw without the interposer is not measured beside it here; `throw-trace`'s README
gives the capture's cost against the runtime's throw alone.
