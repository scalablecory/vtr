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
  self-review waits for lead's post-merge resume. No implementation or tests run yet.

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
- AArch64 same named baseline build started next; no overlapping build or source edit.
