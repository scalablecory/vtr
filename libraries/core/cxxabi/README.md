# cxxabi

Status: experimental (0.1.0). Decision 0096.

Names: target `vtr::cxxabi`, include `<vtr/cxxabi/...>`, namespace `vtr::cxxabi` (and the
ABI's `__cxxabiv1` and `std` names in the no-OS builds).

The C++ language runtime the no-OS images throw and catch with (decision 0096 item 2): the
personality routine compiled code names, the LSDA parser it reads a function's exception
table with, the `__cxa_*` layer, and each core's exceptions. It sits on `unwind`: the
Itanium level I unwinder on x86-64, AArch64 and RV32, the Arm EHABI's on Cortex-M. A
hosted build keeps the toolchain's runtime (libsupc++), whose names these are: there the
portable parts alone are built and tested. [USAGE.md](USAGE.md) shows it in use.

- The LSDA: header, call-site table (any encoding), action chains, type table (absolute,
  pc-relative, indirect), exception specifications; bounded throughout.
- The personality's decision: typed clauses, catch (...), specifications, cleanups,
  terminate for a pc in no call site, foreign exceptions, forced unwinds.
- `__gxx_personality_v0`, two-phase, caching the handler in the exception's record; on
  Arm the EHABI's entry (its state and control block mapped onto the same decision by
  `ehabi_actions`), which unwinds its own frame, with `__cxa_end_cleanup`.
- `__cxa_allocate_exception`, `__cxa_throw`, `__cxa_begin_catch`, `__cxa_end_catch`,
  `__cxa_rethrow`, `__cxa_current_exception_type`, `__cxa_call_terminate` and the rest.
- `std::exception_ptr`, `std::current_exception`, `std::rethrow_exception` (dependent
  exceptions), `std::uncaught_exceptions`, the standard exception classes' members.
- `<stdexcept>`: `std::logic_error`, `std::runtime_error` and their seven children, from a
  `const char*`; a text that is not the image's own constant is copied into memory, which
  the copies of an exception share.
- `std::nested_exception` (decision 0107 item 8), so `std::throw_with_nested` and
  `std::rethrow_if_nested` work: a nest holds one exception per level.
