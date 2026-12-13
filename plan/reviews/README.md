# Review reports

Each report is a fresh-session review (the `adversarial-review` skill, or a review the
owner asked for). Its findings carry ids, which the phase files cite when they place a
finding as an item, mark it fixed or carry it on. The reports are not edited after they
land: whether a finding is still open is the plan's to say, and this index counts it.

Counted 2026-12-11, on main at `df2cee94` plus the navigability branch. Recounted on
2026-12-13 (phase 13h A2) for the rows of the reports since then and of those whose
findings were placed since (P10C, P12S, M4R, P11Q, P13T, P13B, P13BS, navigability): a
script listed each id that is in an unticked item or that the plan never cites, and each
was then read in its phase file. The other rows are as counted on 2026-12-11. Update a
row when a finding's item is ticked, and add one per new report.

The audio and Contour reviews of the `smartvektor-patents` branch number few or none of
their findings; their outcomes are in that branch's documents
([plan/adhoc/smartvektor-patents.md](../adhoc/smartvektor-patents.md) and its
companions) and their open work in [phase 13d](../phase-13d-audio.md). "Unnumbered" in
the table means the open count cannot be taken by id.

| Report | Subject | Date | Findings | Open |
|---|---|---|---|---|
| [2026-12-09-s4-s6.md](2026-12-09-s4-s6.md) | Code and agent sessions S4 to S6: NTP, floating point, the test harness, CI and gate tooling, navigability, plan documents | 2026-12-09 | 35 code (C-), 19 process (S-, R-, P-) | 16 (C-NTP2, C-NTP3, C-FMA2, C-T1 to C-T5, C-G1 to C-G3, C-G8 to C-G10, C-O6, C-I3: not cited by the plan) |
| [2026-12-09-ntp-math.md](2026-12-09-ntp-math.md) | The `ntp-math` libraries (fmath, wide, linalg, timebase, estimation, robust, servo, stability, clocksim, gpsdo) | 2026-12-09 | 16 (NM-) | 0 |
| [2026-12-09-coro-alloc.md](2026-12-09-coro-alloc.md) | The allocator family and coroutine frame allocation | 2026-12-09 | 14 (CA-) | 0 |
| [2026-12-09-m3-net.md](2026-12-09-m3-net.md) | M3: networking and I/O in phase 8 | 2026-12-09 | 13 (M3N-) | 1 (M3N-12, NEON on an Arm host, phase 15) |
| [2026-12-09-m3-arch.md](2026-12-09-m3-arch.md) | M3: the second architecture and the constrained profile | 2026-12-09 | 11 (M3A-) | 0 |
| [2026-12-09-m3-time.md](2026-12-09-m3-time.md) | M3: time and numerics | 2026-12-09 | 18 (M3T-) | 0 |
| [2026-12-10-riscv.md](2026-12-10-riscv.md) | `hal/riscv` and `platforms/riscv32-virt` | 2026-12-10 | 9 (RV-) | 0 |
| [2026-12-10-stream-filter-design.md](2026-12-10-stream-filter-design.md) | Connectable streaming filters for a software ZO | 2026-12-10 | 6 (SF-) | 6 (phase 13d) |
| [2026-12-10-zo-hardware.md](2026-12-10-zo-hardware.md) | Hardware and fidelity audit of the software ZO plan | 2026-12-10 | 6 (HZ-) | 6 (HZ-1 to 5 in phase 13d; HZ-6 not cited by the plan) |
| [2026-12-11-audio-model.md](2026-12-11-audio-model.md) | The software-only audio model | 2026-12-11 | 2 (AM-) | 0 |
| [2026-12-11-conditioning-boundaries.md](2026-12-11-conditioning-boundaries.md) | The conditioning search boundary | 2026-12-11 | 3 (CB-) | 0 |
| [2026-12-11-eq-profile.md](2026-12-11-eq-profile.md) | The first EQ profile design | 2026-12-11 | 4 (EQ-) | 4 (phase 13d) |
| [2026-12-11-section-refactor.md](2026-12-11-section-refactor.md) | Section extraction and transitions in the audio model | 2026-12-11 | 3 (RF-) | 1 (RF-3, not cited by the plan) |
| [2026-12-11-wav-composition.md](2026-12-11-wav-composition.md) | WAV and file-audio composition | 2026-12-11 | unnumbered | not counted |
| [2026-12-11-zo-digitization.md](2026-12-11-zo-digitization.md) | Software-ZO digitization audit | 2026-12-11 | 2 (ZD-) | 2 (phase 13d) |
| [2026-12-11-p9-rules.md](2026-12-11-p9-rules.md) | Phase 9: the architectural rules across the phase | 2026-12-11 | 18 (P9R-) | 3 (P9R-3, P9R-10, P9R-14; phase 10) |
| [2026-12-11-p9-tcp.md](2026-12-11-p9-tcp.md) | Phase 9: TCP | 2026-12-11 | 12 (P9T-) | 0 |
| [2026-12-11-p9-devices.md](2026-12-11-p9-devices.md) | Phase 9: virtio-net and flow steering | 2026-12-11 | 13 (P9D-) | 1 (P9D-13, benchmarks; phase 10) |
| [2026-12-11-p9-apps.md](2026-12-11-p9-apps.md) | Phase 9: DNS, mDNS, DHCP, HTTP | 2026-12-11 | 19 (P9A-) | 1 (P9A-16; phase 10) |
| [2026-12-11-p9-ipv6.md](2026-12-11-p9-ipv6.md) | Phase 9: IPv6 | 2026-12-11 | 20 (P9V6-) | 1 (P9V6-16; phase 10) |
| [2026-12-11-p10-crypto-x509.md](2026-12-11-p10-crypto-x509.md) | Phase 10: crypto and x509 | 2026-12-11 | 14 (P10C-) | 1 (P10C-12, benchmark numbers; phase 10) |
| [2026-12-11-p10-tls.md](2026-12-11-p10-tls.md) | Phase 10: TLS 1.3, `tls-stream` and HTTPS | 2026-12-11 | 6 (P10T-) | 0 (a gap of P10T-5, a test of the server's `c_ap_` wipe, is open in phase 10) |
| [2026-12-11-p12-storage.md](2026-12-11-p12-storage.md) | Phase 12: block, virtio-blk, nvme, partition, fat, exfat | 2026-12-11 | 23 (P12S-) | 0 |
| [2026-12-12-m4-web-app-https.md](2026-12-12-m4-web-app-https.md) | M4: the web app over HTTP and HTTPS at once (repros: `.patch` beside it) | 2026-12-12 | 11 (M4R-) | 0 |
| [2026-12-12-m4-rereview.md](2026-12-12-m4-rereview.md) | M4 again, after the fixes for M4R-1 to 11 | 2026-12-12 | 7 (M4RR-) | 0 |
| [2026-12-12-p11-quic.md](2026-12-12-p11-quic.md) | Phase 11: the QUIC transport | 2026-12-12 | 12 (P11Q-) | 0 |
| [2026-12-12-p11-tls-quic-h2.md](2026-12-12-p11-tls-quic-h2.md) | Phase 11: TLS's QUIC mode, QUIC's TLS adapter, HTTPS over HTTP/2 | 2026-12-12 | 20 (P11T-) | 1 (P11T-12; phase 11) |
| [2026-12-11-p13-time.md](2026-12-11-p13-time.md) | Phase 13: precision time | 2026-12-11 | 15 (P13T-) | 0 |
| [2026-12-11-p13b-devices.md](2026-12-11-p13b-devices.md) | Phase 13b: devices and boards | 2026-12-11 | 14 (P13B-) | 8 (P13B-2, 3, 5 to 8: checks on the boards, phase 15; P13B-9, 10: not cited by the plan) |
| [2026-12-12-p13b-sd-lan95xx.md](2026-12-12-p13b-sd-lan95xx.md) | Phase 13b: SD card driver, SDHCI, LAN95xx, the HID keyboard, the Pi twins (repros: `.patch` and `-mutations.json` beside it) | 2026-12-12 | 19 (P13BS-) | 3 (P13BS-7, phase 15; P13BS-10, 13, phase 13f) |
| [2026-12-12-p13b-gem-phy.md](2026-12-12-p13b-gem-phy.md) | Phase 13b: Cadence GEM, MDIO and the PHY, the zcu102's entropy | 2026-12-12 | 18 (P13BG-) | 2 (P13BG-7, phase 15; P13BG-12, phase 13f) |
| [2026-12-12-p13b-usb-rpi.md](2026-12-12-p13b-usb-rpi.md) | Phase 13b: the USB host stack, DWC2 and the Raspberry Pi compositions | 2026-12-12 | 16 (P13BU-) | 2 (P13BU-11, phase 15; P13BU-13, phase 13f) |
| [2026-12-12-bass-dynamics.md](2026-12-12-bass-dynamics.md) | Bass dynamics (`audio-dynamics` and its stages) | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-api.md](2026-12-12-contour-api.md) | The Contour API, before implementation | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-api-code.md](2026-12-12-contour-api-code.md) | The Contour API's implementation | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-artifact-api.md](2026-12-12-contour-artifact-api.md) | The Contour artifact API, before implementation | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-artifact-analyzers.md](2026-12-12-contour-artifact-analyzers.md) | The Contour artifact analyzers (draft) | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-artifact-runtime.md](2026-12-12-contour-artifact-runtime.md) | The Contour artifact runtime (draft) | 2026-12-12 | unnumbered | not counted |
| [2026-12-12-contour-rename.md](2026-12-12-contour-rename.md) | The Contour source and package rename | 2026-12-12 | unnumbered | not counted |
| [2026-12-11-gaps/](2026-12-11-gaps/README.md) | Gaps: protocols, radio, io_uring, I/O backends, buffers, streams, parsing, testing | 2026-12-11 | 37 (GAP-) | 36 (all but GAP-24, the owner's ruling on Meshtastic; placed in phases 10 to 14, 11b and 13c) |
| [2026-12-11-navigability.md](2026-12-11-navigability.md) | How well an agent finds its way in the code base | 2026-12-11 | 7 (numbered) | 3 (1: the remaining splits, phase 13h D3 and D7; 4 and 5 partial: `## Files` in phase 13h D17, the short opening in `plan/upkeep.md`) |
| [2026-12-13-agent-workability/](2026-12-13-agent-workability/README.md) | What keeps the code base workable for agents and what is degrading: organization, comments, separation of concerns, anti-patterns, documents, past sessions, rules and skills | 2026-12-13 | 44 (AW-), 11 rule proposals (R-) | not counted (placed in [phase 13h](../phase-13h-workability.md) by backlog item, not by id) |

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
