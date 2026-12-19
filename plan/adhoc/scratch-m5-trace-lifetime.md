# M5 T2 exception trace lifetime (partial: design investigation)

- Concrete callers: throw-trace's `find`, `detail::attach_awaited`, causes tests,
  `tests/freestanding/throw_causes.cpp`; web error rendering calls `find` while the
  caught exception remains alive. Existing allocation and throw interposition in
  hal/linux/throw-trace-linux must retain sanitizer forwarding.
- Domain: images use the in-tree runtime and core-local exception references; Linux
  uses dynamically linked libstdc++ with exceptions transferable between threads.
  Preserve original `throw;` / exception_ptr traces and never-thrown absence.
- Image design: expose a separately linked accessor naming core and primary pool
  slot; select a trace record by that index. Allocation wrap clears that slot before
  returning fresh storage (including make_exception_ptr); dependent records resolve
  to their primary. Do not change runtime records or add throw-path hooks. Inactive
  links must discard accessor and capture completely. Per-core records avoid sharing
  between cores without relaxing the core-local reference contract.
- Linux design: bounded shared table, synchronized for capture/find/awaited/destruction;
  retain original destructor in each entry, install trampoline only for admitted
  entries. On final destruction, copy original destructor and release table entry
  under the lock, then call original outside the lock, permitting reentrant throws.
  Null original destructor is allowed. Overflow keeps original destructor and counts
  the dropped trace. Capture backtrace before locking; avoid callbacks under lock.
  Allocation invalidation and table lookup must synchronize too. Never use a seqlock
  to copy non-atomic record storage concurrently (that is a C++ data race).
- Transitions: free -> allocated/untraced -> thrown/traced -> caught/retained/rethrown
  -> final release -> free. Constructor failure and make_exception_ptr stay untraced;
  address reuse cannot inherit a trace. Hosted overflow stays untraced through later
  rethrows. Destructor reentrancy may reuse a freed table entry safely.
- Budget blocker: default image pool has four slots. Four held primaries require at
  least one extra slot for sequential fresh throws and for dependent rethrows during
  verification. Five slots suffice if verification catches each dependent separately.
  Eight additional throws are sequential, not eight simultaneously retained objects.
  Global pool growth is rejected. Lead approved investigation/implementation of typed
  `basic_exception_pool<N>` / `basic_core_state<N>` with permanent default-four aliases,
  explicit four/five instantiations, capacity-typed accessor/link mismatch detection,
  and exactly one runtime archive selected by each image. Generic span/view rejected:
  it risks default fields/indirection. Generated same-name capacity headers rejected:
  they retain ODR mismatch risk. Image helper currently injects default cxxabi; explicit
  runtime selection must preserve its default and make stress selection reviewable.
- Footprint estimates, not measurements: selected image record remains about 272 B
  per slot on 64-bit; per-core storage multiplies this by configured cores. Five-slot
  stress fixture adds one runtime record+64-byte object+occupancy byte and one trace
  record relative to four; alignment may add padding. Accessor should cost tens to
  low hundreds of text bytes only when selected. Hosted table of 16 entries estimated
  at 4.5 KiB plus lock/counters; precise capacity remains a design choice. Unselected
  requirement is exactly +0 text and RAM, with no recurring work or init changes.
- Acceptance: retain four primaries through eight later throws with byte-for-byte
  original frame identity on Linux and all five no-OS presets; adverse overflow,
  release/reuse, null/reentrant original destructor, cross-thread find/destruction,
  make_exception_ptr and dependent/rethrow checks; meaningful killed mutations.
- Before code: read applicable code/CMake/test rules and new-library workflow; inspect
  actual preset registrations, lint/size headroom, and footprint tool interfaces.
  Lead currently permits READ/PLAN only while dependencies run. After GO, first image
  build establishes selected/unselected text+RAM baselines and selection via nm on
  x86-64/AArch64 before test expansion. Request MEASURE quiet window for timings.
- Completion requires both compilers, ASan/UBSan/TSan, component gates/standalone,
  affected coroutine/causes regressions and five image profiles. Retire decision 0105
  consequence/docs only with proof. Lead owns generated PLAN.md and merges/pushes;
  self-review waits for lead's post-merge resume. Implementation now exists; acceptance
  remains partial until the remaining gates, mutations, sanitizers and image checks run.

## Baseline evidence (before source edits)

- Revision: main `4edce413`, plan-only HEAD `6242b52a`; source unchanged. Artifacts copied
  to /tmp/vtr-m5-trace-artifacts/base/kvm-x86_64/ (ELFs and linker maps).
- `nice -n 10 tools/check.py build -p kvm-x86_64
  throw_causes,freestanding_link_probe`: configure 1.1 s, 134 build steps 7.3 s, PASS.
  `nm -C`: selected throw_causes has `__wrap___cxa_throw`, capture ring and
  `vtr::cxxabi::this_core_state()`; unselected freestanding_link_probe has
  `this_core_state()` and neither capture symbol. Thus both link the actual runtime.
