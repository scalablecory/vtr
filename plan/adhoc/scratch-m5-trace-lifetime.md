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
  Global pool growth is rejected. Investigate a test-only runtime composition with
  explicit five-slot backing storage and identical runtime operations; prefer a span
  storage view plus typed backing owner over macros changing a shared-header constant.
  This is a proposed alternative pending lead review and footprint measurement.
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
