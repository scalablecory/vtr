# Performance targets

These are investigation targets copied from [architecture.md](architecture.md) section 15,
not measured results or commitments. Budgets replace them once reproducible baselines exist
(phase 7, "benchmark commitments").

| Metric | Candidate target | Status |
|---|---|---|
| Runtime entry to minimal application ready | under 10 ms | Measured by the boot-stage timer from phase 3 |
| Cold VM launch to HTTP readiness | under 100 ms where firmware permits | Firmware (OVMF) dominates; recorded by the M1 test |
| Minimal single-core runtime overhead | investigate under 2 MiB | Reported by `tools/footprint` |
| Idle CPU | near zero in interrupt-driven configurations | Native idle uses `hlt`; hosted idle blocks in `io_uring_enter` |
| General-purpose heap allocations | none in established hot paths | Pools for packets and connections; counted in tests |
| Global locks | none on core-local paths | Single core in M1 |

Every benchmark result records compiler, flags, CPU model, core count, memory, affinity and
workload. The harness in `tools/bench` prints this header with each run.
