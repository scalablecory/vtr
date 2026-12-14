# The EHABI runtime's size on Cortex-M

Phase 13j's E5: what a Cortex-M image grows by when it links the exception runtime
(`vtr::unwind`'s EHABI unwinder, `vtr::cxxabi`, `hal/cortex_m`'s register save and
restore), from the link map of the image that throws through it.

- **Observed:** 2026-12-13, tree at the E5 branch (`13j E5` commits), preset
  qemu-cortex-m (devkitARM `arm-none-eabi-g++` 16.1, MinSizeRel: `-Os`, Thumb-2,
  soft-float); sizes do not depend on load.
- **Reproduced:** `tools/check.py build -p qemu-cortex-m unwind_frames`, then
  `map_sizes.py build/qemu-cortex-m/unwind_frames.map libvtr_unwind.a libvtr_cxxabi.a
  unwind_registers` (from the checkout root).

Bytes per object, input sections kept by the link (`unwind_frames.map`):

| Object | .text | .rodata | .data | .bss | .ARM.exidx | .ARM.extab |
|---|---:|---:|---:|---:|---:|---:|
| unwind `ehabi_abi.cpp` (engine, interpreter, pr0-2, `_Unwind_*`) | 3734 | 2 | 0 | 0 | 272 | 0 |
| unwind `image_tables.cpp` | 44 | 0 | 0 | 0 | 8 | 0 |
| cortex_m `unwind_registers.cpp` | 58 | 0 | 0 | 0 | 24 | 0 |
| cxxabi `personality.cpp` (LSDA parser, decision, both entries) | 2678 | 24 | 0 | 0 | 72 | 0 |
| cxxabi `class_walk.cpp` | 1164 | 0 | 176 | 0 | 64 | 0 |
| cxxabi `runtime.cpp` | 868 | 0 | 32 | 0 | 136 | 36 |
| cxxabi `pointer_type_info.cpp` | 460 | 272 | 0 | 0 | 88 | 0 |
| cxxabi `type_info.cpp` | 370 | 878 | 0 | 0 | 224 | 0 |
| cxxabi `std_exceptions.cpp` | 304 | 157 | 80 | 0 | 112 | 12 |
| cxxabi `abi.cpp` (`__cxa_*`, the per-core state) | 296 | 0 | 48 | 848 | 72 | 0 |
| cxxabi `end_cleanup.cpp` | 96 | 0 | 16 | 36 | 16 | 0 |
| cxxabi `bad_cast.cpp` | 64 | 0 | 0 | 0 | 16 | 24 |
| cxxabi `except_table.cpp` | 24 | 0 | 0 | 0 | 8 | 0 |
| **Total** | **10160** | **1333** | **352** | **884** | **1112** | **72** |

So the runtime costs an image about 13.0 KB of flash (code, constants, the tables of its
own functions, and the initial values of `.data`) and 1.2 KB of RAM (`.data` and
`.bss`, most of it the per-core exception pool and caught stack). The unwinder itself is
3.8 KB of code. Nothing of libgcc's unwinder is linked (the weak routines in the
platform runtime are overridden by `vtr::unwind`'s). Before E5 an image linked no
runtime, and the three weak routines in `platforms/mps2-an505/src/runtime.cpp` cost a
few bytes each.

Not counted: what `-fexceptions` adds to the application's own code (its landing pads
and the LSDAs in `.ARM.extab`), which depends on the code and is E6's measurement with
exceptions on tree-wide; and the type-infos of the thrown types.
