# Performance targets

Measured targets for M1b are in [decision 0023](decisions/0023-m1b-performance-targets.md):
end to end for the three compositions (ratios to the Linux kernel stack in the same run,
plus absolute floors on a quiet machine) and the microbenchmark baselines in each library's
README as budgets. The table below is the architecture draft's list
([architecture.md](architecture.md) section 15) with where each stands; phase 7's
benchmark commitments replace both with pinned-hardware budgets.

| Metric | Candidate target | Status |
|---|---|---|
| Runtime entry to minimal application ready | under 10 ms | Platform stage 11 ms on QEMU/KVM, driver up 32 ms later (boot-stage timer, printed every boot); M1b target: entry to driver up under 50 ms (decision 0023). Protocol waits (DHCP, RFC 5227, mDNS) dominate time to ready |
| Cold VM launch to HTTP readiness | under 100 ms where firmware permits | Firmware (OVMF) dominates; recorded by the M1 test |
| Minimal single-core runtime overhead | investigate under 2 MiB | Reported by `tools/footprint` |
| Idle CPU | near zero in interrupt-driven configurations | Native idle uses `hlt`; hosted idle blocks in `io_uring_enter` |
| General-purpose heap allocations | none in established hot paths | Pools for packets and connections; counted in tests |
| Global locks | none on core-local paths | Single core in M1 |

Every benchmark result records compiler, flags, CPU model, core count, memory, affinity and
workload. The harness in `tools/bench` prints this header with each run.
