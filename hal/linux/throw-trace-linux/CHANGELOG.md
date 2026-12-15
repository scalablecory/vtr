# Changelog: throw-trace-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New, experimental (decision 0107 item 7): throw-trace's capture on Linux by ELF
  interposition. A program linked with `vtr::throw-trace-capture` defines `__cxa_throw`
  and `__cxa_allocate_exception` as the capture's entry points and reaches libstdc++.so's
  through `dlsym(RTLD_NEXT)` (`next_definition`), so the standard library's own throws are
  traced without linking libstdc++ statically.
- `definition_or_abort`: the lookup and its abort, tested in a child process; a case with
  eight threads throwing at once.
