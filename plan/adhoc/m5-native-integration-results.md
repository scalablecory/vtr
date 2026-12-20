# Native TCP close integration evidence

2026-12-20. Native-only candidate rooted checked main cb79041d passes its affected
integration checks and final192-entry closure:190kills and2expected survivors.
Branch codex/m5-native-close-integration is ready for lead review/merge. Runtime
source is190d1540; the final report-only tip is supplied in the handoff. Prototype
codex/m5-holes remains755e5681, with frozen artifacts untouched. No contract adoption,
performance verdict, phase change or M5 closure is implied.

## Boundary and correction

Original native-only commits1c02791f/e02853dc/37d3035f/e5d48e1e/7bb945cd became
b370df1d/6fd3f79b/88832c34/c846b0f8/7bcd9f45. The one CHANGELOG context conflict
kept native-close entries and excluded the prototype held-buffer note. No prototype
parents, HTTP adapter, buffer/pool changes or benchmark implementation were imported.
The candidate uses main's buffer, pool, async-io and held-buffer dependencies.

Local close/abort promptly completes pending application reads/writes independently
of FIN drain. Direct-delivery bytes are captured before ordinary wake can remove the
reader/release its slot; their lease/count survive queued cancellation and detach.
Completed writes retain success. Application CLOSE reports accepted unread/late
payload loss with a peer-visible reset, while shutdown_write retains normal half-close.
Duplicates, out-of-window data, ACK/FIN and already-delivered ownership have controls.
RFC9293 section3.6.1 SHLD-3 remains a conditional SHOULD, not a MUST or ban on half-close.

Integration found a real inactive cost: common wait_node.closed widened a UDP caller's
initializer from movb to movw and grew DHCP/DNS/NTP coroutine symbols2bytes despite
unchanged sizeof. Commit200c4be2 confines read-close state to existing read_wait_node
and write-close state beside write_awaiter.done_. detach_conn uses its existing exact
reader cast and write_op pointer, set before native writer registration and valid
while writer is registered. Registration/cancellation and slot layouts are unchanged.
Delivered-read and completed-write precedence remain. Commit190d1540 records only
the gate's five-space trailing-comment alignment; no code token or line count changed.

Refined focused checks passed all61native,5TCP orphan and2native orphan cases on
both compilers. GCC25steps14.2s, cases0.4/0.1/0.1s, real15.15s; Clang26steps22.7s,
cases0.2/0.1/0.1s, real23.51s. No assertion was weakened. No public API was removed.

## Complete affected gates and compositions

Durable evidence is under /tmp/vtr-m5-native-integration-scratch. The initial
7bcd9f45 complete TCP/netstack gate passed809.45s. Its netstack/shared results are
historical after the marker refinement. Pure TCP stages remain valid: actual17/10
built-object test closures consume none of the three changed netstack files, and
their sources/configuration are unchanged. Retained TCP gate results:

| Pure TCP stage | Result |
|---|---|
| GCC/Clang |106steps3.9/4.2s;14registrations each0.7/0.7s |
| ASan |114steps4.5s;14registrations1.8s |
| Release/standalone |5.3s; configure0.4/build42.2/tests5.7s |

The COMPLETE refined netstack gate, `check.py gate netstack --base cb79041d --standalone`,
owning27163 actualexit0, passed every required step. refined-netstack-gate.log records
real689.63/user2819.54/sys127.96s, build6/tidy4/nice5, sole worker.

| Refined gate stage | Result |
|---|---|
| Shared |6specs4.1s; format10files/1comment-alignment rewrite0.2s; source13files0.2s; tidy62TUs136.9s; deps112.7s |
| GCC |110steps60.5s;19registrations1.6s |
| Clang |110steps88.5s;19registrations1.6s |
| ASan |113steps140.2s;19registrations3.2s |
| Release/standalone |6.0s; configure0.6/build68.3/tests12.0s |
| Link probes |KVM20steps7.5s; A6420steps6.9s; A64-kernel23steps15.9s; Cortex-M3323steps11.1s; RV3223steps10.5s |

The rewritten header was reread. Input verification found exactly that whitespace
change before190d1540; it does not justify another source/static/gate replay. All
following compositions passed against refined source, with explicit consumed targets
and no whole-tree fallback:

| Log | Named build | Functional result | External real |
|---|---|---|---:|
| refined-pages-twin.log |4steps35.4s |4cases,0failed0.1s |35.71s |
| refined-kvm-qemu.log |8steps11.8s |hello_web_qemu17.8s; m1_uefi21.7s/readiness12.89s |51.47s |
| refined-a64-qemu.log |8steps12.0s |hello_web_qemu21.0s; m1_uefi26.1s/readiness17.26s |59.33s |
| refined-1core-qemu.log |26steps11.9s |hello_web_qemu16.7s; m1_uefi22.6s/readiness13.80s |51.36s |

Durations are check costs. No outer/last-line tier or timing/instruction benchmark ran.

## Final192 dispositions

