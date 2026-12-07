# Threat model (initial)

Scope: the M1 application in its three compositions, and the libraries on its path. Revisit
at M4 (TLS) and before any production claim.

## Assets

- Integrity of the running image (code, page tables, interrupt tables).
- Availability of the HTTP, mDNS and DHCP services.
- Memory safety of every buffer that crosses a trust boundary.

## Trust boundaries and adversaries

| Boundary | Adversary | Assumed capability |
|---|---|---|
| Network (Ethernet frames on the link) | Any host on the L2 segment | Send arbitrary frames at line rate: malformed headers, spoofed addresses, forged DHCP offers, mDNS conflicts, TCP segments with arbitrary sequence numbers, slow or stalled peers. |
| HTTP clients | Remote peer over TCP | Arbitrary bytes, request smuggling attempts, slowloris, oversized headers and bodies. |
| Hypervisor and virtual devices | Trusted for M1 | A malicious VirtIO device is out of scope for M1, but device-supplied lengths and indices are still bounds-checked so a buggy device cannot corrupt memory. |
| Firmware (UEFI) | Trusted | Memory map and ACPI tables are validated for consistency, not authenticated. |
| Linux kernel (hosted) | Trusted | |

## Threats and mitigations

| Threat | Mitigation in M1 |
|---|---|
| Memory corruption from malformed packets | All parsers bounds-check against the received length; sanitizer builds in CI. Only the HTTP parser is fuzzed so far (randomized hostile frames in the simulator cover the rest); fuzz targets for every parser are phase 6b. |
| Off-path TCP hijacking via predictable ISNs | Not mitigated in M1: the ISN offset uses a non-cryptographic mix and the secret is a fixed default in both native compositions. Phase 6b adds an entropy source and a keyed PRF (RFC 6528). |
| Resource exhaustion (connections, buffers, ARP entries, reassembly) | Fixed-capacity tables and pools with documented eviction or refusal; per-connection memory budgets. |
| TCP blind injection and reset | Sequence-number acceptability checks (RFC 9293 section 3.10.7), RST accepted only in window; challenge ACK rate limit is phase 6b. |
| SYN flood | Bounded SYN backlog that drops oldest half-open connection; the flood policy (SYN cookies or explicit drop) is decided and tested in phase 6b. |
| HTTP request smuggling | Reject CL+TE, conflicting CL, non-final or unknown TE, obs-fold, whitespace before colon, bare CR. |
| Slow peers | Header-read deadline and idle-connection timeout. |
| DHCP spoofing / rogue server | Not mitigated (no authentication in DHCPv4); a rogue server can misconfigure the host. Accepted for M1. |
| mDNS name hijack | Probing and conflict detection per RFC 6762; a determined attacker can still take the name. Accepted. |
| Stale completions writing reclaimed memory | Generation identifiers on operation slots; operation owns buffer until terminal completion. |
| Device writes through stale DMA descriptors | Buffers are owned by the virtqueue until the device returns them; reset before reuse. |

## Out of scope for M1

Confidentiality (no TLS until M4), side channels, physical access, malicious hypervisor,
supply chain of the compiler and firmware.
