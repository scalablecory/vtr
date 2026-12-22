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
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), kernel
6.18.58.1-microsoft-standard-WSL2, clang 20.1.2 optimized (linux-clang), under the
measurement lock at a 1-minute load average of 0.94 to 0.97, fastest of 5 runs. Reproduce
with `tools/bench/collect.py --preset linux-clang --runs 5 gheap_linux_bench`.

| Benchmark | ns/op |
|---|---|
| 64 bytes, freed without the size | 7.2 |
| 64 bytes, freed with the size | 7.2 |
| 4 KiB, freed without the size | 18.7 |
| 100 KiB, freed without the size | 78.0 |

### Beside other allocators

`gheap_compare` does the same work with the C library's `malloc`, with mimalloc and with
tcmalloc where they are installed (decision 0206), and with this heap hardened, as it ships,
and not. `benchmarks/compare.py` runs it and prints a table a workload; the comments of
`benchmarks/gheap_compare.cpp` say what each does.

2026-12-22, the same machine and build, under the measurement lock at a 1-minute load
average of 0.04 to 4.28, this program included; mimalloc 2.1.2, gperftools' tcmalloc 2.15.
Median of 3 rounds; ~ marks rounds that differ by more than a quarter. Reproduce with
`hal/linux/gheap-linux/benchmarks/compare.py --rounds 3`. Three conditions to read them by:

- Transparent huge pages are on `madvise` here, and only this heap asks for them. That is
  part of its result in `walk` and of its peak in `burst`.
- The others are opened with `dlopen` and this heap is linked in, so their thread-local
  access may cost more.
- The latency of a single call comes in steps of 10 ns, and the clock alone reads 20: the
  p99 rows hardly tell the allocators apart.

Where the heap loses, hardened as it ships:

- Coroutine frames take 13.1 ns, against 9.8 from `default_pool`, 10.0 from glibc, 9.1 from
  mimalloc and 5.1 from tcmalloc. Unhardened they take 6.7.
- 100 KiB takes 80.3 ns, against tcmalloc's 6.5 and mimalloc's 46.5.
- Blocks to 256 bytes on one thread, and `mixed`, take one and a half times to nearly
  twice mimalloc's and tcmalloc's time. glibc is slower than the heap in all of these.
- `exchange`, where threads free each other's blocks, takes three times tcmalloc's time or
  more from 2 threads up (decision 0205, item 3 and Consequences).
- In `burst` it holds the most at the peak, and after an explicit return with a tenth of the
  blocks left it holds 930 MiB, against tcmalloc's 720 and glibc's 838. A block left keeps
  its 64 KiB page. No allocator here gave anything back within 1.5 s by itself while a
  tenth was left; with nothing left, this heap was down to 9 MiB in that time.

| local | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| local 16 B, ns | 7.7 | 4.8 | 8.3 | 4.2 | 4.4 |
| local 64 B, ns | 7.2 | 4.8 | 8.3 | 4.3 | 4.4 |
| local 256 B, ns | 8.0 | 5.7 | 17.6 | 4.3 | 4.4 |
| local 4096 B, ns | 17.4 | 12.2 | 761.2 | 19.0 | 5.8 |
| local 102400 B, ns | 80.3 | 61.5~ | 1910.2 | 46.5 | 6.5 |

| mixed | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| mixed, ns | 10.3 | 7.0 | 19.0 | 6.6 | 6.6 |

| latency | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| allocate p99, ns | 30.0 | 30.0 | 120.0 | 30.0 | 20.0~ |
| allocate p99.9, ns | 50.0 | 40.0 | 320.0 | 50.0 | 30.0 |
| allocate p99.99, ns | 180.0 | 180.0~ | 730.0~ | 250.0 | 140.0~ |
| free p99, ns | 30.0 | 30.0 | 50.0 | 30.0 | 30.0 |
| free p99.9, ns | 40.0 | 30.0 | 110.0~ | 40.0 | 30.0 |
| free p99.99, ns | 220.0 | 130.0~ | 510.0 | 190.0 | 140.0~ |
| the clock alone p99, ns | 20.0 | 20.0 | 20.0 | 20.0 | 20.0 |
| the clock alone p99.9, ns | 20.0 | 20.0 | 20.0 | 20.0 | 20.0 |
| the clock alone p99.99, ns | 20.0~ | 150.0~ | 30.0~ | 160.0~ | 190.0~ |

| handoff | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| handoff to 1, ns | 44.6 | 44.0 | 211.6 | 49.9 | 55.3 |
| handoff to 4, ns | 50.3 | 45.9 | 142.1 | 57.1 | 32.7 |
| handoff to 8, ns | 69.5 | 63.2 | 370.6 | 73.6 | 48.2 |

| exchange | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| exchange, threads: 1, ns | 16.7 | 12.2 | 21.4 | 10.2 | 10.4 |
| exchange, threads: 2, ns | 47.6 | 37.7 | 48.2 | 42.4 | 15.7 |
| exchange, threads: 4, ns | 67.4 | 49.6 | 64.3 | 62.7 | 17.9 |
| exchange, threads: 8, ns | 76.9 | 56.9 | 79.5 | 75.0 | 19.8~ |
| exchange, threads: 16, ns | 179.9 | 128.1 | 212.2 | 174.7 | 58.5 |

| burst | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| asked for, MiB | 1024 | 1024 | 1024 | 1024 | 1024 |
| at the peak, MiB | 1200 | 1200 | 1136 | 1147 | 1144 |
| huge pages at the peak, MiB | 1200 | 1200 | 0 | 0 | 0 |
| a tenth left, MiB | 1200 | 1200 | 1136 | 1147 | 1144 |
| a tenth left, 1.5 s later, MiB | 1200 | 1200 | 1136 | 1147 | 1144 |
| a tenth left, given back, MiB | 930 | 929 | 838 | 1147 | 720 |
| nothing left, 1.5 s later, MiB | 9 | 9 | 838 | 904 | 720 |
| nothing left, given back, MiB | 0 | 0 | 1 | 0 | 46 |

| walk | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| walk, ns | 67.4 | 66.8 | 89.7 | 88.1 | 86.8 |
| dTLB misses a step | 0.763 | 0.763 | 0.958 | 0.955 | 0.951 |
| huge pages, MiB | 68 | 68 | 0 | 0 | 0 |

The misses stay high with every block on a huge page: random reads over plain huge pages
in this guest miss half the time at 64 MiB and nearly always at 1 GiB, where 2 MiB
translations should reach over all of it. So the host probably backs the guest's huge pages
with small ones. That is an inference; the host's side cannot be seen from here.

| frames | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc | default_pool |
|---|---|---|---|---|---|---|
| frames, ns | 13.1 | 6.7 | 10.0 | 9.1 | 5.1 | 9.8 |
