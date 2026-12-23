# allocators-windows

Status: experimental (0.1.0). Windows only.

Names: target `vtr::allocators-windows`, include `<vtr/allocators_windows/...>`, namespace
`vtr::alloc`: a backend of `allocators` (decision 0035).

`vtr::alloc::virtual_provider` (`vtr/allocators_windows/virtual_provider.hpp`): the
Windows memory provider, private committed memory with any power-of-two alignment, passing
the provider contract of `allocators`. It is the counterpart of `allocators-hosted`'s
`mmap_provider`. Example: `examples/virtual_example.cpp`.

It is also every Windows program's system page source (decision 0113 item 5): the two
functions `<vtr/allocators/pages.hpp>` declares, `take_system_chunks` and
`give_system_chunks`, over VirtualAlloc2, in the object library
`vtr_allocators_windows_pages`, which `cmake/vtr.cmake` links into every Windows
executable.

Untrusted input: none
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/allocators_windows/virtual_provider.hpp`, `src/virtual_provider.cpp`:
  `virtual_provider`.
- `src/system_chunks.cpp`: the system page source.
- `src/aligned_region.hpp`: aligned address space, for both.

## Ownership, cancellation, allocation

Each `allocate` reserves and commits a region that belongs to the caller until
`deallocate`. Failure is `alloc_error::out_of_memory`, never an exception. A system call
per allocation: meant for coarse regions (pools, arenas), not per-object use. Not
cancellable; single owner.

A region may go back in pieces, each starting on a page. A piece's memory goes back at
once; the addresses stay reserved until the last piece, because Windows releases only
whole allocations. Giving back memory that is not in use panics.

A chunk given back to the system page source is decommitted past its first page and kept
on a reuse list threaded through that page: a pop that read a stale head may still read
its side table (`chunk_heap.hpp`). A take of one chunk serves the list first and commits
the chunk again; when Windows refuses, the take fails and the chunk stays on the list. A
larger run is released. It has no lock of its own: only the system page heap calls it,
under its lock.

## Limits and frames

None of its own: the process's address space and the system's commit limit. A single
request over 2^45 bytes is refused without asking. No coroutines, no frames.

## Known hazards

- **Memory is charged when it is allocated**, not when it is first touched as on Linux: a
  large region that is mostly unused still counts against the commit limit, and is refused
  when it does not fit.
- **A small region takes 64 KiB of addresses**, the granularity of Windows' address space.
- **The system page source keeps the address space of its peak**, and one committed page
  for each chunk on its reuse list.

## Not supported

- Huge pages and giving pages back inside a live run (`paging_provider`). Large pages need
  a privilege an ordinary account lacks, and a decommitted page must be committed again
  before use, which can fail where the contract promises it does not.
- NUMA placement, locked memory.

## Verification

All run on Windows (decision 0210 item 5), in the `windows-clang` preset.

- `allocators_windows_test` (5 cases): the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`); alignments above 64 KiB; a region past
  the commit limit refused; an allocation returned in pieces; a second free, and one off a
  page, panic.
- `allocators_windows_pages_test` (4 cases): a chunk aligned to its size and taken again
  first once given back; the list's order; a larger run aligned and released; the system
  page heap over it growing and giving chunks back. Mutations: `tests/mutations.json`.
- **Not tested**: Windows refusing to commit a chunk taken from the reuse list.

## Benchmarks

`virtual_bench` measures mapping and unmapping. 2026-12-22 on a Ryzen 9 5950X (32 threads)
with Windows 11 build 26300 and the "High performance" power plan; WSL shares the CPU with
Windows, its load was at most 0.26, and Windows' CPU use before each run at most 5.9%.
Median of 5 runs, range in brackets:

- commit 2 MiB, touch every page, release: 284,996 ns (273,423-285,687);
- commit and release 64 KiB, untouched: 5,006 ns (4,989-5,253).
