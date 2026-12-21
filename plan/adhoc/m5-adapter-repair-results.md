# M5 adapter lifecycle repair

Date: 2026-12-20. Base: `19d1c12836301233b7d91109b7b58dffd34e697a`.
Branch: `codex/m5-adapter-fixes`. Runtime/test commits: `40ad91eb`, `63c4f540`,
`d1f10288`; initial scratch plan: `ad84e6c5`. No source adoption or performance verdict.

## Behavior and ownership

PRV-04 is confirmed on main: issuing a pending read and dropping it before suspension
failed the new guard oracle on the original implementation (GCC build 3.1s/test 0.9s).
The local destructor guard now rejects pending unawaited reads. Completed unawaited,
pre-canceled and buffer-starved reads still release the reader slot; normal cancellation
and terminal reuse keep their existing behavior. Completed-read policy remains open.

PRV-01 uses stable allocated state. The presentation owns one reference; each external
read/write awaiter and the internal shutdown driver retain another. Native awaiters
are destroyed before their state reference. Close/abort, moves, assignment and
presentation destruction preserve the native operation and S until terminal completion
and final reference release. Native writes still borrow the caller's bytes and support
arbitrary ordered outstanding writes. Local tokens and the native completion rules remain.

The constructor now allocates and can throw `std::bad_alloc`; moves transfer a pointer
without moving S. Shutdown uses the existing default task/starter frame allocator,
whose OOM policy panics. No global allocator policy changed.

The detached hook retains arbitrary native exceptions unchanged. An already-known
shutdown failure transfers into one newly issued operation's completed result before
skipping native issue. In-flight operations consume their native terminal result first;
native errors/values and EOF take precedence, leaving the shutdown failure for later.
Successful read bytes are retained before observing shutdown failure and can be read
afterward. A repeated shutdown call observes a cached exception once. After close,
already-terminal native results remain intact and newly issued operations report closed.
Close prevents shared-cache observation; an unobserved exception and its runtime storage
remain retained until the final state reference releases them. Close/destruction do not
throw. Completed operations may still be dropped under the existing policy.

Caller inventory: both adapter headers; async adapter tests; simulation exchange tests
and benchmark; HTTP exchange listener, hello-exchange example and uring-server benchmark.
The shared stream contract also refers to the adapters. Every external runtime caller
builds under GCC 14/Clang 20; no return signature or token-policy conversion was needed.

## Functional and gate evidence

All commands used nice 5, build 6/tidy 4, serial jobs. Every owning session's actual exit
was collected; no job remains. Named plans preceded build selections, with no fallback.

- `async_io_test`: 88 cases on GCC, Clang and ASan; allocation test: 2 cases on all three.
  Adapter source has 24 cases, including delayed close, handle destruction counters,
  completion-before-resume, queued sends, close/abort/moves/assignment, exact native
  exception preservation, known-error multi-issue, retained read bytes, native failure/
  EOF precedence and already-terminal/postclose controls.
- `simulation_exchange_test`: 20 cases each; GCC 32-step build 6.3s/test 1.3s, Clang
  32-step build 11.8s/test 1.3s, ASan 32-step build 14.8s/test 1.8s.
- HTTP ordinary and pipeline exchange interop pass on GCC and Clang; combined4-step
  builds0.2/0.3s, test0.2+0.6/0.2+0.7s. Benchmark callers compile on both compilers
  (4 named steps each,5.4/7.7s); no benchmark execution or timing claim.
- Complete `tools/check.py gate async-io --no-fix`:actual exit0, elapsed157.34s.
  Tidy9 units6.5s; deps109s; hosted6 tests each1.5/1.5/2.0s; release4.8s;
  standalone configure/build/tests0.5/14.1/4.6s. Five named link probes scheduled
  133/133/134/128/128 local steps; observed0.5/0.5/0.5/0.3/0.3s establishes compiler
  cache reuse, not656 cold compilations. No outer or last-line run.
- Initial tidy failure was a counted fixture move warning; explicit trivial base-handle
  copying fixed it. Failed lint was rerun successfully before the complete gate.
- Hosted registration is a normal `vtr_test` with build-target metadata. Component-only
  tests-off configuration omits both tests while retaining the example. Freestanding
  configurations omit the allocation test. No discovery/continuation workaround.

The post-gate header edit only clarifies retained exception storage; formatting/source
checks and GCC/Clang syntax probes pass, and selected binaries were rebuilt for final
cost captures. Runtime bodies and tested inputs are unchanged.

## Mutation selection and retained closure

Current spec: 103 entries. Current unique adapter selection 74-102 has 29 entries:
27 killed and two existing expected survivors81/82, with their reasons preserved.
Current mutation executions use effective preset `linux-gcc` (the CLI default).

- Final19 (`74-76,84-99`):19 compiled,12 clean baseline oracles,19 kills,0 invalid,
  actual117.31s. Initial15 failed with survivor89; its insufficient oracle was replaced
  by an independent live-native-handle counter checked before subsequent operations,
  with normal child exit avoiding cleanup masking. Initial15 elapsed was not recorded.
- Allocation3 (`100-102`):3 compiled,2 clean oracles,3 kills,0 invalid,13.33s.
- Refresher10 (`77-83,88-90`):10 compiled,8 clean oracles,8 kills plus two expected
  survivors,0 invalid,58.53s. It refreshes the three oracles using the corrected counted
  fixture and closes every remaining adapter entry. Overlap88-90 is not counted twice.