- RTTI: every type-info class of the ABI and the fundamental type-info objects, catch
  matching through unambiguous public bases (multiple, virtual, private and ambiguous
  bases handled) and by pointer with its conversions (derived to base, qualifiers,
  `void*`, `nullptr`, `noexcept`), `__dynamic_cast` (downcast and crosscast, the
  compiler's hint), `__cxa_bad_cast`, `__cxa_bad_typeid`.
- As many exceptions, and as large, as the image has memory for: the first in a static
  slot of its core, the others from the platform's page heap, and `slots_per_core` static
  slots for when that has none left. No atomics, no thread-local storage.

API: `vtr/cxxabi/lsda.hpp` (`parse_header`, `find_call_site`, `walk_actions`, `type_at`,
`walk_spec`), `vtr/cxxabi/personality.hpp` (`decide`, `found`, `decision`,
`ehabi_actions`), `vtr/cxxabi/runtime.hpp` (`core_state`, `exception_pool`, `caught_list`,
`record`, the operations, and `vtr_exception_take` and `vtr_exception_give`, which a
platform defines), `vtr/cxxabi/abi.hpp` (the entry points, `this_core_state`,
`except_table`), `vtr/cxxabi/type_info.hpp` (the `__cxxabiv1` type-info classes,
`__dynamic_cast`). Every image links it (`cmake/vtr-native.cmake`'s image helpers add it
and `unwind`), and every file is compiled with exceptions and RTTI; nothing is called by
name.

```cpp
const vtr::unwind::section<std::uint64_t> table{bytes, table_address};
auto d = vtr::cxxabi::decide(table, lsda, function_start, pc - 1, /*catches=*/true,
                             matcher, memory);
if (d && d->what == vtr::cxxabi::found::handler) {
  install(d->landing_pad, d->switch_value);
}
```

Example: `examples/cxxabi_example.cpp` (what the personality decides at each call of a
function with a try block, a cleanup and a catch-all), `examples/cxxabi_image.cpp` (what
an image may write; booted by `guides_qemu`).

Standards: Itanium C++ ABI, exception handling (1.6.3 and 1.6.4, the personality
routine; 2.2 to 2.5, the C++ ABI; 2.4.3, dependent exceptions), RTTI layout (2.9.5) and
`__dynamic_cast` (2.9.7); C++23 [except.handle], [expr.dynamic.cast], [conv.qual];
the LSDA as GCC and Clang emit it (`.gcc_except_table`, and in `.ARM.extab` on Arm,
with R_ARM_TARGET2 type entries); Linux Standard Base Core 5.0 (10.5, DW_EH_PE pointer
encodings); Exception Handling ABI for the Arm Architecture (IHI 0038: 7.3, the
personality routine's protocol; 8, the C++ runtime's additions, `__cxa_end_cleanup`
among them).

Untrusted input: the exception tables an image carries, which a corrupted image makes
arbitrary; fuzzed by `cxxabi_lsda_fuzz`.
Footprint gate: `cxxabi_footprint`.

## Files
- `include/vtr/cxxabi/lsda.hpp`: the bounded LSDA parser.
- `include/vtr/cxxabi/personality.hpp`: the personality's decision for one frame.
- `include/vtr/cxxabi/runtime.hpp`: the exception record, a core's slots, caught list and
  state, the operations the ABI layer runs on them, and the two functions through which
  records come from the platform's memory.
- `include/vtr/cxxabi/exception_slot.hpp`: where a live exception lies (a dependent: where
  its primary does), for throw-trace; its core is checked first.
- `src/exception_slot.cpp`: that accessor, linked only where it is called.
- `src/memory.cpp`: `vtr_exception_take` and `vtr_exception_give` where the platform
  defines none: no memory in an image (the slots alone), `operator new` when hosted.
- `include/vtr/cxxabi/uncaught.hpp`: `vtr_print_exception`, with which a platform prints
  an exception that nobody caught.
- `src/uncaught.cpp`: how its texts are written.
- `include/vtr/cxxabi/abi.hpp`: the `__cxa_*` and personality declarations, the running
  core's state and the image's exception table (no-OS builds).
- `include/vtr/cxxabi/type_info.hpp`: the `__cxxabiv1` type-info classes, the walk's
  bounds, `__dynamic_cast` and `__cxa_bad_*` (no-OS).
- `include/vtr/cxxabi/detail/rtti.hpp`: the type-info comparisons the type-info sources
  share (no-OS).
- `include/vtr/cxxabi/testing/lsda_builder.hpp`: hand-written LSDAs for tests, the fuzz
  seeds and the benchmark (hosted).
- `include/vtr/cxxabi/testing/rtti_hierarchies.hpp`: the class hierarchies of the RTTI
  case table.
- `include/vtr/cxxabi/testing/rtti_cast_cases.hpp`: its `dynamic_cast` and `typeid` cases.
- `include/vtr/cxxabi/testing/rtti_catch_cases.hpp`: its catch-by-class, fundamental and
  pointer-to-class cases.
- `include/vtr/cxxabi/testing/rtti_cases.hpp`: the qualification, `nullptr`, function
  and member pointer cases, the table, and the listed divergences from libsupc++.
- `include/vtr/cxxabi/testing/rtti_expected.hpp`: the hosted ABI's answers (generated by
  `cxxabi_rtti_test`).
- `freestanding/stdexcept`: `<stdexcept>` in an image, in front of libstdc++'s in every
  no-OS build (`cmake/vtr.cmake`), whose own refuses to compile there.
