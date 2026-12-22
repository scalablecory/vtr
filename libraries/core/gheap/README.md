# gheap

Status: experimental (0.1.0). Decision 0205.

Names: target `vtr::gheap`, include `<vtr/gheap/...>`, namespace `vtr::gheap`.

The general heap's foundation: the descriptor of one page of equal blocks. **It is not a
heap yet**: nothing here chooses a size class, takes memory from a provider, or finds a
block's page from its address. What is here is the part whose cost every later part
inherits, held to hand-written size where a build selects nothing.

- a page its owner allocates from, and any heap frees to;
- on one core, no atomic instruction, no remote list and no owner check;
- free-list links encoded with a key of the page's own by default, and not at all with
  `no_hardening`.

API: `vtr/gheap/page.hpp` (`block_page<Sync, Hardening>`, the policies `hardened` and
`no_hardening`, `build_sync`, `heap_id<Sync>`).

```cpp
using page = vtr::gheap::block_page<>;           // this build's policy, hardened
page descriptor(64, 1024, vtr::gheap::hardened::page_key(key)); // key: from entropy
void* block = descriptor.allocate(blocks);       // nullptr when all 1024 are out
descriptor.deallocate(block, owner, self);       // any heap; owner is the page's
```

Example: `examples/gheap_example.cpp` (the owner's frees served first, then another heap's).

Untrusted input: none
Footprint gate: `gheap_page_footprint`

## Files

- `include/vtr/gheap/page.hpp`: `block_page` and its policies; the header's comment has the
  lists and their memory orders.
- `tests/gheap_page_probe.cpp`: the footprint gate's object, each operation beside the same
  one written by hand.

## Ownership, cancellation, allocation

A page owns no memory: the caller passes the blocks' address to `allocate` and keeps them
alive while any is out. A block is the caller's from `allocate` to `deallocate`, which
writes a link in its first bytes. `allocate`, `used` and construction belong to the owning
heap's thread or core; `deallocate` may be called from any, with the owner's id and the
caller's. Nothing allocates, waits or throws: an exhausted page answers with a null
pointer. A block size that cannot hold an aligned link panics.

## Limits and frames

A descriptor is 32 bytes on a 64-bit target and 24 on a 32-bit one, plus a pointer's size
for a key and as much for a remote list where they are selected. Sizes and counts are 32
bits. No coroutines, no frames.

## Known hazards

- **Misuse is not detected.** `hardened` only encodes links: a double free, a pointer from
  elsewhere or a write to a freed block corrupts the page's lists.
- **Remote frees wait for the owner.** Blocks other heaps freed count as used, and are
  served again only once the owner's own lists are empty.
- **Not safe from an interrupt handler**: one that allocates or frees on the core it
  interrupted corrupts the lists, whatever the policy.

## Not supported

- Everything of a heap: segments, size classes, large blocks, a chain of remote frees
  handed over at once, adoption, returning memory, statistics.
- The hardened policy's checks (double free, foreign pointers, canaries).

## Verification

- `gheap_page_test` (6 cases; also under linux-asan and linux-tsan): every block served
  once a round in each build shape, freed by the owner and by another heap; used counts;
  encoded links; refused block sizes; three threads freeing 22,500 blocks to a page while
  its owner allocates.
- `gheap_page_footprint`, at -O2 on both compilers and on kvm-x86_64, kvm-x86_64-1core,
  qemu-aarch64, qemu-aarch64-kernel and qemu-cortex-m: a single-core unhardened page and
  its two operations are no larger than the same written by hand, a key and a remote list
  add one word each and only where selected, and no single-core function has an atomic
  instruction. On RV32 it does not run: the tool does not know that target's atomic
  instructions.
- `gheap_footprint`: the example links no other library's code.
- Mutations: `tests/mutations.json`, with each cost the gate refuses planted.

## Benchmarks

`gheap_bench`: one allocation and its free, blocks going out and back in rounds of 64.
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), clang 20.1.2 optimized
(linux-clang), under the measurement lock at a 1-minute load average of 0.26 to 0.37,
fastest of 5 runs. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 gheap_bench`.

| Benchmark | ns/op |
|---|---|
| one core, no hardening | 1.5 |
| one core, hardened | 1.8 |
| concurrent, hardened, freed by the owner | 1.9 |
| concurrent, hardened, freed by another heap (one thread, so no contention) | 4.0 |
