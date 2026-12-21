# Selected source waits: implementation and validation

Baseline ab360818. Cycle1 implements selected fixed/paged publication, queued acquisition
and optional B-to-stream READ, with actual Linux/native/sim lifecycle proof. Exchange-native
source preservation/ring propagation and actual application/HTTP root migration remain
OPEN cycle2 work. Both full component gates pass; lead-owned generated plan metadata
is complete. This is cycle1 completion, not phase11b or M5 completion.

## Historical first provider checkpoint (75a403b1)

Actual first builds: pools_notifying_test GCC0.8s, Clang1.1s, two tests each pass;
ASan build1.1s, two tests pass. qemu-riscv32 named vtr_freestanding_probe and
vtr_notifying_pool_probe: two steps1.1s. Selected source layout object built on
GCC2.9s/Clang3.1s. Source/size preflight passes. No runtime performance measurement.

| Pointer width | Plain buffer | Selected buffer | Plain paged | Selected paged | Lease |
|---|---:|---:|---:|---:|---:|
| 64 (GCC14/Clang20) | 96 | 120 | 168 | 176 | 40 |
| 32 (RISC-V GCC15) | 52 | 64 | 88 | 92 | 24 |

Selected fixed policy witness has one notifier pointer and two storage/state pointers;
selected paged adds one notifier pointer. No forwarding records or lease allocations.
These are publication-policy costs; current acquire state/frame costs are below.

Strict unselected footprint.py diff --symbols --base ab360818 TARGET -p PRESET --same
passed for pools_example and pools_paged_test on linux-gcc/linux-clang. All reported
text/rodata/data/bss and symbol name/size deltas zero. Default fixed witness constructs
plain fixed_buffer_pool; unchanged pools_paged_test instantiates ordinary paged sources.
Default concrete identities, fields and constructor bodies remain unchanged.
This is allocated-code/data evidence, not full debug-file byte identity.

The footprint tool removed those temporary baseline ELFs automatically. Separate raw
capture subsequently used root-assigned /tmp/vtr-m5-source-wait-baseline at exact
ab360818, through normal check.py configuration (same helper as footprint.py).
Named plans pools_example_runs,pools_paged_test: nine union steps each compiler;
build pools_example pools_paged_test: nine steps0.2s each compiler (warm cached work;
no cache-hit counter was captured). Raw ELF, CMakeCache and compile_commands retained
in /tmp/vtr-m5-source-wait-cost/base-gcc and base-clang, corresponding current files in
current-gcc and current-clang. Commands used CMAKE_BUILD_PARALLEL_LEVEL=6,
VTR_TIDY_JOBS=4, nice -n 5. No extra flags beyond check.py's existing configuration.

Independent completed-read proof f6200f2f remains queue-stream-only: full async_io_test
92 cases each GCC/Clang; targeted ASan pass; one compiled leak mutant killed/restored.
That isolated regression alone did not establish release waiting; the current shared
proof below does. No outer gate, milestone declaration or worker push is claimed.

## Queued acquisition and selected READ checkpoint

Selected source and source_bound_stream now have a shared lifecycle suite over actual
uring::tcp_stream, net::tcp_stream and sim::stream, with exec::executor post/unpost
bound by an injected policy. All three pass GCC14, Clang20 and ASan; source-bound
unit cases pass16/16 on GCC/Clang/ASan after queued-task and lifetime-oracle corrections.
Provider callback accounting oracle passes2/2 both compilers. Validation remains
complete for the selected cycle1 scope; retained legacy paths and root adoption remain
explicitly open as above.

| State | 64-bit GCC/Clang | 32-bit RISC-V |
|---|---:|---:|
| Signal | 40 | 32 |
| Source view | 16 | 8 |
| Acquire wait registration | 80 | 48 |
| Selected read operation | 128 | 68 |
| Retained adapter stream, same B/P | 2904 | 2104 |
| Selected adapter stream, same B/P | 2920 (+16) | 2112 (+8) |

The same-B/P witness uses scripted_stream<false,128> and source_type from
tests/freestanding/notifying_pool_probe.cpp. Its inline scripted endpoint accounts for
most total stream bytes; the selected addition is a reader pointer/closed state and
padding. These totals are not claimed for the actual TCP backend stream objects.

Pending selected exhausted-source READ performs3 default-pool frame allocations on
GCC and2 on Clang, all returned at terminal observation. DWARF frame sizes from actual
async_io_acquire_test: GCC driver392/acquire280/starter96; Clang driver440 including
elided acquire192, starter80. These are frame sizes before allocator trailer/rounding,
not slab bytes or universal application-frame sizes. Root policy introduces no generic
lease forwarding allocation. Current raw selected test ELFs are retained with the
other current compiler witnesses in /tmp/vtr-m5-source-wait-cost.

The32-bit selected probe now instantiates the actual acquire/READ driver as well as
layout symbols; it builds on qemu-riscv32 (object compilation, not an executed image).
Current layouts and frame counts are selected costs, not a performance speed claim.

## Current proofs and retained historical evidence

The final shared testcase runs each actual backend twice: one-buffer fixed64 source,
then a16KiB paged source (one buffer per slab) over sim::faulty_allocator with seed19,
fail_after1, allocator_ref and one successful warm acquire/release. Subsequent allocation
refusal forces real release recovery, local cancel races and close. The separate unit
covers allocator refusal forever then explicit recovery with zero live leases.

