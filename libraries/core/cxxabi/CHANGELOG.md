# Changelog: cxxabi

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- An LSDA action's displacement is summed with its offset in unsigned arithmetic, so a sum
  that overflows the signed integer is refused as `truncated` (`walk_actions`,
  `lsda.hpp`). Usage guide unchanged: the guide's example throws and catches without
  hand-built LSDA tables.
- An exception that nobody catches is printed with its type and text before the panic, on
  every vtr platform but `rp2350-gpsdo-hat`, which has no console (`uncaught.hpp`,
  decision 0257 item 20).
- A usage guide (`USAGE.md`) with an example that an image boots (`cxxabi_image.cpp`,
  `guides_qemu`).
- `<stdexcept>` in an image (decision 0257 items 16 and 17): `std::runtime_error`,
  `std::logic_error` and their seven children, from a `const char*`. A literal's text
  takes no memory. When a copied one finds none, the exception is thrown with a text that
  says so. An image's linker script defines `__rodata_start` and `__rodata_end`.
- **An exception that finds no slot, or is larger than one, comes from memory** (decision
  0257 item 18). A core's first exception lies in a static slot; further ones, and those
  over 64 bytes, in a piece of the platform's memory (`vtr_exception_take`,
  `vtr_exception_give`); the other three slots are for a throw when that has none left.
  The fifth held exception, a large one and the ninth handler inside another no longer
  panic; only a throw with neither memory nor a slot does. `caught_stack` is
  `caught_list`, linked through the records; `basic_core_state`, `basic_exception_pool`,
  `configured_core_state` and the five-slot test runtime are gone. New hazard: a held
  `exception_ptr` keeps its exception's memory.
- Optional `slot_of_exception` says where a live exception lies (a dependent's: where its
  primary does), without changing runtime state or the default throw path.

- `std::nested_exception` (decision 0107 item 8): `std::throw_with_nested` and
  `std::rethrow_if_nested` work in images; no longer listed as not supported.
- New, experimental: the C++ runtime of decision 0096 item 2 for the no-OS images of
  x86-64, AArch64 and RV32. A bounded LSDA parser, the personality's decision and
  `__gxx_personality_v0`, the `__cxa_*` layer, `std::exception_ptr` with dependent
  exceptions, the standard exception classes' out-of-line members, and catch matching
  for classes with no base or a single public base; a per-core pool of four exceptions
  and caught stack of eight, without heap, atomics or thread-local storage.
- `cxxabi_lsda_fuzz` with compiler-emitted and hand-written seeds (`fuzz/seeds.py`).
- RTTI (13j's E4b): `__vmi_class_type_info` (multiple, virtual, private and ambiguous
  bases), the fundamental, pointer, pointer-to-member, function, enum and array
  type-infos and the fundamental type-info objects, catch by pointer with its
  conversions, `__dynamic_cast`, `__cxa_bad_cast` and `__cxa_bad_typeid`; a bounded
  class-hierarchy walk that panics on malformed type-info. `begin_catch` returns
  `std::optional<void*>`: a thrown null pointer is caught, not taken for a full stack.
- `vtr/cxxabi/testing/rtti_*.hpp`: the RTTI case table and the hosted ABI's answers to
  it, which `cxxabi_rtti_test` regenerates and the no-OS images check.
- No-OS builds define `__GXX_MERGED_TYPEINFO_NAMES=1` (`vtr_profile`), so
  `std::type_info` comparison needs no `strcmp`.
- The Arm EHABI (13j's E5) for the no-OS Cortex-M builds: `__gxx_personality_v0` takes
  the EHABI's state and control block and maps it onto the same decision
  (`ehabi_actions`); `__cxa_end_cleanup` and its per-core stack of running cleanups; the
  LSDA's TARGET2 type entries; `std::type_info::__equal` and `before` out of line where
  the toolchain sets `__GXX_TYPEINFO_EQUALITY_INLINE` to 0.
- Every image links the runtime (13j's E6): `vtr_profile` no longer builds
  `-fno-exceptions -fno-rtti`, and no file of this library sets its own flags.
  `__cxa_throw_bad_array_new_length` is defined (an array `new` refers to it).
  `__cxa_call_terminate` and `unhandled` carry the `noreturn-nothrow` lint's marker.
