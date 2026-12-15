# Changelog: throw-trace

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New, experimental (decision 0105): the stack trace of every thrown exception, captured
  by the link-time wrap of the runtime's `__cxa_throw` (`vtr::throw-trace-capture`, only in
  a program that opts in) into a ring of four records of sixteen return addresses, and
  found by the catch with `find`, by the thrown object's address. Rethrows show the
  original throw. (First captured at `vtr::raise` through a weak observer in core, which
  cost every program; replaced before release.)
- Hosted, the ring and its counters are per thread (`thread_local`, constant-initialized):
  every thread's throw reached one four-slot ring written without a lock.
