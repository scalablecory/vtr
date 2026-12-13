# Research register

Seeded 2026-12-06 from section 13.3 of the draft architecture proposal. Every entry is an
unverified lead: none has been checked against its primary source yet, so none may be used
as justification. Verifying a lead means opening the source, recording what it actually
says in a research document (see [FORMAT.md](FORMAT.md)) and changing its status here.

| Id | Lead | Question | Area | Status |
|---|---|---|---|---|
| R-0001 | smoltcp issues #1228, #1227, #1231, #1261, #1221 | Sequence arithmetic, handshake options, ACK validation, FIN processing, liveness under loss | tcp | lead |
| R-0002 | Seastar reactor and scheduling groups | Bounding cooperative work; reactor stall detection; reclamation latency | executor | lead |
| R-0003 | Embassy #3109, #3334 | Targeted wakeups, fairness, task allocation flexibility | executor | lead |
| R-0004 | Tokio #2716, #8255 | Readiness vs completion interfaces; in-flight memory lifetime | async-io | lead |
| R-0005 | Compio #604, #796 | Cancellation, buffer recovery, customizable pool APIs | async-io, pools | lead |
| R-0006 | Hyper #3110 | HTTP runtime independence and interoperability | http | lead |
| R-0007 | Unikraft #2000, #1999, #1992, #1955, #1996 | Device feature negotiation, console backpressure, memory discovery, instruction compatibility, shutdown | platform, virtio | lead |
| R-0008 | Circle discussion #413 (Pi 5) | RP1 and board-generation changes affecting driver abstractions | drivers (phase 15) | lead |
| R-0009 | B. Cantrill, "Unikernels are unfit for production" (2016) | Production diagnostics and recovery as first-class; counterarguments | telemetry, operability | lead |

## Standards register

The dated list of implemented RFCs and errata is [protocols/standards.md](protocols/standards.md).