- `src/stdexcept.cpp`: its bodies, linked only where one of the classes is named.
- `src/runtime.cpp`: the slots, the caught list and the operations (portable).
- `src/abi.cpp`: the per-core states and the `__cxa_*` entry points but the throw.
- `src/throw.cpp`: `__cxa_throw` and `vtr_print_exception`, in an object that only a
  program with a throw links.
- `src/personality.cpp`: `__gxx_personality_v0`, for either ABI.
- `src/end_cleanup.cpp`: `__cxa_end_cleanup` and the per-core list of running cleanups
  (no-OS Arm).
- `src/except_table.cpp`: `.gcc_except_table` (on Arm `.ARM.extab`) through the linker
  script's symbols.
- `src/std_exceptions.cpp`: the standard exception classes' members, `exception_ptr`,
  `current_exception`, `rethrow_exception`, `uncaught_exceptions`.
- `src/type_info.cpp`: `std::type_info`'s virtual members (and `__equal` and `before`
  where the toolchain does not inline them), the type-info comparisons, the
  type-info classes' plain members, and (through `__fundamental_type_info`'s key
  function) the fundamental type-info objects.
- `src/class_walk.cpp`: the bounded class-hierarchy walk, catch by base class and
  `__dynamic_cast`.
- `src/pointer_type_info.cpp`: catch by pointer and pointer to member.
- `src/bad_cast.cpp`: `__cxa_bad_cast` and `__cxa_bad_typeid`.
- `src/nested.cpp`: `std::nested_exception`'s destructor, its vtable and type-info (an
  archive member only a wrap or a cause's walk links).

## Ownership, cancellation, allocation
An exception object and its record live from `__cxa_allocate_exception` until its last
reference ends: the throw's, each handler's, each `exception_ptr`'s. The first of a core
lies in a static slot. One thrown while that is taken, or larger than `object_capacity`,
lies in a piece of the platform's memory (`vtr_exception_take`: the vtr platforms take it
from the page heap's `default_pool`, which every image with coroutines has already). When
there is none, the core's other slots take it. The records of a rethrow
(`std::rethrow_exception`) and of another runtime's exception while it is caught come the
same way. The core that threw gives the memory back. A platform that defines no
`vtr_exception_take` has the slots alone. The per-core states are
`constinit` (no static initializer); the running core's is chosen by the platform's
`vtr_cpu_index()` when the toolchain builds more than one core (`VTR_ALLOC_MAX_CPUS`),
else it is the only one. The reference counts are plain integers: an exception and its
`exception_ptr`s stay on the core that threw it, and a use from another core panics.
Interrupt handlers must not throw (they are `noexcept`, decision 0096 item 6), so nothing
takes memory for an exception inside one; a heap answers a refusal first and its caller
throws, so nothing takes it inside the heap either.

### Errors
The table parser and the decision return `std::expected<..., unwind::error>`
(`truncated`, `malformed`, `unsupported`, `limit`, `memory`); the personality turns a
failure into the ABI's `fatal_phase1_error` or `fatal_phase2_error`, which end in
`std::terminate`. What the runtime cannot go on from panics (`vtr::panic`): no memory and
no free slot ("no memory for an exception, and every slot is taken"), no memory for an
object over `object_capacity` ("no memory for an exception too large for a slot"), an
exception or `exception_ptr` used on another core, type-info data
the class-hierarchy walk refuses ("malformed type-info: ...": past a bound, a null base,
an object with a null vtable), a `dynamic_cast` of an object whose class was compiled
without RTTI. A failed `dynamic_cast` to a reference throws `std::bad_cast`, `typeid`
of a null pointer's object `std::bad_typeid`. A throw nothing
catches, a `throw;` with nothing caught, an exception reaching code the compiler marked
as never throwing (a `noexcept` function, a destructor run during unwinding) call
`std::terminate`. The vtr platforms' prints the exception first, as `uncaught TYPE: TEXT`
(`vtr_print_exception`), and panics.

