# gheap-linux

Status: experimental (0.1.0). Decision 0205. Linux only.

Names: target `vtr::gheap-linux`, include `<vtr/gheap/linux.hpp>`, namespace `vtr::gheap`:
a backend of `gheap`.

The general heap of a Linux process: `gheap`'s `system_heap` over the providers of
`allocators-hosted`, with keys from `getrandom`. It replaces neither `malloc` nor the
pools: a program names it where it wants it, and one that does not links nothing of it.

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
heap::collect();           // when a thread is idle; says when to call again
heap::give_back();         // all that can go back to the kernel, now
```

API: `vtr/gheap/linux.hpp`. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none
Footprint gate: `gheap-linux_footprint`

## Ownership, cancellation, allocation

As `gheap`: a block belongs to whoever has it, a program without memory ends, and misuse
panics. A thread's heap goes to the next thread that needs one when it exits;
neither heap is ever destroyed. No entropy from the kernel at the first use panics. A
thread that waits for the lock of what the heaps share yields the CPU.

## Limits and frames

The process's address space and `RLIMIT_AS`. No coroutines, no frames.

## Known hazards

- **A fork during the first call can leave the child without a heap.** The handlers that
  make `fork()` safe with threads are registered in the process's first call here; a child
  forked while another thread is in that call may wait for ever at its own. Allocate once
  before the threads start. A `pthread_atfork` handler registered before that call must
  not allocate from the heap, and the C library's bare fork (with an underscore) runs
  none.
- **A forked child keeps the other threads' free memory.** The heaps of the threads it
  does not have stay as they were: their blocks can be freed, and nothing allocates from
  them.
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

- `gheap_linux_test` (10 cases): `/proc/self/smaps` shows every mapping of segments and
  large blocks advised to take huge pages (`hg`), what huge pages the kernel gave staying
  whole while more of the heap is used than free, and gone once its blocks are (how many
  it gives depends on the machine's free memory, so no count is asserted); no page of a
  segment returned, and none of its huge pages split, in 30,000 steps of a steady load;
  free pages returned above a memory target; the one-second delay; threads that come and
  go; children forked while four threads allocate; the end without memory; the
  reserved-pool heap on whatever pool there is. The three cases that need what `smaps`
  counts skip where it says nothing of a mapping of the test's own (qemu's user mode).
  **Not run: a pool with pages in it**, which needs `nr_hugepages` set.
- The heap itself is tested in `libraries/core/gheap`. Mutations: `tests/mutations.json`.

## Benchmarks

`gheap_linux_bench`: an allocation and its free through a thread's own heap, blocks going
out and back in rounds of 64. One thread, so no free is another heap's.
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), kernel
6.18.58.1-microsoft-standard-WSL2, clang 20.1.2 optimized (linux-clang), under the
measurement lock at a 1-minute load average of 0.96 to 0.99, fastest of 5 runs. Reproduce
with `tools/bench/collect.py --preset linux-clang --runs 5 gheap_linux_bench`.

| Benchmark | ns/op |
|---|---|
| 64 bytes, freed without the size | 4.7 |
| 64 bytes, freed with the size | 5.5 |
| 4 KiB, freed without the size | 17.4 |
| 100 KiB, freed without the size | 79.6 |

### Memory back to Linux

The guide's game server closes a dungeon of 300,000 blocks of 100 to 2,000 bytes, 3,000 in
each tick of 16 ms: `examples/gheap_linux_first.cpp` on this heap, with a `collect()` in
each tick, and `examples/gheap_linux_malloc.cpp` on glibc 2.39's `malloc`, with a
`malloc_trim(0)` at the end. 2026-12-24, the machine and build above, under the
measurement lock at a 1-minute load average of 0.42 to 0.97; medians of 5 runs, with the
range of the times. MiB are what Linux counts as resident. The table is from before the two
programs reserved their vectors' room, when `gheap_linux_first` printed 392 and 42 for what
the heap holds; it prints 374 and 34 now.

| | full | closed | after the trim | longest tick | the trim |
|---|---:|---:|---:|---:|---:|
| this heap | 389 | 39 | | 0.15 ms (0.11 to 0.21) | |
| `malloc` | 338 | 338 | 34 | 0.27 ms (0.24 to 0.28) | 21 ms (18 to 42) |
| `malloc`, `glibc.malloc.hugetlb=1` | 340 | 341 | 36 | 0.20 ms (0.20 to 0.22) | 1 ms |

`glibc.malloc.hugetlb=1` in `GLIBC_TUNABLES` (glibc 2.35) makes `malloc` ask for
transparent huge pages. It also changes glibc's column in the tables below, which are
without it. `gheap_compare` on 2026-12-24, median of 3 rounds: with the setting 4 KiB took
19.2 ns and not 820.7, and `walk` 68.0 ns and not 88.5 (this heap: 17.9 and 65.8). 100 KiB
stayed at 2.0 us.

### Beside other allocators

`gheap_compare` does the same work with the C library's `malloc`, with mimalloc and with
tcmalloc where they are installed (decision 0206), and with this heap hardened, as it
ships, and not. `benchmarks/compare.py` runs it and prints a table a workload; the
comments of `benchmarks/gheap_compare.cpp` say what each does.

2026-12-22, the same machine and build, under the measurement lock at a 1-minute load
average of 0.74 to 4.76, this program included; mimalloc 2.1.2, gperftools' tcmalloc 2.15.
Median of 3 rounds; ~ marks rounds that differ by more than a quarter. Reproduce with
`hal/linux/gheap-linux/benchmarks/compare.py --rounds 3`. Three conditions to read them
by:

- Transparent huge pages are on `madvise` here, and only this heap asks for them. That is
  part of its result in `walk` and of its peak in `burst`.
- The others are opened with `dlopen` and this heap is linked in, so their thread-local
  access may cost more.
- The latency of a single call comes in steps of 10 ns, and the clock alone reads 20: the
  p99 rows hardly tell the allocators apart.

Where the heap loses, hardened as it ships:

- 100 KiB takes 80.0 ns, against tcmalloc's 6.6 and mimalloc's 44.1.
- Blocks to 256 bytes on one thread, and `mixed`, take about a third to a half longer than
  with mimalloc and tcmalloc. glibc is slower than the heap in all of these.
- Coroutine frames take 9.3 ns, against 5.2 from tcmalloc. `default_pool` takes 10.4,
  glibc 10.1 and mimalloc 9.4.
- `exchange`, where threads free each other's blocks, takes three times tcmalloc's time or
  more from 2 threads up (decision 0205, item 3 and Consequences), and `handoff` to 4 and
  8 threads takes longer than with tcmalloc too. The row for 8 is noisy: in 9 more rounds
  of this heap minutes before, the median was 70.0 ns and the slowest 94.0.
- In `burst` it holds the most at the peak, and after an explicit return with a tenth of
  the blocks left it holds 930 MiB, against tcmalloc's 718 and glibc's 838. A block left
  keeps its 64 KiB page. No allocator here gave anything back within 1.5 s by itself while
  a tenth was left; with nothing left, this heap was down to 9 MiB in that time.

| local | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| local 16 B, ns | 6.3 | 4.3 | 8.7 | 4.1 | 4.3~ |
| local 64 B, ns | 5.6 | 4.3 | 8.8 | 4.3 | 4.3 |
| local 256 B, ns | 5.7~ | 4.3 | 17.9 | 4.2 | 4.3 |
| local 4096 B, ns | 17.3 | 12.7 | 778.9 | 18.8 | 6.1 |
| local 102400 B, ns | 80.0 | 64.5 | 1948.9 | 44.1 | 6.6 |

| mixed | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| mixed, ns | 9.1 | 6.9 | 19.5 | 6.7 | 6.7 |

| latency | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| allocate p99, ns | 30.0 | 30.0 | 130.0 | 30.0 | 30.0 |
| allocate p99.9, ns | 50.0 | 50.0 | 330.0 | 50.0 | 30.0~ |
| allocate p99.99, ns | 180.0 | 210.0~ | 720.0 | 240.0 | 150.0~ |
| free p99, ns | 30.0 | 30.0 | 50.0 | 30.0 | 30.0 |
| free p99.9, ns | 40.0 | 30.0~ | 90.0~ | 40.0 | 40.0 |
| free p99.99, ns | 210.0 | 180.0~ | 490.0 | 180.0 | 160.0~ |
| the clock alone p99, ns | 20.0 | 20.0 | 20.0 | 20.0 | 20.0 |
| the clock alone p99.9, ns | 20.0 | 20.0 | 20.0 | 20.0 | 20.0 |
| the clock alone p99.99, ns | 20.0 | 100.0~ | 20.0~ | 170.0 | 190.0~ |

| handoff | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| handoff to 1, ns | 44.0 | 44.0 | 213.4 | 50.5 | 56.0 |
| handoff to 4, ns | 51.5 | 47.3 | 147.1 | 56.6 | 32.5 |
| handoff to 8, ns | 86.5~ | 63.8 | 365.3 | 73.3~ | 50.0 |

| exchange | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| exchange, threads: 1, ns | 13.7 | 10.4 | 21.9 | 10.1 | 10.4 |
| exchange, threads: 2, ns | 46.7 | 35.1 | 49.1 | 42.7 | 15.8 |
| exchange, threads: 4, ns | 66.4 | 49.3 | 66.0 | 62.1 | 17.9 |
| exchange, threads: 8, ns | 76.8 | 56.6 | 82.3 | 74.6 | 19.7 |
| exchange, threads: 16, ns | 181.2 | 133.6 | 220.8 | 175.6 | 58.3 |

| burst | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| asked for, MiB | 1024 | 1024 | 1024 | 1024 | 1024 |
| at the peak, MiB | 1200 | 1200 | 1136 | 1147 | 1142 |
| huge pages at the peak, MiB | 1200 | 1200 | 0 | 0 | 0 |
| a tenth left, MiB | 1200 | 1200 | 1136 | 1147 | 1142 |
| a tenth left, 1.5 s later, MiB | 1200 | 1200 | 1136 | 1147 | 1142 |
| a tenth left, given back, MiB | 930 | 929 | 838 | 1147 | 718 |
| nothing left, 1.5 s later, MiB | 9 | 9 | 838 | 904 | 718 |
| nothing left, given back, MiB | 0 | 0 | 1 | 0 | 44 |

| walk | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| walk, ns | 71.0 | 71.0 | 90.4 | 87.4 | 86.6 |
| dTLB misses a step | 0.764 | 0.764 | 0.945 | 0.929 | 0.930 |
| huge pages, MiB | 68 | 68 | 0 | 0 | 0 |

The misses stay high with every block on a huge page: random reads over plain huge pages
in this guest miss half the time at 64 MiB and nearly always at 1 GiB, where 2 MiB
translations should reach over all of it. So the host probably backs the guest's huge
pages with small ones. That is an inference; the host's side cannot be seen from here.

| frames | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc | default_pool |
|---|---|---|---|---|---|---|
| frames, ns | 9.3 | 5.7 | 10.1 | 9.4 | 5.2 | 10.4 |

### A load that swings

`gheap_compare`'s `swing`: of 2,000 blocks of 1 to 300 kB, nine of ten go and are
allocated and written again, over and over. 2026-12-24, the same machine and build, at a
1-minute load average of 1.14 to 1.33; median of 3 rounds
(`hal/linux/gheap-linux/benchmarks/compare.py --workload swing --rounds 3`):

| swing | gheap | gheap-unhardened | glibc | mimalloc | tcmalloc |
|---|---|---|---|---|---|
| at the peak, MiB | 340 | 340 | 291 | 293 | 294 |
| a tenth left, MiB | 126 | 126 | 80 | 293 | 294 |
| rounds 1 to 20, each, us | 20512.8 | 20275.9 | 21506.2 | 18684.5 | 17712.7 |
| rounds 21 to 200, each, us | 17555.6 | 17458.0 | 17699.6 | 17300.2 | 17281.3 |
| a tenth left after them, MiB | 274 | 274 | 289 | 352 | 310 |
| all freed, us | 1798.5 | 1558.3~ | 6889.6 | 262.4 | 219.1 |

What giving memory back by itself costs, against the same heap without its bound on free
pages (a program of its own). Two runs that day, each the median of 5 rounds: the first at
a load of 2.48 before and 2.25 after, the second at 2.06 and 1.33.

| first run, second run | with the bound | without | glibc |
|---|---|---|---|
| nine of ten freed, MiB resident | 115, 115 | 276, 276 | 78, 78 |
| the same on 8 threads | 705, 703 | 1904, 1904 | 741, 720 |
| 20 rounds of the swing, ms | 440, 543 | 369, 441 | 575, 603 |
| 200 rounds, ms | 3540, 3660 | 3389, 3369 | 3729, 3716 |
| down to half and back, 20 rounds, ms | 203, 185 | 212, 181 | 457, 413 |
| one block replaced at a time, 40,000 times, ms | 369, 343 | 363, 339 | 668, 603 |
| all freed, ms | 29, 29 | 28, 26 | 154, 140 |

In 20 rounds the swing loses 19% in the first run and 23% in the second to the heap
without a bound, and takes 23% and 10% less than glibc. The loss goes with page faults:
44,489 against 806, nearly all in the first rounds, before the heap has learned to keep
what is soon wanted again. Both runs had the same faults and the same 211 returns, so the
difference between them is time for each, not their number; it is unexplained. Over 200
rounds the loss is 4% and 9%, and there the code differed too: since the first run what
was learned fades by half each second as it should, which took the returns from 334
to 554.
