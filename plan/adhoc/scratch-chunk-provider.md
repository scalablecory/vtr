# Scratch: 12g "Pools draw pages on demand" (a), chunk providers that free what they give

Working note for the worker branch; removed before the report.

1. `span_provider` gains a chunk size and a free list threaded through freed chunks;
   `region_provider<N>` stays a set of them (the platforms' `memory_provider` alias is
   unchanged). Allocations round up to whole chunks; a single chunk comes from the free
   list first; a run comes from the bump; a run goes back as single chunks; a free that
   ends at the bump lowers it (and takes adjacent free chunks off the list head).
2. `provider_contract` gains a free out of order and a run returned as single chunks.
3. 0113 item 2 records the choice; README, CHANGELOG; the plan tick.
4. Footprint diff on hello_minimal and hello_web, kvm-x86_64 and qemu-aarch64; Cortex-M
   and RV32 builds; mutation entries; gate; `hello_web_qemu`.
