# Changelog: cxxabi

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New, experimental: the C++ runtime of decision 0096 item 2 for the no-OS images of
  x86-64, AArch64 and RV32. A bounded LSDA parser, the personality's decision and
  `__gxx_personality_v0`, the `__cxa_*` layer, `std::exception_ptr` with dependent
  exceptions, the standard exception classes' out-of-line members, and catch matching
  for classes with no base or a single public base; a per-core pool of four exceptions
  and caught stack of eight, without heap, atomics or thread-local storage.
- `cxxabi_lsda_fuzz` with compiler-emitted and hand-written seeds (`fuzz/seeds.py`).
