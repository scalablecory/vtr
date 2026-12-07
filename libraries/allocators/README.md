# allocators

Status: not started (Phase 1 for interfaces and arenas; native provider in Phase 3; heaps and locality in Phase 7).

Composable allocation: a backing-memory provider interface with hosted and native providers,
arenas, slab and size-class allocation, independently managed general-purpose heaps, and
batched remote-return of cross-core frees.

Constraints: no compulsory process-wide heap, explicit failure and alignment contracts,
PMR adapters optional.
