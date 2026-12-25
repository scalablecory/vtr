# Changelog: throw-trace-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- What `throw_trace::print` asks of Linux (decision 0257): the names and lines behind the
  program's end, the shared library of an address, the build id. `appended_names::lines()`
  is the table of source lines. The capture takes memory for more records from `mmap`. New
  hazard, in the README: "Names are read at the first `print`."
- A usage guide (`USAGE.md`), and an example whose trace `symbolize.py` names.

- Tests that a child of `fork()` can throw and that a signal handler finds a trace,
  whatever the other threads or its own were doing (the fix is throw-trace's).

- Capture lifecycle coverage includes an exception retained beyond its producing
  thread's exit, found and finally released by a different thread.

- `appended_names` (`vtr/throw_trace/appended.hpp`, decision 0107 item 10a): a hosted
  program's own name table, appended to its file after the link
  (`trace_names.py --append`, CMake's `vtr_trace_names`), mapped read-only; none for a
  file without one or with a damaged one. Header-only.

- New, experimental (decision 0107 item 7): throw-trace's capture on Linux by ELF
  interposition. A program linked with `vtr::throw-trace-capture` defines `__cxa_throw`
  and `__cxa_allocate_exception` as the capture's entry points and reaches libstdc++.so's
  through `dlsym(RTLD_NEXT)` (`next_definition`), so the standard library's own throws are
  traced without linking libstdc++ statically.
- `definition_or_abort`: the lookup and its abort, tested in a child process; a case with
  eight threads throwing at once.
