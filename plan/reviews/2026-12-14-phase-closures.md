# Phase closures: a proposal for the owner (2026-12-14)

Index: ids none. Subject: Which phases close now under the 2026-12-14 closing rule, and where each leftover item goes.

Approved by the owner (2026-12-14): all six questions as recommended. Applied together
with the reorganization proposal (`plan/reviews/2026-12-14-plan-reorganization.md`).

The rule (`plan/rules.md`, "What a tick claims", the owner, 2026-12-14): a phase closes
when its goal is met, not when its last item is. Its leftover items move, word for word,
into the phase that will do them, and the file moves to `plan/done/`. Each closure is
the owner's to approve. Nothing below has moved yet.

Read at main 8c95fd1a. Item counts are checkbox lines (`- [ ]`), sub-items included;
line numbers are the phase files' at that commit.

## Summary

| Phase | Goal met? | Recommendation | Open items | Where they go |
|---|---|---|---|---|
| 10 | Yes: M4 declared 2026-12-13 | Close now | 20 (5 top-level) | 12b, 12c, 13g, 13k, 15; 4 ticked in place; 3 dropped (carried elsewhere) |
| 11 | No: HTTP/3 and the pool not started | Stays open | 31 | - |
| 11b | No: not started | Stays open | 11 | - |
| 11c | No: not started | Stays open | 3 | - |
| 12 | All but raw flash | Close after raw flash, or now if raw flash moves to 13f (question 2) | 8 | 12b, 13g, 13k; raw flash to 13f |
| 12b | No: not started | Stays open | 15 | - |
| 12c | No: not started | Stays open | 23 | - |
| 12d | No: `web`'s routing landed; `compress`, `json` and the rest of `web` open | Stays open | 57 | - |
| 12e | No: not started | Stays open | 20 | - |
| 12f | No: decision 0106 drafted, nothing built | Stays open | 11 | - |
| 13 | No: PPS, GNSS, NTPv5, NTS, PTP open | Stays open | 19 | - |
| 13b | Yes: every item ticked; the file is a stub | Close now | 0 | nothing to move |
| 13c | No: not started | Stays open | 16 | - |
| 13d | No: components merged, 31 items open | Stays open | 31 | - |
| 13e | No: the board is not ready to order | Stays open | 33 | - |
| 13f | No: BCM2837 blocks, PCIe, xHCI, SDIO, SPI NOR open | Stays open | 79 | - |
| 13g | No: not started (one item done from 13b) | Stays open | 22 | - |
| 13h | No: waves 2 to 4 under way | Stays open | 218 | - |
| 13i | No: not started | Stays open | 15 | - |
| 13j | No: E1 to E5, E4b and E7 landed; E6, E8 to E11 open | Stays open | 75 | - |
| 13k | No: not started | Stays open | 26 | - |
| 14 | No: starts after M5 | Stays open | 6 | - |
| 15 | No: starts after M5 | Stays open | 30 | - |

## Phase 10: Crypto, X.509, TLS (M4)

