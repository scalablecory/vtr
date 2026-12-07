# time

Status: experimental (0.1.0).

Monotonic time for every profile (decision 0015): `vtr::time::duration` and `instant`
(signed nanoseconds, no `<chrono>`, freestanding), the `clock` concept, `clock_ref` for
untemplated code, and `timer_heap`, a bounded intrusive min-heap of timer nodes.

Clocks live with their environment: Linux `CLOCK_MONOTONIC` in `uring`, the TSC clock in
the x86-64 platform, the virtual clock in `simulation`. All pass the clock contract in
`async-io` (`vtr/io/testing/clock_contract.hpp`).

- Ownership: the heap never owns nodes; a node must be erased before it is destroyed.
- Concurrency: single owner.
- Allocation: none; capacity is the storage span. `insert` returns false when full.
- Pay-for-use: header-only.
