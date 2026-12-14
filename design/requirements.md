# Requirements

Numbered requirements extracted from [architecture.md](architecture.md) and
[PLAN.md](../PLAN.md). Each states how it is verified. Requirements derived from research
records cite them (`R-xxxx`); none do yet because no lead has been verified (see
[research/register.md](../research/register.md)).

## Structure

| Id | Requirement | Verified by |
|---|---|---|
| REQ-S1 | `libraries/` never depends on `platforms/`; portable libraries never depend on hosted or native libraries. | `tools/check-deps` in CI |
| REQ-S2 | `http` does not require `executor`, `uring`, `tcp` or `tls`. | `tools/check-deps` rule |
| REQ-S3 | `uring` and `executor` are each usable without the other. | `tools/check-deps` rule; standalone examples |
| REQ-S4 | Each library configures, builds and tests standalone (`cmake -S libraries/<area>/<name>`). | `tools/ci.sh standalone` |
| REQ-S5 | Freestanding-capable libraries build with `-ffreestanding` and no heap, with exceptions and RTTI through the in-tree runtime (decision 0096); until 13j's E6, with `-fno-exceptions -fno-rtti`. | `kvm-x86_64` preset in CI; `freestanding_link_probe` (throwing and catching, until 13j's E6 not yet) on the five no-OS presets |

## I/O and lifetime

| Id | Requirement | Verified by |
|---|---|---|
| REQ-IO1 | An I/O operation owns its buffer from submission until terminal completion, including when its awaiter is destroyed. | Lifetime suite (`async-io` contract tests) |
| REQ-IO2 | Late completions cannot touch reclaimed slots (generation identifiers). | Lifetime suite, `uring` stale-completion test |
| REQ-IO3 | Cancellation requests terminal completion; it does not reclaim. A canceled operation still returns its buffer. | Contract suites |
| REQ-IO4 | Stream, datagram, packet-device, clock and memory-provider abstractions each have Linux, no-OS and simulated implementations passing one contract suite. | Contract suites per implementation |

## Pay-for-use

| Id | Requirement | Verified by |
|---|---|---|
| REQ-P1 | The Linux sockets M1 build links no native TCP/IP, driver or platform code. | `tools/footprint` check in the M1 test |
| REQ-P2 | The bootable image links no io_uring code. | `tools/footprint` check |
| REQ-P3 | Hot types have asserted sizes (lease, slice, task, timer node, TCP connection). | `static_assert` in library tests |
| REQ-P4 | The single-core executor profile contains no atomics or locks outside the interrupt handoff. | Symbol check plus code review rule |

## M1

| Id | Requirement | Verified by |
|---|---|---|
| REQ-M1 | One application source serves the greeting and uptime over HTTP/1.1, answers mDNS for `<hostname>.local`, and in native compositions obtains and renews a DHCPv4 lease. | `tests/integration/m1` for all three compositions |

## Robustness

| Id | Requirement | Verified by |
|---|---|---|
| REQ-R1 | Parsers for untrusted input (Ethernet/IP/UDP/TCP headers, DHCP, DNS, HTTP) reject malformed input without UB and are fuzzed. | libFuzzer targets, sanitizer builds |
| REQ-R2 | HTTP rejects ambiguous framing (CL+TE, duplicate differing CL, bad chunk sizes, obs-fold, bare CR/LF). | `http` smuggling suite |
| REQ-R3 | TCP survives loss, duplication, reordering, zero windows, sequence wraparound and hostile segments. | `tests/simulation` fault matrix |
