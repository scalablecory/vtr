# Plan reorganization: a proposal for the owner (2026-12-14)

Index: ids none. Subject: A showcase phase first, 13h's standing work out of the phases, the 13f/13k/15 boundary, 12e's design document, 12b's misfits, and the ordering that serves the owner's priority.

Approved by the owner (2026-12-14): all eleven questions as recommended, applied with the
phase-closure proposal (`plan/reviews/2026-12-14-phase-closures.md`).

The owner's priority (2026-12-14): first the hello-web demo, complete; then everything
else before hardware; then hardware. This proposal reorganizes the open items to serve
that order. It moves nothing: each move is the owner's to approve, and the approved text
is then applied word for word (a moved sub-item under a one-line bullet naming its old
parent, `plan/rules.md`, "Closing a phase").

It builds on [2026-12-14-phase-closures.md](2026-12-14-phase-closures.md) (closing 10, 12
and 13b) and does not repeat it. Counts are `- [ ]` lines at main 9c4eb985, sub-items
included, before the closure proposal's moves; once `tools/plan.py left` is on main it
replaces them. Items are named by their first line; destinations by the receiving file's
`##` heading ("top level" where the file has none).

## Summary

| # | Change | Open items |
|---|---|---|
| 1 | A new phase 12g, the hello-web showcase, first in the order; `compress`, `json` and `web` the library stay in 12d | 12d 57 to 41; 12g 0 to 20 |
| 2 | 13h's standing work leaves the phases: tool requests to a new plan/tools.md, ratchet backlogs and slow or load-sensitive tests to `plan/upkeep.md`; the review's finite backlog stays a phase that closes | 13h 220 to 93; tools.md 104; upkeep.md +22; 13j 75 to 76 |
| 3 | One boundary for 13f, 13k and 15: public registers or a QEMU model is 13f, references-only parts and per-board work is 13k, a board or the owner is 15 | 13f 79 to 70; 13k 26 to 36 (with 6); 15 30 to 31 |
| 4 | 12e's design moves to design/txstore.md; the phase file keeps its items and exit criteria | 12e 20 (577 lines to about 140) |
| 5 | 12b keeps operability and hardening, gains a security section; two misfits move | 12b 15 to 14; 12c 23 to 24; 13g 22 to 21; 12d +1 |
| 6 | Every "numbers on a quiet machine" leftover in 13k's measurements (the closure's question 3, extended now) | 11 31 to 29; 13h, 13f, 12d each less; 13k +12 |
| 7 | Dead, duplicated and misdescribed lines fixed | no net change |
| 8 | PLAN.md's ordering section replaced (the text below) | none |

Where I disagree with the lead's assessment:
- 3: the same headings in 13k and 15 ("Every board", "Raspberry Pi", "Microcontrollers")
  are by design: 13k writes the code, 15 runs it, and 15's items cite 13k's by number.
  The overlap is four items (change 3), not the structure.
