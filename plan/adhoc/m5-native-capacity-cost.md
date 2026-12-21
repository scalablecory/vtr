# Selected native capacity progress

Source/proof checkpoint: c49181eb, codex/m5-native-capacity, based on
2143f9b9b33f979c2d0ff4bba54ac02cc6237efc. Component validation is complete;
the lead completed generated PLAN.md metadata and plan write/check/left successfully
before the final documentation commit. History and milestones remain unchanged.
This continues the exchange-source unit without rewriting its historical proof.
Production HTTP/application source roots remain the next separate M5 unit.

## Boundary

The selected binding is the executor's blocking source. Its poll/wait forward to
the ring and inspect a bounded waiter snapshot against usable slots and SQEs.
Wait inspects before sleeping and after native observation. Slots may return after
their CQEs were already observed. Capacity inspection never acquires source storage
or resumes continuations. Retry identity is checked before interpreting exchange
state; unknown native waiters retain their original release behavior.

| Waiting state | Required resources | Observation |
| --- | --- | --- |
| Previously buffer-starved active read | Published buffer, slot, SQE | Selected blocking source |
| Canceled/closed buffer-starved read | Slot, SQE for terminal NOP | Selected blocking source |
| Empty source, unrelated CQEs | Source publication | Existing owned source observer |
| Custom native waiter | Its original callback | Source/native release |
| Initial read admission failure | Existing no_buffer_space value | Outside this unit |

Native ownership through terminal CQEs, foreign leases, borrowed-write ordering and
source/registration owner-core lifetimes remain. Ordinary ring/op_table/executor
fields and operation paths are unchanged.

## Functional evidence

uring_selected_exchange_test has 11 cases. Its TCP/NOP pressure case has 12 modes:
table exhaustion separately from prepared SQEs held full by controlled enter-hook
EAGAIN; active progress, cancel/close with/without buffers, and both source/capacity
orderings. This does not claim the kernel naturally refused those SQEs. Separate
cases prove two capacity-starved waiters through exec::run(binding), eligible work
at wait(max), unrelated CQEs without empty-source acquisition/SQE growth, and custom
waiters retained until publication. Existing fixed/paged shared coverage remains.

Full native tests on GCC and Clang pass: uring_test58, IPv6 22, block6, exchange26,
selected11, TAP24, echo examples and benchmark smoke. Direct elapsed times are
21.42s GCC and 23.92s Clang. ASan selected11 passes in 11.03s. Raw logs and direct
stopwatches are /tmp/vtr-m5-native-capacity-{full-gcc,full-clang,asan}.{log,time}.

The first expanded close fixture expected a closed value, whereas the stream API
throws state_conflict(closed). Four close modes failed; the corrected fixture
asserts the exception separately from canceled values. No production change was
needed for that fixture correction.

Focused mutations: eight unique current compiled, clean-baseline kills in
hal/linux/uring/tests/mutations.json, indices61 and65-71. Seven are new; index61
retains its bounded source-publication behavior with the renamed pressure oracle.
The initial eight-entry run compiled8 and passed5 clean oracles, killed7 and had
one survivor (65), no invalid entries, actual exit1, direct elapsed84.84s.
Its executor oracle also recovered through wait, masking disabled poll recovery.
Only65 was rebound to the manual-poll pressure case and rerun: compiled1, clean1,
killed1, actual exit0, direct elapsed55.93s. The initial seven kills remain valid;
this is eight unique kills, not nine. Index70 retains its linux-asan preset.
The custom-waiter snapshot oracle has a five-second alarm. Source restoration was
verified after both runs. Raw captures are
/tmp/vtr-m5-native-capacity-{focused,poll-reproof}.{log,time}.
Complete uring gate passes, actual exit0/direct183.25s. It includes tidy17 translation
units9.2s, deps108.2s, nine registered tests each on GCC/Clang/ASan, release4.8s
and five freestanding link probes (KVM, AArch64, AArch64 kernel, Cortex-M, RISC-V32).
Those probes do not instantiate a native io_uring backend on 32-bit targets.
Standalone packaging is skipped because no consumed CMake file changed. Formatting
rewrote zero files. Raw capture: /tmp/vtr-m5-native-capacity-gate.{log,time}.
The ordinary HTTP exchange interop and pipeline interop both pass, actual exit0,
direct3.79s; /tmp/vtr-m5-native-capacity-http-interop.{log,time}.

