# Changelog: throw-trace-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New, experimental (decision 0230): throw-trace's capture on Windows. In a program linked
  with `vtr::throw-trace-capture`, lld-link replaces the functions of the static C++ runtime
  that throw, hold, rethrow and end an exception. `records_in_use` counts the records.
- A usage guide (`USAGE.md`), with examples whose output is checked, and a footprint gate
  that runs: a program linked without the capture has none of it.
- Hazards: "A new toolset" (the replaced functions and the layout of `std::exception_ptr`
  are its own; the runtime is static, so they change only with the toolset), "Counting
  references" and "LLD's `/wrap`".