- 2: 13h is not all backlog. 93 of its items are the review's named backlog (B, C, D, F,
  Q1), finite, with an exit criterion (E5's scorecard), and M5 waits on every phase but
  14 and 15 (`plan/milestones.md`, M5 item 2). That half stays a phase.
- 1: the web-app rewrite is not the showcase. It is the router's acceptance test on the
  M1 app, so it stays with `web` in 12d.
- 5: 12b is not a catch-all. Most of it is operability; two items are misfits.

## 1. Phase 12g: the hello-web showcase

Proposed name and row: "12g | The hello-web showcase: one example with every HTTP
version, NTP time, JSON in and out, IPv6 and mDNS, a self-signed certificate, the event
log on the console and display, and the error page with async frames | Host, QEMU | Not
started". Goal: (f) holds, one `hello.cpp` of about 60 lines with every part, each part's
absence still proven by a footprint gate. File: plan/phase-12g-showcase.md, one
`## Items` section in the demo's order.

| Item (first line) | From | To | Why |
|---|---|---|---|
| "hello-web, the full demo (the owner, 2026-12-14): every HTTP version, time from" and its parts (a) to (f), with the `log` library, the display sink and "hello-web logs through it" (10) | 12d, under `web` | 12g | The showcase itself |
| "(b) async frames in the page (decision 0107 items 1 to 3; 13j's T1 and T2):" | 12d, under the error page | 12g | hello-web's error page |
| "(c) names in an image (decision 0107 item 10; 13j's T9): every image carries" | 12d, under the error page | 12g | Same |
| "the streaming kind keeps the bare 500 (no `failure_response`), and HTTP/2's" | 12d, under the error page | 12g | The page over h2, which (c) of the demo serves |
| "no Cortex-M or RV32 image links the capture: the wrap under their GCC" | 12d, under the error page | 12g | The capture's remainder |
| "`throw_trace_bench`'s numbers were taken with the capture at `raise`;" | 12d, under the error page | 12g | Same |
| "HTTP/2 (ALPN h2) on the host's HTTPS: `examples/https` keeps its own server" and "HTTP/2 on the host's HTTPS as an opt-in `.h2` field of `web::https` (an empty" | 12d, under the web-app rewrite | 12g, as one item | Duplicates; the demo's (c) depends on it |
| "The Linux host has no mDNS or test-services part (its headers refuse them);" | 12d, under the web-app rewrite | 12g | (e) and (f) need mDNS on the Linux host, or the one example does not build there |
| "A ctest for the Linux host: `hello_web_linux` and `hello_web_https_linux` (the" | 12d, under `web` | 12g | Its gap (`/now` through a resolver on Linux) is closed by (b), which replaces the fetch |
| "A footprint gate for hello-web: no resolver, connector or client in an" | 12d, under `web` | 12g | hello-web's gates, which (f) reworks |
| New: "An X.509 DER writer in `x509`, fuzzed through a write-then-parse round trip" | Split from (c)'s "Self-signed certificate" bullet | 12g | A library item hidden in a bullet; the certificate needs it |

### The dependency chain, and what each pull drags

Each dependency stays in its own phase; the ordering (change 8) runs it right before the
showcase step that needs it.

| Step | Needs | Pulled forward | Drags with it | Does not drag |
|---|---|---|---|---|
| (d) the event log | A decision record (shared with (a) to (c)) | Nothing | Nothing (UEFI GOP is `hal/uefi`; `ramfb` is a QEMU option) | 12b's remote sinks |
| (b) NTP time | `libraries/net/ntp` (landed) | Nothing | Nothing | Phase 13's PPS, NTPv5, NTS |
| Error page (b), (c) | 13j's T1, T2, T6, T9 | 13j T1, T2, T6, T9 (13j already runs them in the priority lane) | T1's change to every promise in `coro` | T3 to T5, T7, T8, T10 |
| (c) h1, TLS, h2 | ALPN h2 on the host's HTTPS; a route table's throw on h2 answered (WEB-6) | 13j's "HTTP/2's per-stream table (500 before HEADERS, `RST_STREAM` after):" under E8 | Nothing else of E8 | E9 to E11 |
| (c) certificate | The DER writer; P-256 keys and ECDSA signing (landed) | The new DER writer item | Nothing | 13k item 19's crypto prerequisites |
| (e) IPv6 and mDNS | Dual-stack UEFI hosts (`dhcp6`, AAAA); Linux IPv6 sockets; Linux host mDNS | 11b's "IPv6 on the hosted sockets: `uring`'s TCP and UDP over `sockaddr_in6`. The Linux" | Nothing: its text does not depend on 11b's verdict. Risk: 11b's prototype later rewrites `uring::tcp_stream` around it | 11b's prototype |
| (a) JSON | 12d's `json`; by today's order 13i's `pmr` resource first | `json` | If question 2 is no: 13i's decision record, footprint gate, heap and API items, and through 13i's own order ("after 13j's E1 to E8") 13j's E6 and E8 | `compress`, the binding's filters, OpenAPI, static files |
| (c) h3 | Phase 11's HTTP/3 with QPACK, its QPACK images and Alt-Svc; 11 waits for 11b's verdict (the owner, 2026-12-13) | 11b's whole "The prototype" section (7 items, verdict included); 11's "HTTP/3 with QPACK. It and the pool below start after", "QPACK images, with HTTP/3.", the server half of "Finding HTTP/3: `Alt-Svc` (RFC 7838) in both roles, and HTTPS/SVCB resource", and "HTTP/3 and QUIC, when they exist. QUIC's half: `http_hello_no_quic_footprint` and" | If 0054 is accepted, h3 is written on the new contract, which needs at least `quic`'s and `http`'s part of 11b's "The contract as accepted, across the simulator, `uring` and the native stack" | The pool, Happy Eyeballs, HTTPS/SVCB records, buffer rings, 11c |
| (f) one example | (c)'s TLS and (e)'s mDNS | Nothing more | Nothing | - |

11b's prototype moving ahead of 13i, 12e and the rest is a change to the owner's order:
the owner kept "11b's verdict before phase 11's HTTP/3" (2026-12-13), and that still
holds; what changes is that 11b now runs early. Its measurements need a quiet machine
(`tools/perf/ab.py`), which two busy build slots rarely give.

## 2. 13h: standing sections out, the review's backlog stays

Standing work never closes, so it cannot sit in a phase while M5 waits on every phase.
`plan/upkeep.md` already "belongs to no phase and gates no milestone"; the tool requests
are the largest part, so they get their own file beside it.

| Item (first line) | From (13h section) | To | Why |
|---|---|---|---|
| "From the workers' self-reviews (2026-12-13), the tool gaps that this phase's own" with its open sub-items but the six slow tests below (30) | Wave 3 | plan/tools.md, "Tools" | Requests filed by every self-review; never done |
| Every "From the ... self-review" item from "From the RP1 SPI and I²C self-review (2026-12-13): `tools/wait.py` honours" to "tools/qemu/qemu_caps.py (new), over QMP: a device's options and a CPU model's" (74) | Build and test time, nested under Q1 by mistake | plan/tools.md, "Tools" | Same; their nesting under "Q1 (M): one QEMU for every test" keeps Q1 open forever |
| "The ratcheted backlog: READMEs without the `Names:` line, headings outside" | Wave 3 | `plan/upkeep.md`, a new "Code structure" | A ratchet: shrinks, never done |
| "The 47 paths in `missing-paths.json` (future components, paths relative to" | Wave 3 | Same | Shrinks as components land |
| "The ratcheted backlog of every check (short names, undocumented public types," | Wave 3 | Same | A ratchet |
| "The backlog: `<memory>` in `allocators/std_adapter.hpp`, `<chrono>`," | Build and test time (F4) | Same | A backlog |
| "The other headers on the `header-bodies` ratchet (`tools/lint/backlog.py" and its sub-item "Building the images at main as well is by hand (a `git switch` or a" | Wave 4 (D7) | Same | A ratchet (the memory note "fill idle slots with header splits" works it) |
| "`fat_test` (80 s at load 20, 42 s quieter) and `gpsdo_test` (48 s) are near", "`run_serve_uefi` (kvm-x86_64) got no ready line within its 40 s (41.4 s, load", "`a64_stack_overflow_qemu` (qemu-aarch64) took 177 s and missed its "vtr panic:", "`coro_exceptions_detached_qemu` (qemu-aarch64) timed out at 175 s in a", "`kernel_smp_raspi4b_qemu` (qemu-aarch64-kernel) timed out at 357 s in the", "`test_wait.py`'s `test_waits_for_every_matching_process` saw 1 process, not 2," | Wave 3 | `plan/upkeep.md`, a new "Slow and load-sensitive tests" | Found one at a time under load, forever |
| The six open sub-items of "Two network tests fail under load, independent of the QEMU version:" (from "`mq_http_uefi_more_pairs` "a fetch failed" did not reproduce" to "`kernel_bcm_raspi3b_qemu` (qemu-aarch64-kernel) failed 1 of 2") | Build and test time | Same | Same |
| "Finding: `ntp_full_interop_chrony` takes 100 to 103 s on linux-gcc at either" | Build and test time (F6) | Same | A test over a minute |
| "`m1_uefi_idle` under a minute (67 s; two 30 s counter dumps): a 20 s" and "`m1_sim_week` under a minute (68 s on linux-gcc): shrink or split it (the web" | 12d, under `web` | Same | Same kind, from 12d |
| "E3: the `upkeep` pass (C7) after each batch of merges, its counts kept as a trend." | Measuring (E) | `plan/upkeep.md`, "Upkeep passes" | Recurring by definition |
| "D23 (phase 13j's first boundary): `noexcept` checks for callbacks and handlers, with" | Wave 4 | 13j, `## Items` | 13j's decision cites it as its first boundary; it gates 13j |
| "Finding: `fat_test` fails under ASan, at `-O0` and `-O1`, on main's source as" | Build and test time (F10) | 13h, "Correctness questions (A5)" | A correctness question, not build time |

What stays in 13h (93): Wave 1's four record and matrix fixes, Wave 2's C remnants and the
HTTP frame and arena items nested under C4 (9 after section 6, which should become their own section
"Frames and per-request arenas"), Wave 3's B items, F3, F8, F11 to F13, Q1 with its three
own sub-items, D1 to D22 less the ratchet, A5 (5 with the ASan finding), E1, E2 and E5.
Its goal: the review's backlog done and the scorecard repeated (its exit criteria, as
written). PLAN.md's 13h row ("not an M5 criterion except its correctness questions")
then agrees with `plan/milestones.md` only if the owner says which wins (question 6).

