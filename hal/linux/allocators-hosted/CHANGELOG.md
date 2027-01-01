# Changelog: allocators-hosted

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `cool_system_pages`, by which the system page heap gives the memory of free pages
  back while others of their chunk are in use.
- Known hazards (README): A server that falls quiet has no transparent huge pages left;
  A program whose memory is locked (`mlockall`) gets nothing back while it is quiet.
- Any thread may call either provider: what they count is atomic. Two heaps over one, as a
  heap with options of its own makes, raced on it.
Usage guide unchanged: it shows one provider in one thread.
- A usage guide (`USAGE.md`), and an example that gives memory back and keeps the addresses.
- The system page source is the archive `vtr::system-pages`, which `vtr::allocators` links.
  The object library `vtr_allocators_hosted_pages` is gone: a program that linked it links
  `vtr::allocators` alone.
- `mmap_provider` is a `paging_provider` (decision 0205 item 11): `page_sizes`,
  `allocate_huge` (transparent huge pages, `MADV_HUGEPAGE`) and `decommit`
  (`MADV_DONTNEED`). New `hugetlb_provider`, which asks the reserved pool first
  (`MAP_HUGETLB`) and falls back. Both in `src/mmap_huge.cpp`, an object of its own, so a
  program that only maps links none of it. A provider reads the transparent-page setting
  once, at its first huge request or `page_sizes`.
- Known hazards (README): A transparent huge page is a request;
  The reserved pool can kill a forked child.
- The hosted system page source (decision 0113 item 5): `take_system_chunks` and
  `give_system_chunks` over mmap (`src/system_chunks.cpp`, the object library
  `vtr_allocators_hosted_pages`, which `cmake/vtr.cmake` links into every hosted
  executable). A chunk given back is released (`MADV_DONTNEED`) but stays mapped, for
  reuse; larger runs are unmapped. `allocators_hosted_pages_test`.
- Known hazards (README): the system page source keeps the address space of its peak.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `hal/linux/` (decision 0025).
- Known hazards (README): a system call per allocation.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
