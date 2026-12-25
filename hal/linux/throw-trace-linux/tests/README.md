# Tests of throw-trace-linux

- `throw_trace_linux_test` (15 cases): the runtime's `__cxa_throw` and
  `__cxa_allocate_exception` found in libstdc++.so, a name defined only before the caller
  found by the default search, the caller's own definition never answered, an unknown name
  not found, and with no definition the line on standard error and the abort (in a child
  process), `vector::at`'s and `bad_alloc`'s throws from inside libstdc++.so caught with
  their traces, eight threads each finding all 2,000 of their own throws, threads that
  hold hundreds of exceptions at once, a throw without memory for its record, whose
  `print` says so, a program without its names' table, whose `print` gives the build id,
  300 children of `fork()` that throw while six threads of the parent do, 3,000 signals
  whose handler finds a trace while its thread throws, and a retained trace found after
  the producing thread exits, with its final release on another thread.
- `throw_trace_linux_appended_test` (5 cases): a table after a program part read from the
  file (mapped from inside a page); none for a file without a footer, with the footer cut
  off, shorter than a footer, or missing; none for a footer whose size runs past the file
  or disagrees with the table's own, or a table whose header is wrong; and the test's own
  executable, whose table `vtr_trace_names` appended, naming and classing one of its
  functions at its offset from `__ehdr_start`.
- The example, whose output is compared. The usage guide shows it.
- Mutations: `mutations.json`. Four survive by design, and say why there: the kept
  lookup, ASan's interceptor, a size check that pread(2) repeats, and the unmapping, which
  no case can see.