## Cost and retained proof

First GCC default HTTP/simulation witnesses have zero allocated text/rodata/data/bss
and defined-symbol deltas against the exact assigned build-only baseline. Clang
simulation matches. First Clang HTTP has zero headline text/rodata/data/bss and
symbol-byte deltas but eight
zero-sized GCC_except_tableN name/count changes (410 versus409 names), not raw name
equality. The selected helper was moved after original definitions to preserve
compiler numbering; final Clang HTTP still has two zero-sized exception-table
label renames (22 to23 and26 to27), four diff rows and 410 names on both sides. The
--symbols --same comparison exits1 for that pair; the other three pairs exit0.
Final full allocated-section maps match for both GCC consumers (32 sections each)
and Clang simulation (29 sections). Clang HTTP has 29 sections and .eh_frame
16156 to16152 bytes (-4); every other allocated-section size matches. Defined
nm output excluding GCC_except_table labels matches exactly in name, size and
address for all four pairs. This is not whole-ELF or raw-symbol-name equality.
On 2026-12-21 the lead accepted this bounded result as no additional inactive
allocated cost: no positive allocated-section delta, zero headline/symbol-byte
growth, and four fewer unwind bytes. This is a concrete metric disposition under
the active M5 delegation, not literal section-map or raw-name equality. The lead
independently compared all four raw pairs and Clang HTTP decoded unwinding:
the entire decoded outputs match (297 FDEs, two CIEs), preserving CIE/FDE header
semantics and normalizing only leading entry offset/length/id prefixes and the
zero-terminator offset (3f18 to3f14). This is not raw-byte equality. No unwind coverage gap was
found. No further placement experiment or speed claim is made.

Final paired ELFs, CMakeCache.txt and compile_commands.json are retained at
/tmp/vtr-m5-native-capacity-artifacts/{base,final}-{gcc,clang}. Raw section/nm
captures are beside each ELF; allocated-maps.log summarizes every allocated
section, and http/sim-{gcc,clang}-diff.log retain symbol comparisons. Final
restored named builds exit0 (GCC5.33s, Clang8.13s). Initial capture logs remain
/tmp/vtr-m5-native-capacity-{baseline,default}-{gcc,clang}.{log,time}.

| Selected state | GCC bytes | Clang bytes |
| --- | ---: | ---: |
| Ordinary buffer_ring | 144 | 144 |
| Selected binding | 160 | 160 |
| Ordinary/selected TCP handle | 8 / 16 | 8 / 16 |
| Selected observer frame | 160 | 128 |

These are object/DWARF-frame sizes, before allocator rounding, not total physical
heap use. One owned default-pool observer frame remains per binding. The wrapper
adds no fields or additional frame. frames-{gcc,clang}.log and
layout-{gcc,clang}.log retain actual restored selected ELF observations.

Baseline operations were only normal named configure/build, without source edits,
commits or cleanup. Native io_uring has no supported 32-bit freestanding backend;
no 32-bit native execution or QEMU claim is made.

## Closure and remaining work

The native-capacity sub-item is complete; the owning source-root migration parent
remains open for production HTTP/application bindings. Initial ordinary admission
no_buffer_space is explicitly outside this bounded previously-starved-operation
repair. Independent mutable parts and reader growth remain separate open items.
No third-party or frozen prototype code was copied. Selected recovery reuses the
ordinary exchange retry/NOP/terminal ownership engine; no ordinary fields changed.

No shared indexes/registry or upkeep items changed. Decision0121 was extended;
no decision0122 was needed. Metadata/index/spec/source/size checks were run; the
gate includes deps/release. Outer, last-line, QEMU execution, benchmark performance
batches and worker push were not run. Main remained at the exact assigned base,
so no intervening main merge or additional validation closure was introduced.
The scratch plan is removed at closeout. Artifacts and unrelated trees were retained.
