# Freestanding link coverage evidence

The consumer property `VTR_NO_GC_SECTIONS` selects the profile's final no-GC option.
All compiled portable libraries and drivers remain under whole-archive. The probe
explicitly selects the existing throw-trace capture interface, whose wrap options
resolve its real ABI references. Ordinary consumers keep their GC options and compile
flags. The retained `freestanding_link_probe_no_gc` test replays the generated Ninja
link into temporary outputs: the unmodified link succeeds, an added unused external
missing reference fails naming that symbol, and a final GC option discards it and links.
It never runs the linked output or post-link image commands.

Effective no-GC exposed missing `memchr` providers on Cortex-M and RV32. Both now provide
the bounded unsigned-byte C ABI search. `cm_memchr_qemu` and `rv_memchr_qemu` call the
actual providers through a volatile pointer and check first-match pointer identity,
subspans, negative and oversized int conversion, bounds, misses and zero count on valid
storage. Provider code in the probe is 28 bytes on Cortex-M and 26 on RV32.

## Retained verification

- Five native presets: `freestanding_link_probe_no_gc`,
  `freestanding_link_probe_qemu`, `freestanding_link_probe_cxxabi_state`, and
  `freestanding_link_probe_unwind_tables` all passed. QEMU times: KVM 1.3 s,
  AArch64 UEFI 6.0 s, AArch64 kernel 0.2 s, Cortex-M 0.2 s, RV32 0.2 s.
- Full final platform gate passed: complete deps/tool discovery 104.8 s,
  mps2-an505 11 tests in 0.8 s and release 5.0 s; riscv32-virt 26 tests in 2.7 s
  and release 4.7 s. Lint passed for both. Native providers compile under
  their established GCC toolchains; they are not hosted sanitizer targets.
- `tests/freestanding/mutations.json` entry 0 restores GC: killed (zero invalids).
  Both platform runtime specs with `--since main` selected entries 0–6 (three new,
  four existing): 7/7 killed per spec, zero invalids. New entries 0–2 also ran alone,
  3/3 killed on each platform. Estimates were 4 min for the policy entry, 8 min for
  each new provider selection and 23 min for each closing runtime selection; actual
  cache-hot runs completed in seconds.
- Real tests-ON/OFF configurations on both MCU presets verified that the new memchr
  image targets exist only with tests ON while ordinary constrained_demo targets remain
  in both. The production search loop is adapted from the existing UEFI/rp2350 provider
  pattern: mirrored-copy comments now name all four locations, with extraction recorded
  in `plan/upkeep.md`. The UEFI/rp2350 edits are comments only; their runtime mutation
  suites were not expanded for those comments.
- `footprint.py diff --symbols` on actual constrained_demo images captured immediately
  before the providers and rebuilt after: every section +0, zero names differ on both
  MCU presets. KVM hello_minimal Berkeley text/data/bss is 326924/7816/516161,
  identical to the lead's current main baseline. AArch64 hello_minimal is
  300757/7360/594097; no current main baseline was available for a delta claim.
  Both actual hello_minimal no_trace footprint checks passed (0.1 s each).
- Current no-GC probe Berkeley text/data/bss: KVM 136284/3352/495651;
  AArch64 UEFI 796865/12392/565408; AArch64 kernel 935137/12248/581792;
  Cortex-M 365064/1900/20112; RV32 454434/1996/20484. These retain unused code
  intentionally; they are capture consumers and are not opt-out footprint controls.
  No verified current main probe baseline was available, so no before/after probe
  growth figure is claimed. Generated probe GC option order on every preset is
  `--gc-sections`, then `--no-gc-sections`; regular consumers still finish with GC.

One interrupted attempt (exit 130) started a test family with missing new image labels;
it is not gate evidence. Explicit build-target labels now cover the new memory tests and
the existing constrained_qemu mutation oracles. Fresh metadata plans confirmed named
prerequisites before successful reruns. No unqualified build is part of passing evidence.

Merged-tree lead verification: `readme_image.py measure --build --check` rebuilt
hello_web and hello_minimal in five steps (3.4 s); published README/showcase image
measurements match, with no document drift. The four KVM probe checks passed again
(no-GC 0.4 s, QEMU 1.4 s, state/unwind 0.1 s each), after a two-step named build
(5.3 s). Single-core hello_web_qemu passed in 16.8 s and m1_uefi in 22.0 s after
the named 41-step build (44.8 s), with explicit prerequisites inspected first.
No hosted TLS/network investigation, outer tier, last line or optional scanner suite
was run for this task.