closing-ledger.json independently checks exact spec/index coverage and uniqueness
against33durable logs:192entries,190kills, expected netstack74/77 only,3retained
entries and189actually run on final source. Every run has a clean passing baseline;
all owning exits are0 and collected. No current unexpected survivor or INVALID entry.

| Specification | Indices | Final disposition |
|---|---|---|
| examples/hello-web/tests/mutations.json |290 |kill |
| libraries/core/cxxabi/tests/mutations.json |95 |kill; command oracle |
| libraries/core/throw-trace/tests/mutations.json |64 |kill; command oracle |
| libraries/io/simulation/tests/mutations.json |22 |kill |
| libraries/net/dhcp6/tests/mutations.json |32–35 |4kills |
| libraries/net/netstack/tests/mutations.json |0–178 |177kills; expected74/77 |
| libraries/net/tcp/tests/mutations.json |0–3 |4kills |
| tests/freestanding/mutations.json |0 |kill; command oracle |

The actual selector/estimate sincecb790 is retained in selection.txt and
selection-indices.txt:8specifications/192entries, coarse~2.6h. Prototype-only HTTP
(including its held54), uring and frames entries are not selected on this candidate.
The prototype197-entry record remains historical, not the native-only selector.

Ninja audit oracle-closure.json records all32/40/38objects for native main/IP4/IP6
oracles and their10prototype-different dependencies, including lease/pools, async-io,
simulation exchange and held_buffer. Those179entries were re-run, rather than reusing
unchanged test bodies. TCP0 retains its previous compiled/clean/killed proof from
the prototype, with17/17object dependency records and zero different input/config
identity. TCP2/3 retain their actual main7bcd proofs from mutations-new-tcp.log;
tcp_orphan_test has10/10records and no changed netstack input. TCP1's combined oracle
also includes netstack_orphan_test, so it was re-proved on final source instead of
claiming complete reuse: final-tcp-1.log1compiled/1combined baseline/1kill2.92s.

Final netstack176–178 proofs are3compiled/3clean/3kills33.91s in final-new-net.log.
Earlier main new-six runs33.64/7.71s are historical except the retained pure TCP2/3
proofs above. The final ordinary61case suite includes the one-second virtual prompt
bound; object probes do not stand in for those runtime assertions.

| Final netstack logs | Indices | Results | Real seconds |
|---|---|---|---:|
| final-net-01 |26–37,39–46 |20kills/10clean |78.27 |
|02 |47–66 |20/12 |78.31 |
|03 |0–19 |20/11 |79.82 |
|04 |118–126,129–130,132–134,141–145,162 |20/14 |80.40 |
|05 |76–77,79–96 |19kills+expected77/3clean |107.90 |
|06 |22–23,67–68,97,113–117,128,131,146–148,151–154,161 |20/15 |67.74 |
|07 |163–173,175 |12/6 |37.43 |
|08 |98–101 |4/4 |92.42 |
|09 |102–105 |4/2 |89.17 |
|10 |106–109 |4/3 |93.16 |
|11 |110–112,127 |4/2 |94.42 |
|12 |135–138 |4/1 |93.37 |
|13 |155–158 |4/1 |93.46 |
|14 |78,140,159–160 |4/3 |96.45 |
|15 |20–21,73 |3/2 |67.21 |
|16 |69–71 |3/1 |20.26 |
|17 |72,74–75 |2kills+expected74/3clean |70.62 |
|18 |24–25,38 |3/3 |53.62 |
|19 |139,149–150 |3/2 |54.61 |
|20 |174 |1/1 |24.24 |

Every netstack entry above and176–178 passed compile prepass and actual oracle build.
All batches stayed below five minutes. Individual final-cross logs record pages290
28.12s, simulation22 9.18s, DHCP632–35 5.50/5.43/5.49/5.48s, ABI95 3.03s,
throw64 3.75s and freestanding0 3.57s. The GCC pages plan was51explicit steps;
28.12s is the actual entire mutation command, not an invented per-build duration.
ABI95/throw64/freestanding0 each report0built/1unchecked compile prepass, then an
actual passing command baseline and kill. They are not claimed C++-compiled.

Expected74 retains its resource-empty IPv6 destructor precondition. Expected77 is
redundant no-TCP count normalization; companion178 kills an actual wrong allocation
charge. Corrected155 compiles and is killed on this graph. The original prototype77
unexpected survivor and malformed155 build failure are preserved in the historical
report/logs, never retrospectively called kills or current failures.

## Final static costs and layouts

MAIN KVM baseline is pinned6d29f0b3, ELF SHA
de423a06f0b297ba518f14ccb59da664e0ad61e3eef3c25334f053d125f8c912.
6d29→checkedcb790 changes only tools/docs, with no runtime/library/CMake/phase input.
Main A64/1core named hello_web baseline builds pass27steps43.5s and3steps39.3s,
with compiler/config/ELF provenance and14102main input hashes retained. Main source
stayed clean and unchanged. Older prototype baselines were not substituted.

