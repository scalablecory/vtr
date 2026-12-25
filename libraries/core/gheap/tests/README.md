# gheap tests

The evidence behind the Verification summary in `../README.md`. Each suite runs on both
compilers, and what threads share under linux-tsan.

- `gheap_page_test`, `gheap_heap_test`, `gheap_store_test`: every policy and shape, on
  linux-asan and linux-tsan too: blocks whole and apart under random churn, refusals at
  every provider call, the cache, delay and memory target, and who waits for the provider.
- `gheap_retention_test`: the bound on free pages in segments in use, with a clock the
  test drives. It holds after a burst, for each of eight heaps, after an idle hour, while
  pages go back steadily, for a loop that heeds `collect()`'s answer, and for what other
  heaps freed once the owner collects. The provider's calls are counted: at the bound, in
  slow waves, over segments unevenly empty, in a fast swing, in freeing everything, and
  none below the floor or between full and half. A provider that refuses is asked once,
  and over one that never takes pages the heap and the store are smaller. On linux-asan
  and linux-tsan too.
- `gheap_hardening_test`: a panic for each check, by name, from every way to give up a
  block; no link or mark left in a block handed out; and no key drawn twice.
- `gheap_remote_test` and `gheap_system_test`: threads freeing each other's blocks, exits,
  takeover, exiting threads, refusals and whose an address is, under linux-tsan for the
  memory orders.
- `gheap_pages_test`: an array as a heap's pages: the providers' contract, neighbours
  joined again, a wrong or second free, and a heap of 64 MiB that takes the same 40 MiB of
  blocks twelve times.
- `gheap_reentry_test`: the C library allocating in the middle of a thread's first call.
- `gheap_model_test`: every interleaving with up to 3 preemptions of a push against a
  take, a page going back, abandonment and adoption against a free, and the store's lock.
- `gheap_fuzz` and `gheap_fuzz_check_test`: any order of calls on three threads' heaps
  against a model of the live blocks (`../fuzz/live_ranges.hpp`), and a refusal at each
  request.
- `gheap_page_footprint` and `gheap_heap_footprint` (`gheap_page_probe.cpp`,
  `gheap_heap_probe.cpp`): both compilers, six no-OS presets: on one core or unhardened no
  larger than by hand, and no atomic instruction on one core.
- `recording_provider.hpp` and `heap_fixture.hpp`: the provider, clock and heaps they
  share.
- `mutations.json`: the mutations (`tools/mutate.py --spec`), each killed but two whose
  entries say why nothing can.