## Limits and frames
With memory left there is no limit on the number of exceptions, their size or the depth of
handlers. Without, a core has `slots_per_core` places for objects of at most
`object_capacity` bytes, of which `slots_before_memory` may be taken already. A piece of
memory is the record (112 bytes on x86-64) and the object; with throw-trace's capture also
the trace. Per table: `max_actions` records in an action chain,
`max_spec_types` types in a specification. Per class-hierarchy walk (a catch by base
class, a `dynamic_cast`): `max_class_depth` levels of bases, `max_class_visits`
subobjects counted per path, `max_direct_bases` bases of one class; the walk recurses
once per level, on the caller's stack. A state is 768 bytes per core on the 64-bit
targets, 624 on RV32 and 884 on Cortex-M. No coroutine frames.

## Known hazards
- An image linked with another linker script must define `__gcc_except_table_start` and
  `__gcc_except_table_end` around `.gcc_except_table`, or the runtime does not link; and
  `__rodata_start` and `__rodata_end` around `.rodata`, for a program with `<stdexcept>`.
- `std::type_info` comparison in a no-OS image compares the merged names' addresses
  (`__GXX_MERGED_TYPEINFO_NAMES`, set by `vtr_profile`): code compiled without that
  definition and linked into an image refers to `strcmp`, which no platform defines
  (`ci.sh deps` checks every no-OS compile command has it:
  `tools/check-deps/typeinfo_names.py`). The runtime's own matching compares the names
  character by character, so a copy the linker did not merge still matches.
- Where libsupc++ departs from the standard (a `noexcept` dropped below the first
  pointer level, a pointer to a class member caught as one to its base), this runtime
  follows the standard: `rtti_divergences` in `testing/rtti_cases.hpp` lists them.
- An `exception_ptr` that crosses cores panics at its next copy, release or rethrow; it is
  not detected when it is only moved.
- On Arm, a `noreturn` function an exception leaves through must not be `noexcept`, or GCC
  drops its callee-saved saves (`unwind`'s README, Known hazards; checked by
  `noreturn-nothrow` and `cortex_m_propagating_saves`).
- A held `exception_ptr` keeps its exception's memory. A program that collects failures
  without end runs out of memory by them, as with any other object.

## Not supported
- A pointer to an incomplete class caught as a pointer to its base: the type-info of an
  incomplete class has no bases, so only the same type catches.
- Replacing the terminate or unexpected handler:
  `std::terminate` is the platform's panic.
- The constructors of `<stdexcept>`'s classes from a `std::string`, and
  `std::system_error`: an image has no `std::string`.

## Verification
Host tests over hand-written LSDAs check the parser, the personality's decision and the
per-core state. `unwind_frames_qemu` throws and catches real C++ exceptions on kvm-x86_64,
qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and qemu-cortex-m, and compares 91 casts,
`typeid`s and catches with libsupc++'s answers; twelve more images end in their panics.
`throw_lifetime_qemu` holds forty exceptions at once and throws with no memory left, and
`std_errors_qemu` throws each class of `<stdexcept>`. `clock_contract_no_throw_footprint`
keeps the throw and the printer out of an image that never throws. `guides_qemu` boots the
usage guide's example. `cxxabi_lsda_fuzz` replays its seeds. What each test covers is in
`tests/README.md`, the mutations in `tests/mutations.json`.

## Benchmarks
`cxxabi_bench`, in instructions for each operation (`tools/perf/insn.py`, linux-clang, on
which the machine's load has no influence): 143 to allocate, throw, catch and end one
exception without the unwinding, 9,332 for the personality's decision at the last of 32
call sites. In time (`tools/bench/collect.py`, linux-clang, AMD Ryzen 9 5950X under WSL2,
load 0.9, measurement lock held, 2026-12-25), beside the revision before exceptions came
from memory (5be551774): 7.5 ns as before for the first, 520 instead of 495 ns for the
second.
