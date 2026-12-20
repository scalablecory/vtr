# Native TCP close correction evidence

Historical prototype evidence at755e5681. The native-only integration and later
TCP-only marker refinement are recorded in m5-native-integration-results.md; this
report's gate, mutation and static identities remain pinned to the prototype.

2026-12-20. The independent native corrections pass the complete affected component
gate, selected compositions and final mutation selection on the prototype dependency
graph rooted at6cdb1795. This is not main integration acceptance, contract adoption,
a performance verdict or M5 closure.

## Independent correction boundary

Native-only commits are1c02791f, e02853dc,37d3035f and e5d48e1e, followed by
the native-only mutation/document/report commit containing this report. Cherry-pick
them individually; exclude their prototype parents and the HTTP adapter checkpoint.

Local close/abort finishes pending application operations independently of FIN drain.
A read-specific waiter snapshots direct-delivery bytes at ordinary wake, before
removing the reader or releasing its protocol slot. Completed reads retain their
lease/count across queued cancellation and close/abort; completed writes retain
success. Unread ring bytes are not already-delivered data. Only tcp_stream's read
awaiter registers conn_slot.reader, including IPv6. Other waiters gain the closed
marker, while the snapshot count belongs only to read operations.

The separate second correction uses existing orphaned state to reject accepted new
payload after application CLOSE, after duplicate trimming/window clipping. orphan()
also resets with pending in-order or out-of-order data. Encoded RST reaches the peer.
shutdown_write preserves normal half-close; ACK/FIN, duplicates, out-of-window
traffic and already-delivered ownership retain their behavior. RFC9293 section3.6.1
SHLD-3 is a conditional SHOULD when CLOSE prevents reads, not a ban on half-close;
matrix rows59/60 record this boundary.

Ordinary regressions cover pending empty read/blocked write with peer open, repeated
close, abort, pool return and real direct-data arrival followed by queued wake,
cancellation, close/abort and explicit resume. A one-second virtual bound rejects
waiting for a FIN/orphan timer. Focused tcp_orphan_test has5cases; native
netstack_orphan_test has2cases, owns its pool outside coroutine frames, and processes
the network after EOF before checking public write reset. The unchanged13shared
adapter cases pass too; that prototype fixture is outside the native-only commits.

The original adapter probe established real progress:64successful13-byte writes,
1pending,41received frames,0resets,512unread bytes, EOFtrue/refusalfalse. Its
observational pass was not a shared-suite pass. TX512/nodelay/quickack are test-only.

## Complete gate and compositions

All logs below are retained in /tmp/vtr-m5-holes-scratch. final-native-gate.log
records owning70073 exit0 for `check.py gate tcp,netstack --base 6cdb1795 --standalone`,
external real916.74/user2908.27/sys150.33s, build4/tidy4/nice5, sole worker.
It covers the final virtual bound. All required stages passed; no outer/last-line ran.

| Stage | Actual result |
|---|---|
| Shared |6touched specs4.2s; format12files/0rewritten0.2s; source16files0.2s; tidy96TUs175.5s; deps106.7s |
| TCP GCC/Clang |114/107build steps8.8/9.6s;14registrations each0.8/0.6s |
| TCP ASan |114steps13.4s then up-to-date0.1s;14registrations1.8s |
| TCP release/standalone |5.4s; configure0.7/build52.2/tests7.3s |
| Netstack GCC/Clang |116/97steps70.3/79.2s;19registrations each1.7/1.6s |
| Netstack ASan |122steps169.3s then up-to-date0.1s;19registrations3.3s |
| Netstack release/standalone |6.3s; configure0.7/build124.9/tests11.3s |
| Freestanding link probes |KVM2steps6.7s; A642steps6.4s; A64-kernel27steps19.9s; Cortex-M3326steps12.0s; RV3226steps11.5s |

An earlier preflight failed the TCP header line ratchet after a comment addition;
the comment was compacted, reread and checked. orphan-preflight-fixed.log passed
lint/release; the complete gate subsequently passed. Earlier native61case passes
preceded the virtual bound; final-gate coverage supersedes that partial identity.

| Composition log | Build | Functional pass |
|---|---|---|
| final-pages-twin.log |18steps35.9s |4cases0.1s |
| final-kvm-qemu.log |4steps11.0s |hello_web_qemu16.5s; m1_uefi21.6s/readiness12.81s |
| final-a64-qemu.log |4steps11.4s |hello_web_qemu20.8s; m1_uefi26.3s/readiness17.45s |
| final-1core-qemu.log |4steps10.7s |hello_web_qemu16.7s; m1_uefi21.9s/readiness13.10s |

