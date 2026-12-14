# cxxabi

Status: experimental (0.1.0). Decision 0096.

Names: target `vtr::cxxabi`, include `<vtr/cxxabi/...>`, namespace `vtr::cxxabi` (and the
ABI's `__cxxabiv1` and `std` names in the no-OS builds).

The C++ language runtime the no-OS images throw and catch with (decision 0096 item 2):
the personality routine compiled code names, the LSDA parser it reads a function's
exception table with, the `__cxa_*` layer, and the per-core exception pool and caught
stack. It sits on `unwind`, the level I unwinder. A hosted build keeps the toolchain's
runtime (libsupc++), whose names these are: there the portable parts alone are built and
tested. It is not RTTI beyond catch matching (13j's E4b) nor ARM's EHABI (E5).

- The LSDA: header, call-site table (any encoding), action chains, type table (absolute,
  pc-relative, indirect), exception specifications; bounded throughout.
- The personality's decision: typed clauses, catch (...), specifications, cleanups,
  terminate for a pc in no call site, foreign exceptions, forced unwinds.
- `__gxx_personality_v0`, two-phase, caching the handler in the exception's record.
- `__cxa_allocate_exception`, `__cxa_throw`, `__cxa_begin_catch`, `__cxa_end_catch`,
  `__cxa_rethrow`, `__cxa_current_exception_type`, `__cxa_call_terminate` and the rest.
- `std::exception_ptr`, `std::current_exception`, `std::rethrow_exception` (dependent
  exceptions), `std::uncaught_exceptions`, the standard exception classes' members.
- Catch matching for classes with no base or one public non-virtual base.
- A pool of `slots_per_core` exceptions and a caught stack of `caught_depth` per core;
  no heap, no atomics, no thread-local storage.

API: `vtr/cxxabi/lsda.hpp` (`parse_header`, `find_call_site`, `walk_actions`, `type_at`,
`walk_spec`), `vtr/cxxabi/personality.hpp` (`decide`, `found`, `decision`),
`vtr/cxxabi/runtime.hpp` (`core_state`, `exception_pool`, `caught_stack`, `record` and
the operations), `vtr/cxxabi/abi.hpp` (the entry points, `this_core_state`,
`except_table`), `vtr/cxxabi/type_info.hpp` (`__class_type_info`,
`__si_class_type_info`). An image uses the runtime by linking it and compiling with
`-fexceptions -frtti`; nothing is called by name.

```cpp
const vtr::unwind::section<std::uint64_t> table{bytes, table_address};
auto d = vtr::cxxabi::decide(table, lsda, function_start, pc - 1, /*catches=*/true,
                             matcher, memory);
if (d && d->what == vtr::cxxabi::found::handler) {
  install(d->landing_pad, d->switch_value);
}
```

Example: `examples/cxxabi_example.cpp` (what the personality decides at each call of a
function with a try block, a cleanup and a catch-all).

Standards: Itanium C++ ABI, exception handling (1.6.3 and 1.6.4, the personality
routine; 2.2 to 2.5, the C++ ABI; 2.4.3, dependent exceptions) and RTTI layout (2.9.5);
the LSDA as GCC and Clang emit it (`.gcc_except_table`); Linux Standard Base Core 5.0
(10.5, DW_EH_PE pointer encodings).

Untrusted input: the exception tables an image carries, which a corrupted image makes
arbitrary; fuzzed by `cxxabi_lsda_fuzz`.
Footprint gate: `cxxabi_footprint`.

## Files
- `include/vtr/cxxabi/lsda.hpp`: the bounded LSDA parser.
- `include/vtr/cxxabi/personality.hpp`: the personality's decision for one frame.
- `include/vtr/cxxabi/runtime.hpp`: the exception record, the per-core pool, caught stack
  and state, and the operations the ABI layer runs on them.
- `include/vtr/cxxabi/abi.hpp`: the `__cxa_*` and personality declarations, the running
  core's state and the image's exception table (no-OS builds).
- `include/vtr/cxxabi/type_info.hpp`: the class type-infos catch matching needs (no-OS).
- `include/vtr/cxxabi/testing/lsda_builder.hpp`: hand-written LSDAs for tests, the fuzz
  seeds and the benchmark (hosted).
- `src/runtime.cpp`: the pool, the caught stack and the operations (portable).
- `src/abi.cpp`: the per-core states and the `__cxa_*` entry points.
- `src/personality.cpp`: `__gxx_personality_v0`.
- `src/except_table.cpp`: `.gcc_except_table` through the linker script's symbols.
- `src/std_exceptions.cpp`: the standard exception classes' members, `exception_ptr`,
  `current_exception`, `rethrow_exception`, `uncaught_exceptions`.
- `src/type_info.cpp`: `std::type_info`'s virtual members and the class type-infos.

## Ownership, cancellation, allocation
An exception object and its record live in a slot of the throwing core's pool from
`__cxa_allocate_exception` until its last reference ends: the throw's, each handler's,
each `exception_ptr`'s. Nothing allocates from the heap. The per-core states are
`constinit` (no static initializer); the running core's is chosen by the platform's
`vtr_cpu_index()` when the toolchain builds more than one core (`VTR_ALLOC_MAX_CPUS`),
else it is the only one. The reference counts are plain integers: an exception and its
`exception_ptr`s stay on the core that threw it, and a use from another core panics.
Interrupt handlers must not throw (they are `noexcept`, decision 0096 item 6).

### Errors
The table parser and the decision return `std::expected<..., unwind::error>`
(`truncated`, `malformed`, `unsupported`, `limit`, `memory`); the personality turns a
failure into the ABI's `fatal_phase1_error` or `fatal_phase2_error`, which end in
`std::terminate`. The runtime's own limits panic (`vtr::panic`): a thrown object over
`object_capacity`, a full pool ("exception pool exhausted"), a caught stack past
`caught_depth`, an exception or `exception_ptr` used on another core. A throw nothing
catches, a `throw;` with nothing caught, an exception reaching code the compiler marked
as never throwing (a `noexcept` function, a destructor run during unwinding) call
`std::terminate`, the platform's panic.

## Limits and frames
Per core: `slots_per_core` exceptions in flight or held (dependent exceptions from
`std::rethrow_exception` take a slot each), each object at most `object_capacity` bytes;
`caught_depth` nested handlers. Per table: `max_actions` records in an action chain,
`max_spec_types` types in a specification. A state is about 800 bytes per core on the
64-bit targets. No coroutine frames.

## Known hazards
- An image linked with another linker script must define `__gcc_except_table_start` and
  `__gcc_except_table_end` around `.gcc_except_table`, or the runtime does not link.
- A thrown type with multiple or virtual bases, a fundamental, pointer or
  pointer-to-member type, a catch by pointer and `dynamic_cast` need 13j's E4b
  type-infos: such code does not link yet, rather than mismatching.
- An `exception_ptr` that crosses cores panics at its next copy, release or rethrow; it is
  not detected when it is only moved.

## Not supported
- RTTI beyond the two class type-infos (E4b); ARM EHABI personality routines (E5).
- Nested exceptions, and replacing the terminate or unexpected handler:
  `std::terminate` is the platform's panic.
- Throwing an object larger than `object_capacity`: it panics; there is no heap fallback.

## Verification
Host tests (`tests/cxxabi_*_test.cpp`) over hand-written LSDAs: every header field and
encoding, the call-site search at each boundary, action chains (stop, loop bound,
displacements outside the table), type entries (pc-relative, indirect, catch-all zero),
specifications at their bound, every truncation; the decision for each clause kind,
order, foreign exceptions, forced unwinds and table failures; the pool, caught stack,
reference counts, dependent exceptions, rethrow, foreign exceptions and the core check.
`unwind_frames_qemu` (`tests/freestanding/unwind_frames.cpp`) throws and catches real C++
exceptions on kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel and qemu-riscv32: by type,
by base, `std::exception` for `std::bad_alloc`, catch-all after a typed clause, nested
try blocks, rethrow, a cleanup-only frame, `std::exception_ptr`, a forced unwind through
catch (...); `unwind_frames_terminate_qemu` and `unwind_frames_exhaust_qemu` end in the
expected panics. `cxxabi_lsda_fuzz` replays its seeds in ctest. Mutations in
`tests/mutations.json` (the no-OS sources with the QEMU tests as oracle): all killed but
four, each recorded with its reason: three bounds the reader's own refuse equally on a
64-bit host, and the type-info name comparison, which a static image's merged names
never reach.

## Benchmarks
Not measured: `cxxabi_bench` (the decision at the last of 32 call sites; one exception's
allocate, throw, catch and end) runs as `cxxabi_bench_smoke`; the numbers wait for a quiet
machine under the measurement lock (an open sub-item under phase 13j's E4).
