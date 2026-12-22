# malloc-shim

Status: experimental (0.1.0). Decision 0205. Linux with glibc only.

Names: target `vtr::malloc-shim`, include `<vtr/malloc_shim/malloc_shim.hpp>`, namespace
`vtr::malloc_shim`.

The C library's allocation functions over the general heap (`gheap-linux`), so that
programs nobody wrote for the heap can test it and be measured over it. It is a test and
benchmark vehicle: nothing in the tree links it, and a program gets it only by naming it.

- `malloc`, `free`, `calloc`, `realloc`, `reallocarray`, `posix_memalign`,
  `aligned_alloc`, `memalign`, `valloc`, `pvalloc`, `malloc_usable_size`, `malloc_trim`,
  and C23's `free_sized` and `free_aligned_sized`; `operator new` and `delete` reach it
  through the C++ runtime;
- odd arguments get glibc 2.39's answers and `errno`;
- a block the C library's own `malloc` gave out goes back to it;
- `fork()` in a program with threads leaves the child a heap that works.

```sh
LD_PRELOAD=build/linux-clang/vtr/malloc-shim/vtr_malloc_shim_preload.so program
```

Or link `vtr::malloc-shim`. Then `vtr::malloc_shim::owns(block)` says whether a block is
the heap's, and `vtr::malloc_shim::stats()` what the heap holds.

Example: `examples/malloc_shim_example.cpp`.

Untrusted input: none
Footprint gate: `malloc-shim_footprint`

## Files

- `include/vtr/malloc_shim/malloc_shim.hpp`: what a program linked with it may ask.
- `src/malloc_shim.cpp`: the C functions.

## Ownership, cancellation, allocation

As the C library's, and a block belongs to whoever has it. Memory comes from the kernel by
`mmap`, and the first allocation takes the heap's keys from `getrandom`: with no entropy
it panics.

## Limits and frames

The process's address space and `RLIMIT_AS`. No coroutines, no frames.

## Known hazards

- **A block freed twice ends the program**, as does one freed at an address inside it or
  with a wrong size, or written to after its free: the heap is the hardened one, and it
  panics where glibc might have gone on.
- **A forked child keeps the other threads' free memory.** The heaps of the threads it
  does not have stay as they were: their blocks can be freed, and nothing allocates from
  them.
- **A program's memory comes in large pieces**, 2 MiB at least for each thread that
  allocates, backed by huge pages where the kernel gives them; and `calloc` writes to all
  of a large block, whose pages the C library would have left to the kernel to clear.

## Not supported

- Another C library than glibc; a statically linked program.
- A sanitizer's build: its runtime is the `malloc` there. Only `malloc_shim_functions_test`
  runs in one.
- The C library's other calls about its heap (tuning, statistics) still speak of its own,
  unused one.
- The C library's bare fork (with an underscore), which runs no handlers, in a program with
  threads.

## Verification

- `malloc_shim_test` (13 cases) links the shim: whose blocks are whose, a thread whose
  first allocation comes from inside the C library, sizes, alignments and `errno`, blocks
  of the C library's own `malloc`, one right behind a block of the heap's among them,
  misuse, and children forked while four threads allocate.
- `malloc_shim_functions_test` (3 cases): the same functions under other names, beside the
  program's own `malloc`, so that linux-asan and linux-tsan watch them.
- `malloc_shim_programs` preloads it under real programs and compares each with a run
  without it: Python with threads and a fork, a parallel `sort`, `xz` with threads,
  `perl`, `git log`, `g++` compiling, and `coro_test`, `executor_test`,
  `gheap_system_test`, `http_pipeline_test`, `http_test` and `json_fields_test`.
- Mutations: `tests/mutations.json`; those of the fork handlers are in `gheap` and
  `gheap-linux`.

## Benchmarks

`malloc_shim_bench`: a `malloc` and its `free` through the C names, in rounds of 64.
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), kernel
6.18.58.1-microsoft-standard-WSL2, clang 20.1.2 optimized (linux-clang), under the
measurement lock at a 1-minute load average of 0.94 to 0.97, fastest of 5 runs. Reproduce
with `tools/bench/collect.py --preset linux-clang --runs 5 malloc_shim_bench`.

| Benchmark | ns/op |
|---|---|
| 64 bytes | 9.3 |
| 4 KiB | 19.5 |
| 100 KiB | 81.4 |

Measured before `free` compared an address with its large block's end, which adds three
instructions to the 207 of a 64-byte block's round trip (`tools/perf/insn.py`). The heap
under it, beside other allocators, is measured in `hal/linux/gheap-linux`.