These used verified consumed hello_web/web_app_uefi_test targets without fallback.
Durations report verification cost, not performance comparisons.

## Final selector:197 dispositions

There are196eligible entries:194kills and2expected survivors. The established
HTTP54 hold is NOT RUN. Three current TCP semantic kills were retained; the other
193closing dispositions ran on settled native source. Historical57first-fix proofs
remain at their own identities and are not counted again as additional final kills.

| Specification | Indices | Final disposition |
|---|---|---|
| examples/hello-web/tests/mutations.json |290 |kill |
| hal/linux/uring/tests/incremental_stream_mutations.json |18 |kill |
| libraries/core/cxxabi/tests/mutations.json |95 |kill, CMake command oracle |
| libraries/core/throw-trace/tests/mutations.json |64 |kill, CMake command oracle |
| libraries/io/simulation/tests/mutations.json |22 |kill |
| libraries/net/dhcp6/tests/mutations.json |32–35 |4kills |
| libraries/net/http/tests/mutations.json |54,130,148 |2kills;54 NOT RUN |
| libraries/net/netstack/tests/mutations.json |0–178 |177kills; expected74/77 |
| libraries/net/tcp/tests/mutations.json |0–3 |4kills |
| tests/freestanding/mutations.json |0 |kill, CMake command oracle |
| tools/tests/frames_mutations.json |8 |kill, Python oracle |

ABI95/throw64/freestanding0 each have compile-prepass0built/1unchecked, followed
by a passing actual command baseline and kill; these are not C++-compiled claims.
Other final entries pass compile prepass and actual oracle builds. TCP1's one late
guard fault has two oracle entries: semantic fault and entry counts are distinct.
Six new semantic faults are netstack176/177/178 and TCP1–3.

netstack74 is the documented resource-empty IPv6-table expected survivor. The
original netstack77 SURVIVED artifact in closing-net-07.log is preserved (exit1,
19valid kills). Its count clearing is redundant over the supported domain: TCP
validation/layout are gated by TCP, IPv6 connection addresses live in TCP chunks,
and no public no-TCP allocation/limits result consumes that normalized count. It is
now explicitly expected, not retrospectively killed. Companion178 wrongly charges
ignored connections to the IPv6 allocation run; the existing count-invariance oracle
compiled, passed cleanly and killed it (closing-net-77-companion.log,73.69s).

Original155 passed prepass but actual template instantiation failed for unused
lambda capture under -Werror. closing-net-16.log retains this INVALID plus three
valid kills136–138; closing-net-155-invalid-build.log retains diagnostics. Only the
mutant spelling changed to `(void)held; return bytes;`, preserving its fault in valid
C++. closing-net-155-corrected.log records compile/clean baseline/kill35.59s.
No production change was made for this malformed mutant.

closing-inputs.json, closing-inputs-v2.json and closing-inputs-v3.json retain exact
transitions: v2 changes77classification/why and appends178; v3 changes only155.to.
Prior specifications are retained. closing_inventory.py verify checks all2686code
inputs after every entry/batch; final verification reports no changes. Exact indices,
faults and oracles are in these manifests/specifications, not inferred equivalence.

| Netstack closing logs | Results | External seconds |
|---|---|---|
|01–06 |99kills |64.79,112.29,84.90,68.54,60.26,52.90 |
|07 |19kills plus original77survivor |136.98 |
|08–12 |36kills |192.25,122.89,122.03,121.97,133.32 |
|13 |4kills plus expected74 |473.40 |
|14/15 |5kills |32.80,81.54 |
|16 |3kills plus invalid155 history |165.32 |
|17/18 |9kills |138.48,153.56 |
|77-companion /155-corrected |2kills |73.69,35.59 |

Groups are disjoint except explicitly corrected history. Group13 exceeded five
minutes while actively rebuilding; it was not canceled/restarted. Groups01–14 used
build4;15onward build6, tidy4/nice5. Individual cross-spec logs record compile,
passing clean baseline, kill and restoration: TCP0 14.29s, pages290 8.29s,
simulation22 12.98s, DHCP632–35 6.76/6.76/6.76/6.90s, HTTP130/148
43.06/40.37s, uring18 16.79s, ABI95 3.11s, throw64 4.44s, freestanding0
4.11s, frames8 99.38s. All owning exits were collected. Observer exits/timeouts
are not mutation verdicts. No production edit followed the settled gate.

