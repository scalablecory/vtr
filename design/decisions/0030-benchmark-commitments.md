# 0030: Benchmark commitments for M2

- Status: accepted (by the owner, 2026-12-08)
- Date: 2026-12-08
- Phase: 7
- Governs: `benchmarks/compare/`

## Context
M2 requires the M1-path libraries to be released standalone "with published benchmarks
against tuned alternatives with equivalent semantics" (phase 7, `plan/milestones.md`).
Decision 0023 set M1b's targets against the Linux kernel stack with `wrk` and the
per-library microbenchmarks (`tools/bench/collect.py`); it compared vtr with itself and
with the kernel, not with other servers or libraries. This record chooses what is
compared, how, and what is published. Third-party code used only as a comparison or a
load tool is a development tool (CLAUDE.md "from scratch"), so this record is also the
decision record those tools need.

The development machine has 8 logical CPUs and `wrk` installed (2026-12-08). Hardware
runs are phase 14 and 15; M2 numbers are hosted and QEMU/KVM only, and say so.

## Alternatives
- A. Few comparisons, each with matched semantics, published with configuration and
  raw output. Small enough to rerun on every release.
- B. A broad matrix (many servers, frameworks and parsers). More impressive, mostly
  unmaintainable, and the semantics rarely match (logging, header sets, keep-alive
  handling, error behaviour).
- C. No external comparisons; only vtr's own history. Does not meet M2.

## Decision
A. The committed comparisons:

| What | vtr side | Compared with | Matched semantics | Measure |
|---|---|---|---|---|
| HTTP/1.1 server, small fixed response | web-app, Linux sockets build, 1 and N executors | nginx (tuned: `worker_processes` = executors, `access_log off`, keep-alive on, `sendfile` off for the in-memory body); a minimal epoll C server written for the benchmark | same response bytes and headers, keep-alive, no logging | req/s and p50/p99/p99.9 at 1, 8, 64, 256 connections (`wrk`; open-loop rate runs with `wrk2`-style constant throughput built into the harness) |
| Native TCP/IP over TAP | web-app, TAP build | the same server on the kernel stack (as in 0023) | same as above | req/s, p99, CPU per request |
| HTTP/1.1 request parsing | `http::parser` | picohttpparser and llhttp, as built by their own projects' release flags | same requests (a corpus of real header sets), full validation where the other parser does it, field counts recorded | ns per request, bytes per second |
| Internet checksum, SipHash, buffer and pool operations | the microbenchmarks | none external: history only (no equivalent-semantics alternative worth the maintenance) | n/a | ns/op (0023's rule) |

Rules:
- Each comparison lives in `benchmarks/compare/<name>/` with a script that builds or
  locates the alternative at a pinned version, its configuration, and the run; outputs
  go to `build/` and are summarized by `tools/perf/ab.py`.
- Published in `research/benchmarks/m2.md`: machine, kernel, compiler, versions,
  configurations, the commands, medians of 5 runs with the spread, and every case where
  vtr loses. A claim in a README cites a row there.
- Third-party code stays out of every runtime target: the alternatives are built in
  `build/compare/` from their sources or used as installed packages, never vendored into
  the tree or linked into vtr.
- Multicore: the HTTP comparison runs at 1, 2, 4 and 8 executors (nginx workers to
  match), pinned, with the load generator on separate CPUs where the machine allows and
  the overlap recorded where it does not.

## Consequences
- Easier: a fixed, rerunnable set for each release; honest comparisons with stated
  conditions.
- Harder: nginx, picohttpparser and llhttp must be fetched and built at pinned versions
  (network access at benchmark time, not build time); 8 CPUs limit how far scaling can be
  shown before phase 14's cloud hosts.
- Pay-for-use: none (benchmarks are tools).
- Revisit when phase 10 (TLS) and 11 (HTTP/2, HTTP/3) add comparisons, and in phase 14
  when cloud hosts allow load generation from another machine.

## Evidence
- Decision 0023 and `research/` performance tables (M1b baseline, kernel comparison).
- `nproc` = 8 and `wrk` present on the development machine, 2026-12-08.
