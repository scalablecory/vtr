# Comparisons (decision 0030)

Benchmarks of vtr against tuned alternatives with equivalent semantics. Each builds or
locates its alternative at a pinned version under `build/compare/` (never in the tree,
never linked into vtr) and writes its runs there. Results are published in
[`research/benchmarks/m2.md`](../../research/benchmarks/m2.md), with every case vtr loses.

| Directory | Compares | Run |
|---|---|---|
| `http-parser/` | `http::head_parser` against picohttpparser (commit `dd573d8f`) and llhttp (`release/v9.2.1`) on the same request heads, ns per head | `run.py [--runs 5]` |
| `http-server/` | the web app (1 executor) and `examples/multicore-http` (2, 4, 8) against a minimal epoll server (`epoll_server.c`, the kernel-socket floor) and nginx when installed, with wrk at 1, 8, 64 and 256 connections, req/s and p50/p99 | `run.py [--runs 5 --seconds 10]` |
| (tools/perf) | the native stack over TAP against the kernel stack, the same web app | `tools/perf/ab.py run NAME --only linux-sockets,linux-tap` |

The microbenchmarks (checksum, SipHash, buffers, pools) have no external comparison, by
the decision: their history is in each library's README.

Run on a quiet machine: medians of 5 runs, with the load average and the CPU overlap of
server and load recorded. Use `taskset`-pinned servers on the first CPUs (the scripts do).
