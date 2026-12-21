# Source wait first provider checkpoint

Baseline ab360818. Partial implementation: selected publication providers only;
queued acquisition, selected adapter reads and real shared backend proof remain open.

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
These are publication-policy costs; acquire state/frame costs are not yet measured.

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
No phase11b status advance, no outer gate or push. This checkpoint does not establish
release-wait behavior yet.

## Queued acquisition and selected READ checkpoint

Selected source and source_bound_stream now have a shared lifecycle suite over actual
uring::tcp_stream, net::tcp_stream and sim::stream, with exec::executor post/unpost
bound by an injected policy. All three pass GCC14, Clang20 and ASan; source-bound
unit cases pass16/16 on GCC/Clang (latest queued-task guard changes await final ASan).
Provider callback accounting oracle passes2/2 both compilers. Validation remains
partial until new mutations and full component gates finish.

| State | 64-bit GCC/Clang | 32-bit RISC-V |
|---|---:|---:|
| Signal | 40 | 32 |
| Source view | 16 | 8 |
| Acquire wait registration | 80 | 48 |
| Selected read operation | 128 | 68 |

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

Historical async mutation selection --since ab360818 currently selects108 entries
(1added,107file/oracle-changed),60oracles, tool estimate88min. Broad selection NOT RUN;
lead deciding retained-proof boundary. Old runtime source/test bodies have not been
rewritten, but f6200 adds a case to their shared binary, so unchanged binary closure
is not claimed. New selected mutations and final gates remain pending.
