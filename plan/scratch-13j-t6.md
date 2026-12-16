Scratch plan for 13j T6 (causes); removed before the report.

- cxxabi: src/nested.cpp, std::nested_exception's destructor (its key function: vtable and
  type-info), an archive member only throw_with_nested pulls.
- throw-trace: cause_of(const std::exception&) -> const std::exception*, by rethrow of
  nested_ptr() and catch (one transient dependent slot); src/causes.cpp, no capture.
- web error page: walks causes under "caused by", eliding frames shared with the trace above.
- tests: throw_trace_test (hosted, gcc and clang); an image test on the five no-OS presets.
- hello-web: fail() wraps ship's state_conflict in an application type; qemu and twin checks.
- errors.md: who may wrap; a vtr kind is final, so it cannot be a wrapper.
