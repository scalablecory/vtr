# Review reports

Each report is a fresh-session review (the `adversarial-review` skill, or a review the
owner asked for). Its findings carry ids, which the phase files cite when they place a
finding as an item, mark it fixed or carry it on. The reports are not edited after they
land: whether a finding is still open is the plan's to say, and this index counts it.

Counted 2026-12-11, on main at `df2cee94` plus the navigability branch. Update a row when
a finding's item is ticked, and add one per new report.

| Report | Subject | Date | Findings | Open |
|---|---|---|---|---|
| [2026-12-09-s4-s6.md](2026-12-09-s4-s6.md) | Code and agent sessions S4 to S6: NTP, floating point, the test harness, CI and gate tooling, navigability, plan documents | 2026-12-09 | 35 code (C-), 19 process (S-, R-, P-) | 16 (C-NTP2, C-NTP3, C-FMA2, C-T1 to C-T5, C-G1 to C-G3, C-G8 to C-G10, C-O6, C-I3: not cited by the plan) |
| [2026-12-09-ntp-math.md](2026-12-09-ntp-math.md) | The `ntp-math` libraries (fmath, wide, linalg, timebase, estimation, robust, servo, stability, clocksim, gpsdo) | 2026-12-09 | 16 (NM-) | 0 |
| [2026-12-09-coro-alloc.md](2026-12-09-coro-alloc.md) | The allocator family and coroutine frame allocation | 2026-12-09 | 14 (CA-) | 0 |
| [2026-12-09-m3-net.md](2026-12-09-m3-net.md) | M3: networking and I/O in phase 8 | 2026-12-09 | 13 (M3N-) | 1 (M3N-12, NEON on an Arm host, phase 15) |
| [2026-12-09-m3-arch.md](2026-12-09-m3-arch.md) | M3: the second architecture and the constrained profile | 2026-12-09 | 11 (M3A-) | 0 |
| [2026-12-09-m3-time.md](2026-12-09-m3-time.md) | M3: time and numerics | 2026-12-09 | 18 (M3T-) | 0 |
| [2026-12-10-riscv.md](2026-12-10-riscv.md) | `hal/riscv` and `platforms/riscv32-virt` | 2026-12-10 | 9 (RV-) | 0 |
| [2026-12-11-p9-rules.md](2026-12-11-p9-rules.md) | Phase 9: the architectural rules across the phase | 2026-12-11 | 18 (P9R-) | 3 (P9R-3, P9R-10, P9R-14; phase 10) |
| [2026-12-11-p9-tcp.md](2026-12-11-p9-tcp.md) | Phase 9: TCP | 2026-12-11 | 12 (P9T-) | 0 |
| [2026-12-11-p9-devices.md](2026-12-11-p9-devices.md) | Phase 9: virtio-net and flow steering | 2026-12-11 | 13 (P9D-) | 1 (P9D-13, benchmarks; phase 10) |
| [2026-12-11-p9-apps.md](2026-12-11-p9-apps.md) | Phase 9: DNS, mDNS, DHCP, HTTP | 2026-12-11 | 19 (P9A-) | 1 (P9A-16; phase 10) |
| [2026-12-11-p9-ipv6.md](2026-12-11-p9-ipv6.md) | Phase 9: IPv6 | 2026-12-11 | 20 (P9V6-) | 1 (P9V6-16; phase 10) |
| [2026-12-11-p10-crypto-x509.md](2026-12-11-p10-crypto-x509.md) | Phase 10: crypto and x509 | 2026-12-11 | 14 (P10C-) | 14 (phase 10) |
| [2026-12-11-p12-storage.md](2026-12-11-p12-storage.md) | Phase 12: block, virtio-blk, nvme, partition, fat, exfat | 2026-12-11 | 23 (P12S-) | 23 (phase 12) |
| [2026-12-12-m4-web-app-https.md](2026-12-12-m4-web-app-https.md) | M4: the web app over HTTP and HTTPS at once (repros: `.patch` beside it) | 2026-12-12 | 11 (M4R-) | 11 (not yet placed; phase 10) |
| [2026-12-12-p11-quic.md](2026-12-12-p11-quic.md) | Phase 11: the QUIC transport | 2026-12-12 | 12 (P11Q-) | 12 (not yet placed; phase 11) |
| [2026-12-11-p13-time.md](2026-12-11-p13-time.md) | Phase 13: precision time | 2026-12-11 | 15 (P13T-) | 15 (phase 13) |
| [2026-12-11-p13b-devices.md](2026-12-11-p13b-devices.md) | Phase 13b: devices and boards | 2026-12-11 | 14 (P13B-) | 14 (phase 13b) |
| [2026-12-12-p13b-sd-lan95xx.md](2026-12-12-p13b-sd-lan95xx.md) | Phase 13b: SD card driver, SDHCI, LAN95xx, the HID keyboard, the Pi twins (repros: `.patch` and `-mutations.json` beside it) | 2026-12-12 | 19 (P13BS-) | 19 (not yet placed; phase 13b) |
| [2026-12-11-gaps/](2026-12-11-gaps/README.md) | Gaps: protocols, radio, io_uring, I/O backends, buffers, streams, parsing, testing | 2026-12-11 | 37 (GAP-) | 36 (all but GAP-24, the owner's ruling on Meshtastic; placed in phases 10 to 14, 11b and 13c) |
| [2026-12-11-navigability.md](2026-12-11-navigability.md) | How well an agent finds its way in the code base | 2026-12-11 | 7 (numbered) | 4 (1, 3; 4 and 5 partial; `plan/upkeep.md`) |
| [2026-12-13-agent-workability/](2026-12-13-agent-workability/README.md) | What keeps the code base workable for agents and what is degrading: organization, comments, separation of concerns, anti-patterns, documents, past sessions, rules and skills | 2026-12-13 | 42 (AW-), 11 rule proposals (R-) | 42 (not yet placed; backlog in its chapter 12) |

## How the open findings were counted

- A finding is open unless the plan marks it fixed. "The plan" is the open phase files
  (`plan/phase-*.md`), the upkeep list (`plan/upkeep.md`), the finished phases
  (`plan/done/`) and, for the review that ran on
  an ad-hoc branch, its branch document (`plan/adhoc/review-s4-s6.md`).
- Marked fixed: the finding's id appears in a ticked item (`- [x]`) or with "done" beside
  it, and in no unticked item that carries it on. An id in a ticked item whose text
  carries it elsewhere ("carried to phase 9") counts where it was carried. A range ("P9T-1
  to 12") counts each id in it.
- Open: the id is in an unticked item (placed, not yet fixed; this includes hazards
  recorded as unfixable, such as P9V6-16), or the plan never cites it. The s4-s6
  report's 16 open code findings are of the second kind: the branch fixed tooling
  (`SKIP`, zero-case failure, the hooks) without citing ids, so some of them may be done.
- A finding whose own fix is ticked counts as fixed even when a follow-up item remains
  (M3N-11: its fix is done in phase 9; the related gather item is in phase 11).
- Findings are counted by distinct id in the report. The s4-s6 report's 46 session-lapse
  rows (L-) are evidence for its recommendations, not findings, and are not counted.
- The ids were collected with a script over the plan files; each open count was then read
  in its phase file.