Full fresh ordinary async baselines:92 cases, allocation2, selected16 on GCC/Clang/ASan.
Full affected backend binaries pass GCC/Clang: uring58 cases(15.1/14.6s), netstack62
(0.4/0.2s), simulation_exchange21(1.3/1.3s). Final fixed+paged shared cases pass ASan
on all3; their builds were17.5s(sim),18.0s(Linux),19.1s(native), cases0.0s each.

Current focused proofs:19 async entries (queue-data-drop1 plus selected18),2 provider
entries, all compiled, baseline-clean, killed and restored. This includes all3 actual
backend successful-data-drop mutants refreshed against the final fixed+paged matrix.
An initial cancellation-unlink mutant survived when release occurred only after waiter
destruction; the same testcase now releases before queued cancellation observation and
the rerun kills. The initial survivor is not counted as a successful proof. Pointer
detachment uses effective linux-asan over a heap-owned stream, detecting a freed-object
dereference; parent registration detachment has an independent reset/destruction oracle.

Historical selection at the earlier108-entry checkpoint:
tools/mutate.py --spec libraries/io/async-io/tests/mutations.json --since ab360818 --estimate
selected108 (1added,107file/oracle-changed),60oracles, estimated88min. It was NOT RUN.
Lead explicitly selected narrow current proofs plus complete fresh ordinary baselines
and component gates. Exact checks retain107/107 old mutation entries,107/107 unique old
target strings,4/4 unchanged other original test TUs; original async_io_stream_test.cpp
is byte-identical after removing only f620's added testcase. The107 proofs are historical
detection evidence only: NOT current107 kills and NOT unchanged consumed binary closure.
Default runtime bodies are unchanged; the deliberate exception is the protected paged
constructor/release-owner API extension, whose ordinary instantiated code was compared.

Tools mutate --match 'Actual.*selected adapter' --quiet selected3/126 entries, compiled3,
baseline3clean, killed3, actual owning exec95639 exit0 (primary2203449). Deps owning
exec11802 exited0 and reported108s. Release/lint preflight pools12.5s and async20.4s pass.
Closing async selection107-125 compiled19 with15clean baseline oracles. Its default
GCC run exited1 with18kills and pointer-detachment115 surviving (raw log span165.09s).
That lifetime oracle requires ASan: entry115 now explicitly stores preset linux-asan
and names the reason; --only115 rerun compiled1, baseline1clean, killed1, exit0
(16.19s). No runtime change was made to force a GCC kill. Closing provider selection
compiled2, baseline2clean, killed2, exit0(3.45s). Current combined evidence is18 GCC
async kills plus1 ASan kill and2 provider kills, not19 GCC kills.
Raw logs: /tmp/vtr-m5-source-wait-cost/closing-async-mutations.log,
closing-asan-lifetime.log and closing-pools-mutations.log. All runs used
CMAKE_BUILD_PARALLEL_LEVEL=6 VTR_TIDY_JOBS=4 nice -n5, python3 -u tools/mutate.py,
--spec <component>/tests/mutations.json --only branch --quiet, except ASan correction
--only115; its per-entry preset overrides the command default. Sources restored.
No full old-spec refresh is claimed.

## Final gates and handoff

Combined tools/check.py gate pools,async-io actual owning exec93717 exited0. Full log:
/tmp/vtr-m5-source-wait-cost/combined-gate.log. Log birth-to-final-write elapsed590.15s
(9min50s), not an under5min inner-tier run. Root's initial observer timeout was only
an observer timeout; the running gate was not restarted or declared failed.

Every gate stage passed: mutation-spec/source/format checks,19TU tidy14.5s, deps106.8s;
pools7tests each GCC/Clang/ASan, release4.9s, standalone configure/build/tests;
async-io7tests each GCC/Clang/ASan, release5.1s, standalone configure/build/tests;
all5 freestanding link probes (KVM, AArch64 UEFI/kernel, Cortex-M, RISC-V32).
The async component-all builds expanded to275/277/275steps and49.7/85.4/119.3s;
its standalone build119.3s/tests10.0s. This test-dependency build expansion is a tool
cost observation for lead filing, not a passing inner-budget claim.

Code reuse: selected fixed setup/release adapts buffer_pool's checked freelist pattern;
selected paged release delegates the original slab implementation without copying it.
Selected parent cancellation follows linked_cancel_source registration logic, adding
terminal detachment in the selected header. Borrowed WRITE inherits the existing pump.
Fixtures reuse scripted_stream, sim::faulty_allocator and actual executor queues. No
frozen experiment source or rejected parts table was imported.

Decision0120 and its decision index are added. Component README/CHANGELOG updates and
test-only uring executor/simulation dependencies are included. No registry/rules.json
change, upkeep/tool-item completion, matrix change, runtime benchmark, outer/last-line,
worker push or executed QEMU boot is claimed. QEMU-named validation here is compile/link
proof. Only phase11b changed. Lead updated/staged PLAN.md date/status and regenerated
its counts:660globalticks; phase11b3open parents,13subitems,28ticks. Plan check and diff
check pass. History/milestones remain unchanged because phase11b stays in progress and
no milestone transition occurred. Root owns merge/check/push and lessons; the author
self-review follows lead merge notes. Current source tree has no active job.