Retained 0-73 are the exact 74 entries from the checked main/reader-append closing proof
(that prior full87 run compiled87, passed46 baselines, killed84, expected3; origin:
[reader-append self-review](../self-reviews/2026-12-19-m5-reader-append.md), main merge
`e8c7d0de`). Current filters resolve only into unchanged async_io_test,
legacy, packet and stream test source units. Ninja's consumed project dependency closure
contains 50 files, every byte equal to base; all 74 entry objects equal their base objects.
The lead also verified all 50 inputs and all 74 entry objects directly against historical
`e8c7d0de`, with zero differences, establishing the historical-to-current source path.
The actual normalized GCC compile commands and each file's SHA256 are captured in
`/tmp/vtr-m5-adapter-fixes-cost/retained-closure.json`
(SHA256 `54daf72e8863a6d032a0a3a8a0c27f23d9e4d853c31bcabf582907d57aa23111`).
The changed adapter test unit and isolated global-new executable are outside those
filtered runtime paths. The lead accepts the old87 proof as checked-main historical
evidence. Its effective preset, argv and raw log are not retained in that self-review;
the historical CLI's GCC default alone cannot establish the absence of an override.
The unchanged74 retain their historical compile/verdict status with that provenance
limitation, without a new GCC-specific claim. The103-entry ledger is explicitly mixed
historical/current:100 kills/3 existing expected survivors, combining29 current GCC
entries and74 retained entries. No103-entry fresh or GCC-specific run is claimed.

## Selected and unselected cost

Baseline22 named steps/compiler built the selected `http_hello_exchange` and unselected
`http_hello` in4.1/2.6s. Both targets were absent locally; short observed builds do not
prove cold compilation. `nm -C` establishes the selected adapter instantiation. Baseline
ELFs remain preserved. Final `footprint.py diff ... --symbols` results:

| Consumer | text delta | rodata delta | data delta | bss delta |
|---|---:|---:|---:|---:|
| selected GCC | +2432 | +192 | +32 | 0 |
| selected Clang | -1888 | +180 | +24 | 0 |
| unselected GCC/Clang | 0 | 0 | 0 | 0 |

Unselected ELFs are byte-identical, including all sections and initializers. SHA256:
GCC `00d38d90ecea6f0f73bedc87fa44e014b9a49c448455b9fad896e97079e1c662`;
Clang `5e62bda78b3821fa8ddca70df81ed98cf9e7971f0c9fb411f8f086ed5d9ca393`.
They instantiate no adapter, hence add no helper fields, allocations or recurring work.

Actual tcp_exchange64 layout: presentation176->8, heap state88, read awaiter160->176,
write awaiter160->192 bytes. GCC state/shutdown class dumps and baseline ELF GDB layouts
are retained. The two shutdown frame records in the GCC syntax capture are208 and96
bytes before frame allocator trailers; frame size/rounding is compiler/profile dependent.
The allocation regression measures exactly one stable allocation/free and two default-pool
shutdown frame allocations/frees, including retention through the final external awaiter.
Heap allocator overhead is additional; type sizes are not a physical retained-heap claim.

The same one-pointer native-handle model using real stream_ops was compiled on both
pointer widths. Cortex-M33 uses actual devkitARM GCC16 and the checked toolchain's
16KiB CPU/zero page-chunk definitions.32-bit presentation104->4, state48, read88->96,
write88->112 bytes;64-bit model matches the actual tcp_exchange64 sizes above. This is
a layout/compile capture, not a32-bit hosted runtime or selected32-bit HTTP claim.
Direct host-m32 failed for absent libstdc++32 config headers; an initial cross syntax
attempt lacking profile definitions failed, then the actual profile compiled cleanly.

Final selected ELF SHA256: GCC
`7dc0704554f07fac3516e9ce91c0b48cfb38b131152833be0090dbcf66bfbe6c`, Clang
`a0226881ea46bde35ebe3a0f781162c4f607cd23607b0f48f7f1ce8cbb34150e`.
Raw ELFs, symbol lists, layouts and section/symbol diffs are under
`/tmp/vtr-m5-adapter-fixes-cost/`. Main-header blob identities used by baseline syntax
captures match the checked base; no other tree was changed.

## Logs and handoff

Full logs/timing files share `/tmp/vtr-m5-adapter-fixes-` prefixes:
`gate`, `affected-mutations-final`, `refreshed-mutations`, `allocation-mutations`,
`consumer-gcc`, `consumer-clang`, `sim-gcc`, `sim-clang`, `sim-asan`.
The failed first mutation log is `affected-mutations-first.log`; failed tidy is
`tidy-first.log`. Component gate also preserves per-stage logs in build/logs.

Only phase 11b's repair anchor is updated. The reviewed off-main sources remain frozen;
any selected off-main adapter still needs equivalent repair at adoption. PRV-02, the
0053/0054 verdict, completed-read policy and all other M5 gaps remain open. No source
copied from off-main work, no decision added, no outer/last-line/push/worktree cleanup.
Lead owns PLAN/history/milestones regeneration and final merge/check. The same worker's
self-review follows lead review/merge, not this implementation handoff.