Texts that name "13h's tool list" and change with this move: `CLAUDE.md` ("the plan's tool
list"), `plan/rules.md` ("The development process": "phase 13h's tool list"), the
`merge-worker` skill and `.claude/agents/vtr-worker.md` ("phase 13h's D items").

## 3. The 13f, 13k and 15 boundary

The rule, to go into `plan/rules.md` beside "M5, M6 and M7": a driver whose device QEMU
models or whose registers are public is 13f; a part known only from references (device
trees, other systems' drivers), a board composition, a bring-up image, or a measurement
that needs no board is 13k; anything that needs a board, a unit or the owner is 15.

| Item (first line) | From | To | Why |
|---|---|---|---|
| "5. PL011 DMA through the BCM DMA engine, against a register model of the engine" | 13k, "Every board" | 13f, "BCM2837 on QEMU `raspi3b`" | The BCM DMA engine and PL011 are public and 13f's |
| "6. Precision-time hardware drivers behind the timestamp-source HAL, against register" | 13k, "Every board" | 13f, a new "Precision-time hardware" | GPIO PPS capture and the GEM's TSU (UG1085, RP1 datasheet) are public registers |
| The first two bullets of "16. **5, RP1:**" (the GEM behind RP1 with PTP; DWC3 on `xlnx-zcu102`), as one new item | 13k, "Raspberry Pi" | 13f, "RP1 against register models (Pi 5)" | Public datasheet; QEMU models the zcu102's DWC3. PIO stays in 13k (a firmware protocol from references) |
| "The README's "To verify on hardware" list checked on a Pi 5 (phase 15)." and its four siblings under RP1 GPIO, SSI and I²C, PWM and I²S, and DMA | 13f, "RP1 against register models (Pi 5)" | Drop: phase 15's "**5:** BCM2712, RP1 (13f's drivers and 13k item 16), the PMIC and RTC; then" and its preamble ("walks the "To verify on hardware" list in each component's README") carry them | Board-only work in an M5 phase keeps 13f from closing |
| "The workflows run on GitHub (they need the owner's push)." | 13f, "Carried from 13b" | 15, "The owner's items" | Needs the owner's push (as the closure proposal does for phase 10's) |
| "For phase 15 (the bench)" (a section with no checkbox) | 13e | 15, "Microcontrollers", under "The GPSDO HAT (phase 13e): order the board" | Bench questions |