## Static costs and state

static-final retains ELF/section/symbol/compiler/command/dependency inventories.
KVM/A64 baseline hashes match the immutable parser manifest. Exact1core baseline
was built only as named hello_web at6cdb1795 in retained /tmp/vtr-m5-holes-baseline,
125steps40.0s, SHA07981174a9a2b2e5810d364a8aafc74920e3e5b5d26fb6eb1c3033cab487c218.
The older copied1core ELF was rejected as equivalent;207common normalized compile
commands match current, with only the excluded layout command added.

| Selected hello_web | Baseline→final text | Other principal sections | Named bytes |
|---|---|---|---|
| KVM |1073649→1074193 (+544) |rodata111840/data18248/bss581669 unchanged |+568 |
| A64 |966512→966512 |rodata104276/data17856/bss655520 unchanged |+324 |
|1core |1065185→1065729 (+544) |rodata111504/data18144/bss557092 unchanged |+569 |

All-section comparisons also show KVM/1core .eh_frame+28/.gcc_except_table−20,
A64−4/−20 respectively. Equal A64 text size does not imply equal code. First-fix
KVM+176 and second+368 replace provisional+80; A64 named first+84/second+240.
first-fix/manifest.json freezes32artifacts before the second correction, explicitly
stating source/capture boundaries. These linked costs are not speed claims.

Truly unselected KVM boot_smoke and A64 a64_boot_smoke have zero native TCP
symbols, identical complete baseline/current ELF hashes, and identical every-section
size/flags/type/hash (12/13allocated sections). hello_minimal selects TCP and was
not used. boot_smoke_qemu metadata would fall back to293whole-tree steps; the script
was not run. Explicit named static targets avoided this; no unrelated tooling edit.

| Actual layout size/alignment | KVM/A64/1core | Cortex-M33/RV32 |
|---|---:|---:|
| pointer |8/8 |4/4 |
| wait_node |72/8 |36/4 |
| read_wait_node, new |80/8 |40/4 |
| TCP read awaiter |152/8 |84/4 |
| TCP write awaiter |152/8 |84/4 |
| accept awaiter |96/8 |48/4 |
| UDP receive awaiter |136/8 |76/4 |

Exact1core baseline DWARF sizes are wait72/read144/write152; baseline alignment
was not independently encoded. No32bit baseline delta is inferred. The new read
node has no baseline type. OBJECT probes establish compile/layout, not32bit boot
or native HTTP runtime proof. The layout target is EXCLUDE_FROM_ALL.

## Integration and remaining scope

Manifests pin runtime sources, including stack_tcp.cpp
8effd9ea9a89dbb4916e5ec0bb7508fc6242d8122521fe42ad4b62a75dcf1208 and
stack_streams.cpp5f1d74d1d8b52c1a5905cee83f752be7b263fa340d7daf1c6875d6e0d254f7fb.
Main6d29f0b3 differs from prototype in buffer lease/shared, pools, async-io headers
and held_buffer.hpp. This prototype gate does not prove main integration. The
separate MAIN baseline /tmp/vtr-m5-main-native-baseline-6d29f0b3-kvm has SHA
de423a06f0b297ba518f14ccb59da664e0ad61e3eef3c25334f053d125f8c912 and
text1074865/rodata111840/data18232/bss581669.

Lead's checked main subsequently advanced tocb79041d through tools-only VTune
work, with no runtime/library/CMake/phase changes. The baseline remains pinned to
6d29f0b3 and applies to unchanged runtime inputs only; no newer artifact is invented.
The queued native-only candidate must root checkedcb79041d, inspect actual plans,
compile/test against main dependencies and establish main-specific static/gate/
composition evidence. The916.74s prototype gate is the concrete cost reference.
Reuse mutations only with oracle/dependency equivalence. Lead review, merge,
same-worker self-review and lessons remain pending.

HTTP adapter/listener, fixture and holes report are a separate off-main checkpoint.
TAP runner, large HTTP/pipeline/pressure proofs, selected adapter costs, full kernel
reuse closure and safe vector-slop comparison remain open. No timing/instruction
measurements or contract adoption occurred. No phase file changed; generated PLAN
status is untouched. Only adhoc reports and the retired scratch plan accompany this unit.
