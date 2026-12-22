# gheap-linux

Status: experimental (0.1.0). Decision 0205. Linux only.

Names: target `vtr::gheap-linux`, include `<vtr/gheap/linux.hpp>`, namespace `vtr::gheap`: a
backend of `gheap`.

The general heap of a Linux process: `gheap`'s `system_heap` over the providers of
`allocators-hosted`, with keys from `getrandom`. It replaces neither `malloc` nor the pools:
a program names it where it wants it, and one that does not links nothing of it.

- `general_heap`: a heap a thread, over mappings the kernel is asked to back with
  transparent huge pages; hardened;
- `hugetlb_heap`: the same from the kernel's reserved huge pages first, falling back;
- memory given back waits a second for its next use, then goes to the kernel at a
  `collect()` or a slow path;
- `linux_heap_system<Provider>`: what both are made of, to derive from for other
  `store_options`.

```cpp
using heap = vtr::gheap::general_heap;
void* block = heap::allocate(5000);
heap::deallocate(block);   // on any thread, the size optional
heap::collect();           // at a thread's idle point
heap::give_back();         // all that can go back to the kernel, now
```

Example: `examples/gheap_linux_example.cpp`.

Untrusted input: none
Footprint gate: `gheap-linux_footprint`

## Ownership, cancellation, allocation

As `gheap`: a block belongs to whoever has it, a null pointer says there was no memory, and
misuse panics. A thread's heap goes to the next thread that needs one when it exits; neither
heap is ever destroyed. No entropy from the kernel at the first use panics. A thread that
waits for the lock of what the heaps share yields the CPU.

## Limits and frames

The process's address space and `RLIMIT_AS`. No coroutines, no frames.

## Known hazards

- **A fork during the first call can leave the child without a heap.** The handlers that make
  `fork()` safe with threads are registered in the process's first call here; a child forked
  while another thread is in that call may wait for ever at its own. Allocate once before
  the threads start. A `pthread_atfork` handler registered before that call must not
  allocate from the heap, and the C library's bare fork (with an underscore) runs none.
- **A forked child keeps the other threads' free memory.** The heaps of the threads it does
  not have stay as they were: their blocks can be freed, and nothing allocates from them.
- **Idle threads keep memory.** Without `collect()` a thread that stops allocating keeps
  what others freed to it, and the cache what it holds; nothing runs on its own.
- **A real-time thread can wait for ever.** The heap's lock is a spin that calls
  `sched_yield`, and that gives a `SCHED_FIFO` or `SCHED_RR` thread's CPU only to threads
  of its priority or higher. One that waits for a lower-priority holder on its own CPU
  goes on until the kernel's real-time throttling lets the holder run; with that off (-1
  in `/proc/sys/kernel/sched_rt_runtime_us`), for ever. Such a thread makes its
  allocations and frees before it raises its priority.
- **Huge pages are a request**, as `allocators-hosted` says: `/proc/self/smaps` shows what
  the kernel did.

## Not supported

- Replacing `malloc` or `operator new`; NUMA placement; a heap for each CPU.

## Verification

- `gheap_linux_test` (8 cases): `/proc/self/smaps` shows huge pages behind segments and
  large blocks, whole while blocks come and go and gone once they are; free pages returned
  above a memory target; the one-second delay; threads that come and go; children forked
  while four threads allocate; the reserved-pool heap on whatever pool there is. **Not
  run: a pool with pages in it**, which needs `nr_hugepages` set.
- The heap itself is tested in `libraries/core/gheap`. Mutations: `tests/mutations.json`.

## Benchmarks

`gheap_linux_bench`: an allocation and its free through a thread's own heap, blocks going
out and back in rounds of 64. One thread, so no free is another heap's.
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), clang 20.1.2 optimized
(linux-clang), under the measurement lock at a 1-minute load average of 0.52 to 0.81,
fastest of 5 runs. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 gheap_linux_bench`.

| Benchmark | ns/op |
|---|---|
| 64 bytes, freed without the size | 8.5 |
| 64 bytes, freed with the size | 12.3 |
| 4 KiB, freed without the size | 18.3 |
| 100 KiB, freed without the size | 68.0 |

A free with the size is the slower one: the hardened heap checks the size as well.

### Beside other allocators

`gheap_compare` does the same work with the C library's `malloc`, with mimalloc and with
tcmalloc where they are installed (decision 0206), and with this heap hardened, as it ships,
and not. `benchmarks/compare.py` runs it and prints a table a workload; the comments of
`benchmarks/gheap_compare.cpp` say what each does.