Text fixes with it: 13f's OTP item says the raw OTP registers "Moved to phase 15";
13k's "23. The BCM2837's raw OTP registers: a read-only probe written from the best"
superseded that (written in 13k, run in 15). Phase 15's "PL011 DMA (13k item 5)" names
13f after the move. 13k item 4's harness uses 13f's "PMU cycle and event counting for
measurement, as a counter concept of its own (a" (an order, not a duplicate).

## 4. 12e: the design to design/txstore.md

| Part of plan/phase-12e | To | Why |
|---|---|---|
| "Decisions (the owner, 2026-12-13)", "Decisions (Claude, under the owner's delegation, 2026-12-13)", "API", "The storage engine", "Threading", "The embedding index" | design/txstore.md | The design; item 1's decision record cites it, as 0096 cites its research |
| "Settled by measurement", "Known limits", "References", "Log" | design/txstore.md | Design state; items 11, 13 and 14 name the measurements |
| The opening, "Items" (items 1 to 17 and three sub-items) and the exit criteria | Stay | The work |

With it: `plan/rules.md`'s "the owner's own decisions are numbered in its phase file"
names design/txstore.md. And 12e's opening says "It does not gate M5", which
`plan/milestones.md` (M5 item 2: "12 to 12f") contradicts; the opening is fixed.

## 5. 12b, by kind

| Kind | Items (first line) | Home |
|---|---|---|
| Operability | "Production operability: crash dumps, watchdogs, graceful drain, image update and" with "Diagnostics out:", the Aspire items, "`telemetry` histograms and tracing", "Images in:", "Configuration and certificates in:" | Stay. "Images in:" and "Configuration and certificates in:" sit indented under the telemetry item; they belong under "Production operability" |
| Hardening | "Slow-sender and connection-exhaustion defence (scheduled by the owner, 2026-12-07;", "Soak, overload-recovery and leak tests across the integrated platform, including" | Stay |
| Security | "Post-quantum hybrid key exchange (GAP-6; moved from phase 10 on 2026-12-13, since" | Stay, in a new "Security" section with the closure proposal's phase 10 carries (P10C-7, P10T-5, M4R-3, the independent security review). TLS work has no other open phase once 10 closes |
| Misfit | "Health endpoints in `web` (liveness and readiness) that Aspire's health checks" | 12d, top level, under `web` (a `web` feature) |
| Misfit | 13g's "A minimal DHCPv4 server in `dhcp` (one pool, no relay, its own target), together" | 12c, top level (a local-link service; it lands with 13f's DWC2 gadget item) |

