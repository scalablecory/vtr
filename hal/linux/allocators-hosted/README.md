# allocators-hosted

Status: preview (0.4.0). Linux only.

Names: target `vtr::allocators-hosted`, include `<vtr/allocators_hosted/...>`, namespace
`vtr::alloc`: a backend of `allocators` (decision 0035).

`vtr::alloc::mmap_provider` (`vtr/allocators_hosted/mmap_provider.hpp`): the Linux memory
provider, anonymous private mappings with any power-of-two alignment, passing the provider
contract of `allocators`. It is the hosted counterpart of the span provider a bare-metal
platform builds from the firmware memory map. Separate from `allocators` so freestanding
consumers never link OS code. [USAGE.md](USAGE.md) shows it in use.

It is a `paging_provider` too (`<vtr/allocators/paging.hpp>`, decision 0205 item 11): it
gives pages back inside a live run (`MADV_DONTNEED`) and asks for transparent huge pages
(`MADV_HUGEPAGE`). `hugetlb_provider`, a type of its own because the administrator must
set the pages aside, takes 2 MiB and 1 GiB pages from the kernel's reserved pool
(`MAP_HUGETLB`) and falls back to the same.

It is also every hosted program's system page source (decision 0113 item 5): the three
functions `<vtr/allocators/pages.hpp>` declares, `take_system_chunks`,
`give_system_chunks` and `cool_system_pages`, over mmap, in the archive
`vtr::system-pages`, which `vtr::allocators` links in a hosted build (allocators' README
says how a program replaces it). The system page heap takes its chunks there (but under a
sanitizer: `VTR_ALLOC_SANITIZERS_TAKE_NEW`).

Untrusted input: none
Footprint gate: `allocators-hosted_footprint`

## Files

- `include/vtr/allocators_hosted/mmap_provider.hpp`, `src/mmap_provider.cpp`:
  `mmap_provider` and `hugetlb_provider`.
- `src/mmap_huge.cpp`: their page sizes (read from `/sys`), huge requests and decommit; an
  object of its own, so a program that only maps links none of it.
- `src/system_chunks.cpp`: the system page source (`vtr::system-pages`).

## Ownership, cancellation, allocation

Each `allocate` maps a region (over-mapping and trimming for alignments above the page
size) that belongs to the caller until `deallocate` unmaps it; the provider only counts
mapped bytes. Failure is `alloc_error::out_of_memory`, never an exception. A system
call per allocation: meant for coarse regions (pools, arenas), not per-object use. Not
cancellable; single owner.

`allocate_huge` never fails for want of huge pages: it gives the memory aligned as asked
for and says in `backed_run::page_bytes` what it arranged. A run from the reserved pool is
reserved whole when it is mapped, and goes back to the pool at `deallocate`. `decommit`
returns false when the kernel refuses (locked memory, part of a reserved page).

The system page source maps each chunk (over-mapped by its alignment and trimmed) and
answers a refusal of the kernel with a null pointer. A chunk given back is released to
the kernel (`MADV_DONTNEED` past its first page) but stays mapped on a reuse list
threaded through its first bytes, which a take of one chunk serves first: a pop that read
a stale head may still read its side table (`chunk_heap.hpp`). A larger run is unmapped.
It has no lock of its own: only the system page heap calls it, under its lock.
`cool_system_pages` (`MADV_DONTNEED`) takes the memory of free pages whose chunk stays. A
run of 64 KiB with five pages in use costs 2.4 us, and five page faults when it is used
again, 7.5 us (2027-01-01, Ryzen 9 5950X under WSL2, shared).

## Limits and frames

None of its own: the process's address space and `RLIMIT_AS`. No coroutines, no frames.

## Known hazards

- **A system call per allocation.** Each `allocate` maps and each `deallocate` unmaps;
  used per object it is slow and fragments the address space. Use it for coarse regions
  (pools, arenas).
- **The system page source keeps the address space of its peak**: chunks given back are
  released but stay mapped, so a process's mapped size is its peak in chunks, while its
  resident size follows what it holds.
- **A server that falls quiet has no transparent huge pages left.** The page source asks
  for none, so this is about a system that gives them to everybody (`enabled` is
  `always`): what the system page heap cools breaks the huge page that it lies in. A busy
  one cools nothing and keeps them. `VmRSS` falls at once, but the kernel has the memory
  only when it splits that page, and its `khugepaged` may fill cold parts again.
- **A program whose memory is locked (`mlockall`) gets nothing back while it is quiet**:
  the kernel refuses to take locked pages, and the system page heap asks all the same.
- **A transparent huge page is a request.** `page_bytes` says what the kernel was asked
  for; short of free 2 MiB blocks it uses base pages (`/proc/self/smaps`, `AnonHugePages`,
  shows which), and decommitting part of one breaks it.
- **The reserved pool can kill a forked child**: its first write to a private reserved
  page needs a page of its own, which the child's mapping did not reserve, and an empty
  pool answers with SIGBUS. So can a hugetlb cgroup limit below what was mapped.

## Not supported

- NUMA placement, locked (`mlock`) memory.
- Platforms other than Linux.

## Verification

- `tests/mmap_provider_test.cpp`: the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`), large alignments, and threads that share
  a provider.
- `allocators_hosted_huge_test` (11 cases): both providers against the provider and paging
  contracts on the running kernel; decommitted pages gone from the resident set; the
  requests made with transparent huge pages on, off and refused, that setting read once a
  provider, and with a reserved pool full, short and empty, over a scripted kernel (the
  linker's `--wrap`); and the advice on a huge request's mapping as `/proc/self/smaps`
  shows it, a case skipped where that file does not show the test's own (qemu's user
  mode). **Not run: a real reserved pool's success path**, which needs a machine with
  `nr_hugepages` set.
- `allocators_hosted_pages_test` (four cases a build): a chunk aligned to its size, still
  mapped and released once given back and taken again first; cooled pages that have no
  memory until they are written to; a larger run aligned and
  unmapped; refusals; the system page heap over it growing and giving chunks back (under a
  sanitizer that keeps `::operator new`: a run is an aligned allocation of its own).
  Mutations: `tests/mutations.json`.

## Benchmarks

Mapping is lazy, so the first touch of each page is the cost. 2026-12-24, AMD Ryzen 9
5950X (32 hardware threads, not pinned), kernel 6.18.58.1-microsoft-standard-WSL2, clang
20.1.2 optimized (linux-clang), under the measurement lock at a 1-minute load average of
0.94 to 1.10, fastest of 5 runs. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 mmap_bench`.

| Benchmark | ns/op |
|---|---|
| map 2 MiB, touch every page, unmap | 697170 (1.4 µs a page) |
| map and unmap 64 KiB, untouched | 3952 |