Refined tcp-only-marker-* inventories pin every ELF, command, compiler, config and
source boundary. KVM was built from the source patch subsequently committed200c;
its manifest retains7bcd+tracked.diff, not a false clean-200c identity. A64/1core
were built at200c. Final190d only aligns an unchanged trailing comment.

| Selected main hello_web | Baseline→refined text | Other principal sections | Named delta |
|---|---|---|---:|
| KVM |1074865→1075425 (+560) |rodata111840/data18232/bss581669 unchanged |+572 |
| A64 |964464→966512 (+2048) |rodata104276/data17840/bss655520 unchanged |+340 |
|1core |1066385→1066929 (+544) |rodata111504/data18128/bss557092 unchanged |+573 |

The named builds are26steps49.6/52.6/49.2s respectively. All-section inventories
record KVM/1core .eh_frame+28/.gcc_except_table−20, A64−4/−20. Refined A64 arithmetic
in refined-static/a64-alignment.txt is symbol interval coverage+340 and uncovered
gaps+1708. Existing .balign2048 vector padding112→1824 adds1712, other gaps−4:
340+1712−4=2048. Earlier328+1720 belongs to7bcd only. Selected engine costs are
reported rather than demanding artificial zero on images selecting the corrected engine.

udp-refined.json and raw/normalized disassemblies prove matched MAIN KVM DHCP
receive/DNS ask/NTP loop coroutine instructions identical after normalizing only
branch/global addresses and RIP relocations. All opcodes, other operands and target
symbols remain. Sizes2390/4676/3639 and static instruction counts508/984/779 match;
DHCP uses the original movb$0 at0x148 before UDP await_ready. This establishes zero
added initializer/function cost for these inactive-TCP users, not execution speed.

| Actual refined size/alignment | KVM/A64/1core | Cortex-M33/RV32 |
|---|---:|---:|
| wait_node |72/8 |36/4 |
| read_wait_node |80/8 |40/4 |
| TCP read awaiter |152/8 |84/4 |
| TCP write awaiter |152/8 |88/4 |
| accept awaiter |96/8 |48/4 |
| UDP receive awaiter |136/8 |76/4 |

Both32bit named OBJECT builds pass1step1.1s. The TCP-only write marker adds4bytes
versus the earlier32bit write awaiter84; no padding-based zero is inferred. Other
observed pairs remain unchanged. These are compile/layout observations, not32bit
boot/native-HTTP proof. The layout target is EXCLUDE_FROM_ALL.

Unselected controls are separately scoped: KVM boot_smoke has14/14dependency records,
identical14normalized commands, zero different inputs and identical whole ELF versus
the proven retained6cdb control. A64's prototype control fails lease.hpp equivalence
and is not reused. Actual named MAIN a64_boot_smoke build passes2steps1.0s; its
46/46dependency records and normalized commands match, with zero different inputs.
All runtime payload section sizes/hashes match candidate; the allocated build-id note
differs and debug_line_str/debug_str sizes are−12, so complete ELF identity is not
claimed. Neither boot control proves the UDP initializer boundary; the exact KVM
UDP caller comparison above does. No whole-tree boot script fallback ran.

## Source and handoff inventory

final-inputs.json freezes14107inputs at190d before report update; every final mutation
verified those inputs restored. refined-inputs.json preserves the prior200c snapshot.
The only transition was the gate's comment alignment. A separate handoff-inputs.json
is captured after the final report commit, so report edits are not falsely called
identical to the pre-report snapshot. Runtime hashes on final source:

- netstack stack.hpp:78cd38ba9c6737ccf5577c9b4b92d7341c93595240ef61bc21e45e5bf91e91a3
- stack_tcp.cpp:a11da1baa4b9e78310c85d0aae072418a83880dcde7c6ca12b4f6faf5baa6fe1
- stack_streams.cpp:2e4fa6aa5d9ff3f1878cc4045f4ebb93f656a55e72423b8c2f2ab7551c016522
- TCP tcp.hpp:27fed9e4e512a8a30c4d704b940aefc22c0ddea4f47f76c246e1136244a9aa6f
- tcp.cpp:c2a3b074b2623c8f288f899c7158ef46380dac393d2c87c8b3ff4c8344d63386
- tcp_input.cpp:1431b382c590f82a288c763715577691c602a552d310e1fb716f60c296978ad3

Phase files changed: none. Generated PLAN status: untouched. Removed APIs: none.
Copied runtime code: none; focused tests reuse existing tcp_test.hpp/ipv4_test.hpp
fixture providers with declared dependencies. Shared indexes/registry: none changed.
Decision records added: none. No upkeep/phase item is declared complete by this unit.
README/CHANGELOG, native test registrations, excluded layout target and conditional
RFC9293 matrix are the native-only support changes. No prototype contract adoption.

Lead merge/review, same-worker self-review and lessons follow this handoff. The fresh
single-worker TAP/holes continuation remains required on the preserved prototype
with corrected checked main as its baseline. No pushes, cleanup or M5 closure here.