12b's row becomes "Operability, hardening and security".

## 6. Quiet-machine numbers

The closure proposal's question 3 puts each closed phase's "first numbers" in 13k's
"Measurements that need no board" and leaves the open phases' for later. Doing all of
them now gives one measuring session one list.

| Item (first line) | From |
|---|---|
| "The benchmark's first numbers (not yet measured)." (http2's adapters) | 11 |
| "numbers: not yet measured (the machine was shared with other builds);" (`http_pipeline_bench`) | 11 |
| "The benchmark's numbers on a quiet machine (the README has none)." (`uri`) | 12d |
| "The benchmark on a quiet machine: the lock refused every attempt (load 8 to" (`web`) | 12d |
| "Benchmark numbers for `sd`, `sdhci` and `lan95xx` on a quiet machine (not" | 13f |
| "Benchmark numbers on a quiet machine." under the RP1 endpoint layer, GPIO, and SSI and I²C (3) | 13f |
| "Benchmark numbers on a quiet machine (rp1, adc, designware)." | 13f |
| "Benchmark numbers (a copy and an SPI transfer over DMA) on a quiet machine." | 13f |
| "The parse cost before and after is not measured: the" and "Parse cost before and after not measured: the load" | 13h |

Not moved: 13d's "First benchmark numbers on a quiet machine" (its audio items are
measured with their candidates), and `throw_trace_bench` (with 12g).

## 7. Dead, duplicated and misdescribed

| Where | Line (first line) | Proposed |
|---|---|---|
| 12d | The unticked prose bullets from "a linux-host composition on io_uring;" to "`frame_allocator_source`: it decides whether the client's frames come from the" | Delete: superseded by the ticked "the host compositions and `vtr_app` (L)", which lists its deviations from "the notes below"; their one open question is the checkbox "Whether `alloc::arena_ref` is a `frame_allocator_source` (the client's frames" |
| 12d | The bullets from "JSON binding (M), after `json`: field descriptions, a `web::json<T>` parameter (415," to "HTTP caching (RFC 9111), last." | Become checkboxes under `web` (7; open work no count sees today). The JSON binding bullet is dropped as (a)'s duplicate; it says 422 for a body that is not a `T`, (a) says 400 with the member's path: (a) is the owner's later text |
| 12d and 13j | "WEB-6: `http2`'s `call_handler` is `noexcept` with no handler boundary, so a" and 13j's "HTTP/2's per-stream table" | One fix; WEB-6 is ticked citing 13j's item when it lands (indexes count it only then) |
| 13f | "SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash; the raw flash item of phase" | "phase 15" is wrong: raw flash is phase 12's (the closure proposal fixes it) |
| PLAN.md | "No blocking on hardware": "Phase 13b therefore runs every driver that has a QEMU device model" | 13f and 13k now |
| PLAN.md | Ordering: "13h's caller-specified arenas (under way)"; "The minimal API ... has priority"; "13j's E1 to E8 come before 12d's `web`" | Landed or overtaken (routing landed with E6 and E8 open); replaced by change 8 |
| PLAN.md | 13h's row: "not an M5 criterion except its correctness questions" | Contradicts `plan/milestones.md` M5 item 2 (question 6) |
| 12e | "It does not gate M5" | Contradicts M5 item 2 (change 4) |

