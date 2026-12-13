# 0014: Allocation API (first cut)

- Status: accepted (heap topology deferred to phase 7)
- Date: 2026-12-06
- Phase: 1
- Governs: `libraries/core/allocators/`

## Decision
- `memory_provider` concept: `allocate(size, align) -> expected<span, alloc_error>`,
  `deallocate(span, align)`, `page_size()`. Providers hand out regions, not objects.
  Implementations: `span_provider` (portable), `mmap_provider` (`allocators-hosted`),
  the native UEFI provider (platform), `sim::faulty_provider` (fault injection). One
  contract suite (`vtr/allocators/testing/provider_contract.hpp`).
- `arena`: bump allocation with mark/rewind.
- `heap`: a runtime interface (virtual, no RTTI needed) for caller-chosen independent
  heaps; `free_list_heap` (first fit, address-ordered coalescing) is the first
  implementation. There is no process-wide heap.
- Alignment above 16 bytes comes from providers or pools, not heaps.

## Consequences
The native platform builds its frame allocator and boot-time structures from a
`free_list_heap` over a provider region. A faster heap is phase 7 work behind the same
interface.