Goal: crypto, X.509 and TLS, and M4 (PLAN.md's row; the file's exit criteria: "M4
reached"). Met: M4 was declared on 2026-12-13 (`plan/milestones.md`, M4 definition). The
items that meet it are ticked: the AEADs, curves, signatures and DRBG (lines 14 to 22),
X.509 (61), the TLS state machines and record layer (70 to 86), write options and
`tls-stream` (130), HTTPS and the plaintext footprint (138), M4 itself (253) with M4R-1
to 11 and M4RR-1 to 7, and the external evidence (402 to 429).

Recommendation: close now.

Three kinds of open lines:
- group headings whose work is all landed, open only because a sub-item is: tick them
  once their open sub-items move;
- items done elsewhere or carried twice: tick or drop, with the citation;
- real leftovers: move.

| Line | Item (first line) | Destination | Why |
|---|---|---|---|
| 6 | "Established primitives only, constant-time, with CPU acceleration selected at" | Tick in place | A group: every primitive landed; its open sub-items move below |
| 9 | "`crypto` skeleton, the `security` area, SHA-256/384/512, HMAC, HKDF" | Tick in place | Landed in 0ea7218d (`sha2.hpp`, `hmac.hpp`, `crypto_bench`); only its numbers are open, and P10C-12 (line 51) carries them |
| 23 | "The review of crypto and x509 (`plan/reviews/2026-12-11-p10-crypto-x509.md`," | Tick in place | A group; its two open sub-items move below |
| 42 | "the AArch64, Cortex-M33 and RV32 builds checked, once valgrind or an" | 12b, Carried over from phase 10 | P10C-7's remainder: constant-time checking on the other targets is hardening; 12b holds the next crypto work (ML-KEM, line 66 there) |
| 51 | "P10C-12: benchmark numbers, on a quiet machine (2026-12-11: load 30 to 65 all" | 13k, "Measurements that need no board" | A review finding; one home for every "numbers on a quiet machine" leftover (question 3) |
| 57 | "The constrained profiles, which have no TRNG under QEMU (the AN505 has none;" | Drop | Carried already: 13f line 464, "The RP2350 TRNG against a register model" |
| 66 | "TLS 1.3 state machines, record layer, ALPN and resumption behind a crypto-provider" | Tick in place | Every sub-item is ticked; P10T-5's open sub-item moves below |
| 121 | "A test of the server's `c_ap_` wipe (none yet: the same secret stays in its" | 12b, Carried over from phase 10 | P10T-5's remainder (a review finding), with the other secret-handling work |
| 128 | "Interoperability testing, fuzzing and an independent security review before any" | 12b, Carried over from phase 10 | Interop and fuzzing are done (lines 402 to 429); the independent security review is left, and 12b is the hardening phase |
| 144 | "Carried from phase 9's review (Claude, under the delegation, 2026-12-11; ids in" | Tick in place | A group; its two open sub-items move below |
| 181 | "Benchmark numbers for the phase 9 paths (steering, segmentation, SYN cookies, TCP" | 13k, "Measurements that need no board" | P9R-14 and P9D-13; same home as line 51 |
| 184 | "Hazards recorded, no fix possible in the design: two IPv6 reassembly slots an" | 12c, Carried over from phase 10 | P9V6-16, P9A-16, P9R-3, P9R-10: network-library findings; 12c is the network phase. If each hazard is already in its README (the ip and netstack READMEs name the reassembly slots), tick it instead |
| 247 | "The GitHub workflows run: not pushed (pushing is the owner's), so neither" | 15, "The owner's items" | Needs the owner's push. 13f line 74 ("QEMU 11 in CI: the GitHub workflows ...") waits on the same run |
| 249 | "`tools/ci.sh status last-line` shows everything passed at one tree. The" | Drop | An M5 criterion already: `plan/milestones.md`, M5 definition item 5 ("That run also stands for M4's"). Alternative: keep it as an item of 13k, the last M5 phase (question 4) |
| 270 | "The AArch64 TLS image tested (no test runs it)." | 13g, Carried over from phase 10 | An AArch64 image on QEMU `virt`; 13g is the Arm virtual-machine phase |
| 297 | "A test that observes these wipes (none can today: they are `crypto::wipe`'s" | 12b, Carried over from phase 10 | M4R-3's remainder, beside line 121 |
| 338 | "`abort()` on those platforms exercised: no TLS build on them yet." | 13k, "Microcontrollers" | M4R-11's remainder: needs a TLS build on `mps2-an505` and `riscv32-virt` |
| 386 | "From the gap review (`plan/reviews/2026-12-11-gaps/`; placed by Claude under the" | Tick in place | A group; its two open sub-items resolve below |
| 391 | "The other half of this item, AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`:" | Drop | Carried already: phase 13 line 111, "AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`" |
| 394 | "The handshake runs through an interface that either a record layer or QUIC can" | Tick in place | GAP-8 is done in phase 11: `tls::with_quic` and `quic::tls_session` (decision 0075; phase 11 lines 71 to 84) give CRYPTO per level, secrets per level, transport parameters and ALPN; header protection is phase 11 line 52. Tick it, not drop it: `tools/indexes.py` counts GAP-8 fixed only through a ticked citation |

Also in the file:
- "Decision to close: crypto provider contracts (decision 0045, proposed)." Phase 15's
  A4 (settle the `proposed` records) carries it; nothing to move.
- A moved sub-item loses its parent's context. Each moves under a one-line bullet that
  names its parent ("From phase 10, P10C-7:"), its own text unchanged.

## Phase 12: Storage

Goal: block devices, NVMe, partitions, FAT, exFAT and raw flash (PLAN.md's row; exit
criteria: "the storage libraries above are done on QEMU's devices and against the memory
device's fault injection, and raw flash has its three implementations"). Met except raw
flash: `block`, `block_file`, virtio-blk, `partition`, `fat`, `nvme` and `exfat` are
ticked (lines 8 to 29), reviewed (34), with every review fix but one benchmark's numbers
ticked (40 to 85), and the fault injection and crash sweeps ticked (88 to 105).

Recommendation: close after raw flash (line 106), or now if the owner moves raw flash to
13f (question 2). Raw flash waits on 13f anyway: two of its three implementations are
13f's SPI NOR on QEMU (13f line 298) and the RP2350 QSPI model.

| Line | Item (first line) | Destination | Why |
|---|---|---|---|
| 5 | "`block`, virtio-blk, `nvme` (QEMU's emulated controller), `partition`, `fat`, `exfat`." | Tick in place | A group; every sub-item ticked, remainders move below |
| 24 | "Interrupts, more than one I/O queue pair, and Abort (README "Not" | 13g, "Clouds, ahead of the real instances" | AWS's block storage is NVMe; 13g writes the clouds' code |
| 30 | "Linked into a bootable image and run on QEMU (storage-demo uses fat; a" | 12b, Carried over from phase 12 | 12b's image and configuration items are the next storage users in an image |
| 33 | "The benchmark's first numbers (not measured: the machine was loaded)." | 13k, "Measurements that need no board" | exFAT's numbers; same home as phase 10's |
| 40 | "Fix the storage review's findings, each with a test that fails first:" | Tick in place | Every fix is ticked; line 79 moves. P12S-36's "partial" (line 72) is prose about an unreachable defence, no item: it stays in the done file |
| 79 | "The benchmark's numbers (not recorded: the machine was loaded)." | 13k, "Measurements that need no board" | FAT's append benchmark (P12S-40) |
| 88 | "Power-loss and corruption fault injection for storage." | Tick in place | Every sub-item ticked |
| 106 | "Raw flash and a power-loss-safe filesystem for it, compatible with littlefs. These" | 13f, after the SPI NOR item (if the owner agrees) | It needs 13f's SPI NOR and the RP2350 QSPI model. Moving it also fixes 13f line 298's stale "the raw flash item of phase 15" |

If raw flash moves, PLAN.md's ordering line "12b's image and configuration items need
phase 12's `fat` and raw flash" names 13f for raw flash.

## Phase 13b: Boards on emulation

Goal: the boot path, the devices the board compositions use, and the M1 app on QEMU
`raspi3b`, `xlnx-zcu102` and `q35`, each with its twin and footprint gate. Met: every
item is ticked (`plan/done/phase-13b-emulated-devices.md`), and PLAN.md's row says
"Items complete (2026-12-13)".

What `plan/phase-13b-emulated-devices.md` holds: a 32-line stub with no checkbox. It
says the body moved to the done file on 2026-12-13, that the body's unticked sub-items
were placed in 13f ("Carried from 13b", "Moved at 13b's close") and phase 15 ("Moved
from 13b"), and that the phase "closes only after the last line
(`tools/ci.sh status last-line`) and the M5 review". It also keeps the phase's "Decisions
to close" (first physical NICs) and its exit criteria.

Recommendation: close now. Its two close conditions are M5's own (`plan/milestones.md`,
M5 definition items 2 and 5), so under the new rule they no longer hold the phase open.
Delete the stub, point PLAN.md's row at the done file, and set the row to Done. The
"first physical NICs" decision needs no move: `plan/decisions-and-risks.md` lists it
(closed on QEMU by decision 0060, proposed; verified on a real NIC in 15).

## Status rows in PLAN.md that are wrong today

| Phase | The row says | The file shows |
|---|---|---|
| 10 | "M4 declared ... Open: benchmark numbers, ..." | Becomes Done if question 1 is yes |
| 12 | "review fixes and raw flash are open" | Every review fix is ticked; one benchmark's numbers and raw flash are open |
| 12d | "Not started" | 51 ticked: `uri`, the routing core, coroutine handlers, the host compositions with `vtr_app`, the run command; reviewed (URI-, WEB-) |
| 12f | "Not started" | Decision 0106 drafted and the owner's answers recorded (2 ticked) |
| 13b | Links the stub; "Done once last-line passes ..." | Links the done file and says Done if question 5 is yes |
| 13d | "29 open items carried" | 31 open; a hand count (`plan/rules.md` forbids them) |
| 13e | "28 items open" | 33 open; a hand count |
| 13g | "Not started" | One item ticked (`pl011` and `gicv2` in `hal/arm`, done for 13b) |
| 13h | "Not started" | 113 ticked: waves 1 to 3 largely landed |
| 13j | "Not started" | E1 to E5, E4b and E7 ticked (59 ticked lines) |

Not checked: 13f's "partial (no review yet)" against the reviews since.

## Questions for the owner

1. Close phase 10 now, with the moves in its table? Recommended: yes. M4 is declared,
   and every leftover has a phase that will do it.
2. Move raw flash (phase 12, line 106) to 13f after its SPI NOR item, and close phase 12
   now? Recommended: yes. Raw flash needs 13f's SPI NOR and the RP2350 QSPI model, so
   phase 12 would otherwise stay open only to wait on 13f.
3. Put every "first numbers on a quiet machine" leftover in 13k's "Measurements that
   need no board"? Recommended: yes, one item per library. They need a quiet machine,
   not their phase's code, and one place lets one measuring session take them all. The
   other phases' open numbers (11's http2, quic and pipelining, 13's ntp, 13f's sd,
   sdhci and lan95xx) can follow when their phases close.
4. Drop phase 10's last-line item (line 249), since M5's definition item 5 holds it?
   Recommended: yes. The alternative is an item in 13k, the last M5 phase.
5. Close 13b now: delete the stub, point the row at the done file, mark it Done?
   Recommended: yes. Its close conditions (the last line and the M5 review) are M5's.
6. Fix the status rows above (12d, 12f, 13g, 13h, 13j "Not started"; the hand counts in
   13d and 13e)? Recommended: yes, in the commit that makes the moves, or by the
   generated "What's left" being built now.
