# Phase 18: the detail of its long items

Moved word for word from [the plan](../phase-18-hello-web-edges.md).

## Measured regression, M6 performance work (phase 13's perf milestone)

Measured regression, M6 performance work (phase 13's perf milestone): every
task await costs 29 instructions more with the option on, the default on
Linux and on the kvm-x86_64, kvm-x86_64-1core, qemu-aarch64 and
qemu-aarch64-kernel images. Instructions per operation (`insn.py`,
linux-clang, off against on):

| benchmark | off | on |
|---|---|---|
| coro create+await+destroy child (default pool) | 48.1 | 77.1 |
| coro chain of 8 awaits, the leaf returns | 1861.2 | 1963.2 |
| coro chain of 8, the leaf throws | 177249.7 | 177272.7 |
| http client sequential | 3443.2 | 3742.2 |
| http client pipelined, one coroutine | 4959.2 | 5515.2 |
| http client pipelined, eight coroutines | 4539.0 | 5058.4 |

Wall time, ns/op (`tools/bench/collect.py --ab`, 5 runs, fastest median;
Intel Core i7-4810MQ, 8 hardware threads, not pinned, clang 20 optimized;
under the lock, 1-minute load 0.95 to 0.99):

| benchmark | off | on | on/off |
|---|---|---|---|
| coro chain of 8 awaits, the leaf returns | 162.9 | 173.6 | 1.066 |
| coro chain of 8, the leaf throws | 17321.9 | 17171.2 | 0.991 |
| coro create+await+destroy child (default pool) | 5.3 | 10.0 | 1.876 |
| coro create+await+destroy child (single-instance pool) | 5.3 | 9.9 | 1.859 |
| http client sequential | 353.6 | 413.1 | 1.168 |
| http client pipelined, one coroutine | 560.2 | 621.1 | 1.109 |
| http client pipelined, eight coroutines | 510.1 | 573.6 | 1.124 |

Claude's reading: the +4.7 ns an await costs, more than 29 instructions
take, comes from the dependent store and load through the TLS slot (each
enter reads what the leave before it wrote). Tried: a start and a task's
resume set the current frame without testing it (`async_enter_left`): 81.1
to 77.1 instructions, kept; folding leave and enter into one hand-over at
the await and at the task's end: 82.1, reverted; a global in place of the
`thread_local`: about one instruction an access, refused, since one build
holds threaded programs; the site from the awaiter's own return address
without `vtr_async_await`: not possible in portable code
(`__builtin_return_address(0)` there is the resume's caller, labels as
values stop inlining, inline assembly is barred).
