# Changelog: http

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- Fix: `serve()` retried every failed accept at once, so a closed listener or exhausted descriptors spun the core. It now stops on a closed listener and backs off `server_config::accept_backoff` (100 ms) after a resource failure; stat `accept_errors`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Streaming request and response bodies, retention budgets, trailers, Date header, SIMD head parser.
- Responses sent as owned leases (`io::send_owned`).
- A 503 can be sent when the response pool is empty.
- RFC 9110/9112 compliance matrices; fuzz campaign corpus.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
