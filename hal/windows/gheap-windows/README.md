# gheap-windows

Status: experimental (0.1.0). Decisions 0205 and 0256. Windows only.

Names: target `vtr::gheap-windows`, include `<vtr/gheap/windows.hpp>`, namespace
`vtr::gheap`: a backend of `gheap`.

The general heap of a Windows process: `gheap`'s `system_heap` over the provider of
`allocators-windows`, with keys from `BCryptGenRandom`. **Memory that it gives back leaves
the process at once, but still counts against Windows' commit limit until the whole 2 MiB
segment around it goes.** It replaces neither `malloc` nor `new`: a program names it where
it wants it, and one that does not links nothing of it. [USAGE.md](USAGE.md) shows it in
use.

- `general_heap`: a heap a thread, over memory from VirtualAlloc2 in pages of 4 KiB;
  hardened;
- free memory waits a second for its next use, then goes back at a `collect()` or a slow
  path;
- `windows_heap_system`: what it is made of, to derive from for other `store_options`.

```cpp
using heap = vtr::gheap::general_heap;
void* block = heap::allocate(5000);
heap::deallocate(block);   // on any thread, the size optional
heap::collect();           // when a thread is idle; says when to call again
heap::give_back();         // all that can go back to Windows, now
heap::footprint();         // the bytes it has from Windows now
```

API: `vtr/gheap/windows.hpp`.

Untrusted input: none
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Ownership, cancellation, allocation

As `gheap`: a block belongs to whoever has it, a program without memory ends, and misuse
panics. A thread's heap goes to the next thread that needs one when it exits;
the heap is never destroyed. No entropy from Windows at the first use panics. A thread
that waits for the lock of what the heaps share gives up the processor, and sleeps a
millisecond when no other thread is ready on it.

## Limits and frames

The process's address space and the system's commit limit: Windows charges a segment when
it is taken, so running out is a null pointer here, never a program that is ended later at
a write. No coroutines, no frames.

## Known hazards

- **Memory given back is still charged** while its segment has a block out. Measured by
  `gheap_windows_test`: of 50,000 blocks of 4,000 bytes one in 200 stays, and of 200 MiB
  in memory 21 are left, but Windows still counts 204 against the commit limit. That is
  what makes a later write to those pages certain to work. When the last block of a
  segment is freed, both go.
- **Not from `DllMain`, nor from destructors at the end of a DLL**: Windows has ended the
  other threads by then, wherever they were, and one that held the heap's lock never gives
  it back. A DLL with a heap of its own takes that lock itself when it is detached, as the
  last thread gives up its heap: by reading, it can then wait for ever. Not seen, and not
  tried.
- **Each program and DLL has a heap of its own.** `general_heap` is static state, and
  Windows links that into each module. A block freed in another module than the one that
  allocated it panics as a pointer that is no block.
- **Idle threads keep memory.** Without `collect()` a thread that stops allocating keeps
  what others freed to it, and the cache what it holds; nothing runs on its own.

## Not supported

- Large pages of 2 MiB: they need a right that an ordinary account lacks.
- Replacing `malloc` or `operator new`; NUMA placement; a heap for each processor.

## Verification

All run on Windows (decision 0210 item 5), in the `windows-clang` preset.

- `gheap_windows_test` (6 cases): the process's working set and its commit charge while
  50,000 blocks come and most go; pages given back that are used again; eight threads at a
  time that free each other's blocks and end; the wait before memory goes back; the end
  without memory; a second free. Mutations: `tests/mutations.json`.
- The heap itself is tested in `libraries/core/gheap`, whose tests run on Windows too, but
  for three programs that need `fork` or glibc (`cmake/registry.json`).
- **Not tested**: `thread_sync`'s sleep, which no result shows; a program that comes to
  the commit limit; the heap in a DLL.

## Benchmarks

`gheap_windows_bench` runs the heap beside the C library's `malloc`: blocks go out and
back in rounds of 64. A first look on 2026-12-25, one run on a machine at work (Ryzen 9
5950X, load 3.5, no lock held, Clang 20 optimized); to be measured on a quiet one:

| ns for an allocation and its free | this heap | malloc (UCRT) |
|---|---|---|
| 64 bytes | 5.2 | 29.0 |
| 4 KiB | 19.1 | 34.2 |
| 100 KiB | 84.4 | 1667.0 |
