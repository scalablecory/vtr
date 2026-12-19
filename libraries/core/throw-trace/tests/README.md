# Trace lifetime verification

Work in progress: the component gates, sanitizer runs and lifecycle mutation proofs
remain incomplete. The phase item stays open until their results are recorded.

## Image footprint provenance

Baseline source revision: 4edce413 (plan-only HEAD 6242b52a). Before any source edit,
named builds produced throw_causes and freestanding_link_probe on kvm-x86_64 and
qemu-aarch64. Their ELFs and maps are retained under
/tmp/vtr-m5-trace-artifacts/base, by preset. nm confirmed both link the actual cxxabi
runtime; only throw_causes selects the wrapped throw and capture storage.

| Preset / image | text | rodata | data | bss |
|---|---:|---:|---:|---:|
| kvm-x86_64 / throw_causes baseline | 53127 | 6900 | 3864 | 479267 |
| kvm-x86_64 / freestanding_link_probe baseline | 113159 | 7444 | 3032 | 479267 |
| qemu-aarch64 / throw_causes baseline | 60024 | 6272 | 3480 | 557216 |
| qemu-aarch64 / freestanding_link_probe baseline | 105080 | 6080 | 2624 | 557216 |
| kvm-x86_64 / throw_causes current | 53799 | 7300 | 3960 | 495651 |
| qemu-aarch64 / throw_causes current | 60024 | 6672 | 3576 | 565408 |

After typed state and ABI selection changes, every unselected section remains exactly
the baseline size on both architectures. Template operation/accessor symbols rename
with unchanged code byte sizes; whole binaries are not claimed identical. The selected
ring grows from 1120 to 17920 bytes on x86 (16 configured cores), and to 8960 bytes on
AArch64 (8 configured cores). Section deltas include alignment/padding. Only programs
selecting capture reserve these records. Default exception capacity remains four.

The stress fixture alone uses a distinct five-slot runtime archive. Its runtime states
and trace storage are 14848/22400 bytes on x86, 7424/11200 bytes on AArch64. Relative to
the ordinary four-slot owner, this adds 160 runtime bytes and 280 trace bytes per core.
Both maps select the stress archive, without the default cxxabi archive. nm identifies
the capacity-five state and slot accessor symbols.

## Lifecycle results

The four retained primaries survive eight later sequential throws. Every original
machine frame, object address and frame count matches after dependent rethrows. The
fixture checks dependent-to-primary slot mapping, five slots while a fresh/dependent
throw is caught, four afterward, zero after final release, and absence for a reused
slot containing a never-thrown make_exception_ptr object.

| Profile | throw_lifetime_qemu |
|---|---:|
| kvm-x86_64 | PASS 1.4 s |
| qemu-aarch64 | PASS 6.0 s |
| qemu-aarch64-kernel | PASS 0.2 s |
| qemu-cortex-m | PASS 0.2 s |
| qemu-riscv32 | PASS 0.2 s |

The first complete named unit runs pass on GCC and Clang: capture 16 cases, awaited 5,
causes 8, names 13; cxxabi runtime/LSDA/personality/RTTI 15/8/11/3; Linux
capture/appended 10/5. Individual suites take 0.1 s, except Linux capture 0.3 s.

## Hosted timing

2026-12-19 quiet window, tools/bench/collect.py --runs 5 throw_trace_bench, lock held;
Intel i7-4810MQ 2.80 GHz, 8 hardware threads, unpinned; Ubuntu Clang 20.1.2 optimized.
Load 0.66 to 0.71; fastest median of five. Raise/catch with capture: 3119.9 ns/op;
find a caught failure's record: 20.4 ns/op. Current timings only, no speed ratio claimed.
