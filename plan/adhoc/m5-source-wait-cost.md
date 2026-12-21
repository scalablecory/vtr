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