No M5 criterion sits in phase 14 or 15: 15's items are board or owner parts, and 14's are
instance runs.

## 8. The ordering section, proposed text

Replaces PLAN.md's "## Ordering" from its first bullet to "Each phase starts with the
items carried into it", keeping the closing lines from "Repository upkeep" on, with that
bullet's text replaced as below.

```markdown
## Ordering

The owner's priority (2026-12-14): first the hello-web showcase (12g), complete; then
everything else before hardware, M5's criteria first; then hardware and the clouds.

- Linux with io_uring is a first-class target, not a later port. Every I/O abstraction has
  a Linux implementation, a no-OS implementation and a simulated one (see
  [plan/rules.md](plan/rules.md)), and Linux is where most development and debugging
  happens.
- Two build slots (Claude, 2026-12-14). Text-only work (research, decision drafts,
  reviews) runs beside both.
  1. **The showcase lane**, in this order; each part lands in `hello.cpp` as soon as
     what it needs is finished (the owner, 2026-12-14):
     1. 12g's decision record for the parts; (d) the `log` library, the display sink and
        hello-web logging through them; (b) time from NTP.
     2. The error page: 13j's T1, T2 and T6, then 12g's (b) async frames; 13j's T9,
        then 12g's (c) names in an image.
     3. (c) without h3: 13j's "HTTP/2's per-stream table" (under E8), ALPN h2 on the
        host's HTTPS, the X.509 DER writer, the self-signed certificate.
     4. (e): 11b's "IPv6 on the hosted sockets" (ahead of 11b's prototype; it does not
        wait for the verdict), the Linux host's mDNS part, then dual-stack hosts and
        `web::mdns` in hello.cpp.
     5. (a): 12d's `json`, then the binding.
     6. h3: 11b's prototype and verdict (moved forward; the verdict still comes before
        phase 11's HTTP/3, the owner, 2026-12-13), then phase 11's HTTP/3 with QPACK,
        its QPACK images, Alt-Svc on the server, and the single-protocol footprint
        check for h3.
     7. (f): one example; hello_web_https and hello_web_mdns deleted.
  2. **The M5 lane**, beside it: 13h's correctness questions (A5) first, then 13f in its
     file's order, then 13h's remaining backlog. When the showcase lane is free, it
     takes the order below.
- After the showcase, M5's criteria (`plan/milestones.md`, M5 definition) in this order:
  1. 13j's E6 and E8 to E11 (the tree exception-first, criterion 4).
  2. 13i, the heap (criterion 4). Its decision record first.
  3. 13f, then 13k (criteria 1 and 3). 13k's 4B and 5 items need 13f's PCIe, xHCI,
     SDIO and RP1 layers, and its Wi-Fi item its own crypto prerequisites.
  4. 13g (criterion 3: the code phases 14 and 15 run), its GICv3 and ACPI items first.
- Then every other phase before M5 (criterion 2), reorderable by interest, except:
  - 12d's rest: `compress`, `web`'s filters, OpenAPI and static files (on `fat`), the
    web-app rewrite on the router.
  - 12b's image and configuration items need `fat` and raw flash; its ACME client and
    OTLP sinks need `json` and 12g's `log`.
  - 12e comes after 13j and after phase 12's block and SD work.
  - 12f comes after 13j's E9 conversion of the stream sources, and before phase 11's
    connection pool, which is written on its factory concept.
  - 11c follows 11 and 11b. Its Windows items need the owner's VM.
  - 13c's Thread item needs 12c's multiple-interface item.
  - 13d's listening and ZO-fidelity items and 13e's ordering and bring-up are phase
    15's; neither blocks the software items.
  - Every item that needs the owner (approvals, the Windows VM runs, listening, root on
    this machine) is in phase 15 (M6), "The owner's items" (the owner, 2026-12-13).
  - Each phase starts with the items carried into it (open review findings, open items
    of merged ad-hoc branches).
- M5 is declared after `tools/ci.sh status last-line` passes on the tree that closes the
  last phase before it (that run also stands for M4's).
- Phases 14 (clouds, M7) and 15 (hardware, M6) come last, after M5, independently of each
  other. They write no new drivers or features: their code is in 13g and 13k (the
  owner, 2026-12-13).
- Standing work is in [plan/upkeep.md](plan/upkeep.md) and plan/tools.md (the tool
  requests from self-reviews, the ratchets, slow and load-sensitive tests). It belongs to
  no phase and gates no milestone; it takes a light slot when one is idle.
- From 6c on, a phase is declared done by the owner, after the `adversarial-review` skill
  has been run over it in a fresh session ([plan/rules.md](plan/rules.md)).
```