- `footprint.py report`, bytes: throw_causes text 53127, rodata 6900, data 3864,
  bss 479267; freestanding_link_probe text 113159, rodata 7444, data 3032, bss 479267.
  These are baselines, not opt-out delta proof; after-change diff remains required.
- Source lint and size checks PASS for runtime.hpp, trace.hpp, throw_trace_test.cpp
  and cxxabi_runtime_test.cpp (four files, zero size failures).
- AArch64 same named baseline build PASS: configure 1.2 s, 134 steps 7.6 s.
  Artifacts at /tmp/vtr-m5-trace-artifacts/base/qemu-aarch64/. Selected throw_causes
  text 60024, rodata 6272, data 3480, bss 557216; unselected freestanding_link_probe
  text 105080, rodata 6080, data 2624, bss 557216. Same nm selection verified.
- Baseline tests (script metadata inspected with --plan first): x86 throw_causes_qemu
  PASS 1.5 s, coro_exceptions_qemu PASS 1.4 s (build 2 steps 2.4 s); AArch64
  throw_causes_qemu PASS 6.0 s. AArch64-kernel throw_causes build PASS 51 steps 8.6 s,
  test PASS 0.2 s (one dtb build step 0.1 s). These are baseline regression probes,
  not new accessor probes or final implementation evidence.
- Cortex-M baseline build PASS 30 steps 2.5 s, throw_causes_qemu PASS 0.2 s;
  RV32 baseline build PASS 30 steps 2.3 s, throw_causes_qemu PASS 0.2 s.
- First accessor source unit: selected nm names `slot_of_exception` and pool `index`
  verified on x86/AArch64. Both unselected section deltas exactly zero. `diff --same`
  ignores only `^GCC_except_table` zero-byte compiler labels (x86 labels 13/14 changed
  counts with identical total bytes; AArch64 had no symbol differences).
- Accessor+slot-index capture first selected diff: x86 text +416, rodata +224,
  data +80, bss +0; AArch64 text +0 (padding), rodata +224, data +72, bss +0.
- First per-core capture diff against original baseline: x86 text +512, rodata +224,
  data +80, bss +16384; AArch64 text +0, rodata +224, data +72, bss +8192.
  Actual capture ring symbols: x86 1120 -> 17920 bytes (16 configured cores),
  AArch64 1120 -> 8960 bytes (8 configured cores). Section deltas include page padding.
  Growth is selected-only storage for one record per exception slot per configured core.
  Both unselected section/symbol diffs still exact zero. This remains partial work;
  hosted implementation has not yet passed a build or tests, typed stress not started.

## Implementation evidence (verification incomplete)

- Typed conversion initially grew unselected rodata by 80 B solely through assertion
  file/function strings. Retaining concrete default pool/state and the two default
  diagnostic sites removed that cost. Small default release body is explicitly mirrored
  with the generic implementation; no whole state machine copy.
- After active_state/archive selection changes, unselected sections remain exact zero
  delta on both architectures (all four section sizes above). Symbols rename four
  runtime operations and the optimized accessor, preserving every code byte size;
  binaries are not claimed identical. Selected current x86 delta: text +672,
  rodata +400, data +96, bss +16384. AArch64: text +0, rodata +400, data +96, bss +8192.
- Five-slot lifetime image PASS on all profiles: x86 1.4 s; AArch64 6.0 s;
  AArch64-kernel 0.2 s; Cortex-M 0.2 s; RV32 0.2 s. Original frames, dependent-primary
  slot mapping, exact five/four/zero occupancy and never-thrown absence checked.
  x86 map selects only stress archive; nm has configured_core_state<5> and
  slot_of_exception<5>. Stress ring/state symbols: x86 22400/14848 B;
  AArch64 11200/7424 B. Capacity-mismatch negative test initially PASS Cortex-M/RV32;
  exact-six matcher and matching-five mutant/control still require rerun.
- First full named component unit runs PASS on GCC (build 4.6 s) and Clang (5.1 s):
  cxxabi runtime/LSDA/personality/RTTI (15/8/11/3 cases), throw-trace
  capture/awaited/causes/names (16/5/8/13), Linux capture/appended (10/5).
  Individual suites 0.1 s except Linux capture 0.3 s.
- Global mutation specification validation PASS: 154 specs, 5433 entries. Existing
  moved runtime entries retargeted, obsolete ring-bound entry removed; new lifecycle
  mutation proof and component gates remain pending. No task checkbox ticked yet.
- [x] Measure the updated hosted capture/find benchmark in a lead quiet window:
  `tools/bench/collect.py --runs 5 throw_trace_bench`: current raise/catch 3119.9 ns/op,
  find 20.4 ns/op. Intel i7-4810MQ 2.80 GHz, 8 threads, unpinned; Ubuntu Clang 20.1.2,
  optimized; lock held, load 0.66 to 0.71; fastest median of five. No comparison claimed.
