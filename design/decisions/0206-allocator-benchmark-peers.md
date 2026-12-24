# 0206: The allocators the general heap is measured against

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13i
- Governs: `hal/linux/gheap-linux/`

## Context

A heap's numbers mean little alone: 13i asks for them beside the C library's malloc,
mimalloc and tcmalloc, on one machine and on one day. The last two are third-party code,
which `plan/rules.md` ("External test evidence", item 2) lets in only as development tools
with a record. The heap itself is written from scratch (`research/general-purpose-allocator.md`,
5.3).

## Alternatives

1. Build the peers' newest releases from source into `~/.local/opt`, pinned by commit. The
   numbers are the peers' best, at the price of a fetch and a build on every machine that
   measures, for a comparison made a few times.
2. Preload each peer under a program that calls `malloc`. Ours would need its own shim to be
   measured the same way, and the harness's own allocations would be in the numbers.
3. The distribution's packages, opened at run time. They are what a program on this system
   gets, and lag the newest release.

## Decision

- **1. The peers are the distribution's packages**: on Ubuntu 24.04 `libmimalloc2.0`
  (2.1.2, MIT) and `libtcmalloc-minimal4t64` (gperftools 2.15, BSD-3-Clause). The version
  measured is written beside the numbers. Nothing fetches them; whoever measures installs
  them with the package manager.
- **2. Nothing links or needs them.** `gheap_compare` looks for them with `dlopen` when it
  runs. One that is missing is said to be missing and has no column; the program and its
  smoke test pass without either.
- **3. Every allocator is measured the same way**: one program, one set of flags, one
  indirect call for each operation, a process of its own for each allocator and workload,
  and blocks aligned to 16 as `malloc`'s are. Ours has two columns, as it ships (hardened)
  and with `no_hardening`, since the peers' packages are built without such checks.
- **4. A result we lose is published like one we win**, in the same table.

## Consequences

- The numbers say nothing of the peers' newer releases (mimalloc 3, Google's own tcmalloc),
  which may do better.
- An indirect call hides what our templates gain where the size is a constant, and what a
  program gains whose compiler inlines our fast path.

## Evidence

The tables in `hal/linux/gheap-linux/README.md`.