What the new order breaks or changes:
- The two lanes: the priority lane was the minimal API (landed); the other lane was 13f,
  then 13h. The showcase takes the first lane; the second keeps 13f and 13h's backlog.
- 13i's opening says it runs "after 13j's E1 to E8 and `web`'s routing, and its `pmr`
  resource lands before phase 12d's `json`". With question 2 yes, the `json` clause goes;
  with no, 13i jumps ahead of 13j's E8, against its own text.
- 13j's T items "run in the priority lane after 12d's (a)": that lane is now the
  showcase's, so the text holds, but T1's change to every promise lands while E8 and E9
  are open, beside the conversion that touches the same files.
- h3 written before 13j's E9 converts `quic` and `http` is new code that throws over
  libraries that still return failures as values (decision 0096 item 22 allows this until
  E9).
- If 11b's verdict accepts 0054, the showcase's h1 and h2 hosts (`web_host::https_server`)
  move to the new contract after the showcase lands: work done twice for part of the
  hosts.
- 13h no longer "runs next, ahead of 13f's remaining items": its standing work leaves it
  and its backlog shares the M5 lane.
- The showcase and 12d's web-app rewrite both change `platforms/web-host`; they cannot run
  in the two slots at once.

## Questions for the owner

1. Create phase 12g, the hello-web showcase, with the table in section 1, first in the
   order? Recommended: yes. 12d's `web` item holds about 800 lines today, most of them the
   showcase.
2. Drop `json`'s dependency on 13i's `pmr` resource? Recommended: yes. `json` is "a
   streaming reader and writer that don't allocate", and the binding reads into the
   request's arena (`research/web-minimal-api.md`: 413 "when the arena cannot hold it").
   Without the drop, 13i and through it 13j's E6 and E8 join the showcase chain.
3. Move 11b's prototype and verdict forward for h3? Recommended: yes, with h3 the
   showcase's last part, so every other part lands without waiting, and the prototype's
   measurements taken in the machine's quiet windows. The alternative, h3 on today's
   contract before the verdict, breaks your "written once" rule.
4. Include the error page's (b) async frames and (c) names in images in the showcase,
   pulling 13j's T1, T2, T6 and T9 with them? Recommended: yes; they are what the demo's
   failing route shows.
5. Move 13h's standing work out of the phases: tool requests to plan/tools.md, ratchets
   and slow tests to `plan/upkeep.md`, gating no milestone? Recommended: yes. The
   alternative, one file (`plan/upkeep.md`), grows it from 114 lines to about 800.
6. Is the rest of 13h an M5 criterion? `plan/milestones.md` says every phase but 14 and 15;
   PLAN.md's row says only its correctness questions. Recommended: the milestone wins; 13h
   keeps 93 finite items with an exit criterion, and its row is fixed.
7. Adopt the 13f, 13k and 15 boundary into `plan/rules.md`, with the moves in section 3?
   Recommended: yes.
8. Move 12e's design to design/txstore.md, its owner's decisions included (and
   `plan/rules.md`'s line naming the phase file)? Recommended: yes.
9. 12b: keep the post-quantum item in a new "Security" section with phase 10's carried
   security items, move health endpoints to 12d and the DHCPv4 server from 13g to 12c?
   Recommended: yes.
10. Put every open "numbers on a quiet machine" item in 13k's measurements now (section
    6)? Recommended: yes, extending the closure proposal's question 3.
11. Approve section 8 as PLAN.md's ordering? Recommended: yes, applied in the commit that
    makes the moves.
