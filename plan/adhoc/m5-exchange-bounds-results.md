# M5 ordinary SEND and adapter chunk repair

Date: 2026-12-20. Base: checked main `26b9278f`.
Branch: `codex/m5-exchange-bounds`. Scratch `9e264cd8`, ordinary repair `7b518a1b`,
adapter/cases `9ccacbfd`, release naming `4b2a7b22`/`a944342f`, proofs `0fdd3202`,
fixture cleanup `9492142b`. No prototype source adoption or contract verdict.

## Behavior and proof boundary

Ordinary exchange submission calls `exchange_send_length`, bounded by INT_MAX.
Linux v7.0 `io_uring/net.c`, `io_sendmsg_prep`, stores SQE length in signed int and
rejects negative lengths (lines 397-399):
[pinned kernel source](https://raw.githubusercontent.com/torvalds/linux/v7.0/io_uring/net.c).
Shorter kernel acceptance still advances through ordinary partial completions.
The total span has no new limit. Shutdown waits until the full logical write ends.

`on_send` retains its existing `in_event` lifetime wrapper and calls the extracted
terminal body. Zero progress sets `io_failure` before pumping, ending current and
queued writes without another submission. Native negative errors and cancellation
retain their rules. State fields/layout are unchanged in a private header.

Bounded tests cover numeric 0/1, signed-limit neighbors, 2^32 and size_t maximum;
actual terminal-body zero/negative/cancel transitions; positive partial progress then
a scripted zero terminal result. The latter posts its remainder on a real ring/socket
and redirects only the result through the original callback/wrapper. The fixture owns
that redirection through cleanup, including assertion failure. These are scripted event
proofs, not a claim that a real TCP peer produced zero in the measured run.

The byte-stream adapter previously borrowed the entire span into a 32-bit lease.
Its private cursor now owns logical offset, remaining count and final-option selection.
Each terminal iteration borrows a representable region from that offset. Partial
acceptance retains the remaining bytes; intermediate submissions receive no shutdown
or flush option. A submission covering the final remainder receives the original
option, which the byte-stream contract applies only after accepting its entire region.
Zero progress and partial-error output break rules remain. Borrowed caller bytes,
ordered outstanding writes, slicing and terminal reuse requirements are preserved.

Small-cap cursor cases exercise the actual multi-chunk/partial/final-option state logic;
real default-cap coroutine cases cover partial writes, errors, cancellation, ordering
and shutdown options. No fabricated large span, >4GiB allocation or large-payload
execution was performed. No new coroutine or allocation call site was added; existing
frame size did grow as measured below.

## Functional validation

Commands use build6/tidy4/nice5, serial jobs and effective presets `linux-gcc`,
`linux-clang`, `linux-asan`. Named selection plans preceded builds. Every owning exit
was collected; no jobs remain. GCC14 and Clang20 configurations were explicit.

- GCC: 91 async cases, 26 ordinary exchange cases, ordinary/exchange HTTP interop
  pass; 5-step build2.9s, tests1.5/1.1/0.2/0.2s, external6.36s.
- Clang: same cases plus pipeline exchange; 7-step build4.7s, tests1.5/1.1/0.2/
  0.2/0.7s, external8.90s. GCC pipeline exchange separately passes0.6s.
- Simulation exchange20 passes GCC and Clang: GCC consumer selection34 steps6.3s,
  including pipeline client; simulation test1.3s/external8.60s. Clang32 steps11.9s,
  test1.3s/external13.41s. This exercises the changed B-to-stream adapter.
- ASan:56 steps16.3s; 91 async/26 exchange/20 simulation cases pass2.0/1.4/1.8s;
  external22.01s. The final full gate repeats ordinary tests after the fixture fix.
- First committed-source preflight deps passed105s/external105.77s:1243 tool tests,
  120 libraries/0 errors, source2038. Initial release/lint preflight24.30s: tidy25
  translation units13.4s passed; uring release failed only for unlisted private header
  and test source naming. Renaming/listing fixed it; failed release rerun4.84s passed.
- Complete `tools/check.py gate uring,async-io --no-fix`: actual0/external235.80s.
  Tidy25 units13.6s, shared deps106.9s; uring8 registrations each compiler/ASan pass
  14.6/14.6/14.9s, release4.7s, standalone configure/build/tests0.6/20.3/14.8s.
  Async6 registrations each pass1.5/1.5/2.0s, release4.8s; standalone correctly skips
  because its CMake inputs are unchanged. Five freestanding link probes schedule
  133/133/134/128/128 steps and finish0.5/0.5/0.4/0.3/0.3s: compiler-cache reuse,
  not656 cold compilations. No outer or last-line run.

## Mutation closure

All current executions explicitly use `-p linux-gcc`, compile before verdicts, run
clean baselines and retain logs with `/usr/bin/time -p` actual elapsed/exit/restoration.

- Uring0-31:32 compiled/20 clean baselines/30 kills/expected7,11;253.33s.
  Estimator classified six TAP namespace wrappers as images; these execute
  `uring_tap_netns`, not QEMU. The four named consumer build plan totals11 steps.
- Uring32-56:25 compiled/15 clean/24 kills/expected45;136.16s.
- New uring57-59: final fixture refresh3 compiled/3 clean/3 kills;6.78s.
  Initial three had2 kills/57 invalid (unused clamp constant),10.13s. Corrected
  length mutant separately compiled/killed3.25s before the final refresh. Invalid
  compilation is not a kill and repeated executions are not new unique entries.
- Thus all60 uring entries have current coverage:57 kills/3 existing expected.
- Async74-102:29 compiled/20 clean/27 kills/expected81,82;170.72s.
- New async103-106:4 compiled/2 clean/4 kills;24.11s.
- Async0-73:74 unchanged historical entries retain the prior accepted status.
  `/tmp/vtr-m5-exchange-cost/retained-async-closure.log` records entry equality to
  checked26b, all50 consumed project-input SHA matches and four normalized actual
  GCC commands equal to the prior capture. The lead independently verified these.
  Prior provenance is `m5-adapter-repair-results.md` and its original reader-append
  evidence: historical effective preset/argv/raw log were not recorded. Source
  continuity cannot fill that metadata gap. No new GCC-specific historical claim.
  Async107 total is mixed historical/current:104 kills/3 expected, combining33
  current entries and74 retained; it is not107 fresh executions.

## Actual selected and unselected costs

Raw immutable binaries/diffs/layout captures: `/tmp/vtr-m5-exchange-cost/`.
HTTP baseline pair25 named steps/compiler took GCC0.3s/Clang0.2s; local absence
of targets did not prevent compiler-cache reuse. `nm` confirms exchange selection.

| Actual consumer | text | rodata | data | bss |
|---|---:|---:|---:|---:|
| ordinary exchange HTTP, GCC | 0 | -32 | 0 | 0 |
| ordinary exchange HTTP, Clang | +16 | -52 | 0 | 0 |
| cursor-selected simulation, GCC | +192 | +96 | +32 | 0 |
| cursor-selected simulation, Clang | +336 | +104 | +24 | 0 |
| unselected ordinary HTTP, both | 0 | 0 | 0 | 0 |

HTTP does not select the changed B-to-stream cursor. The simulation consumer does;
its actual sim::stream pump symbol is verified. Exact checked-base baseline selected
simulation builds scheduled39 steps/compiler (seven common-library steps beyond
the initial32 estimate), taking6.4/11.9s; no benchmark execution. Baseline/current
ELFs are retained under `base-{gcc,clang}`/`current-{gcc,clang}`. The simulation source
is unchanged; the positive selected correction costs are accepted by the lead.

Existing selected sim pump frame records from `frames.py`: GCC440->472 bytes,
Clang248->264 bytes. These exclude allocator overhead and rounding. Frame allocation
call sites/count policy are unchanged; no claim of equal physical retained allocation.
Adapter object/awaiter declarations and ordinary exchange state fields are unchanged.

Unselected HTTP ELFs are byte-identical, including all sections/initializers. SHA256:
GCC `00d38d90ecea6f0f73bedc87fa44e014b9a49c448455b9fad896e97079e1c662`;
Clang `5e62bda78b3821fa8ddca70df81ed98cf9e7971f0c9fb411f8f086ed5d9ca393`.
No cursor/exchange fields, initialization, allocations or recurring work are selected.

## Handoff

Full logs use `/tmp/vtr-m5-exchange-` prefixes: `full-gate`, `final-gcc`, `final-clang`,
`consumers-gcc`, `consumers-clang`, `asan`, `adapter-refresher`, `ordinary-refresher`,
`other-uring-proof`, `final-new-uring`, `new-async-mutations`; failed first proof and
release logs are preserved. Gate per-stage details remain in `build/logs`.

Only phase11b changes: current-main repair is covered, with a conditional open child
for any off-main source selected at the verdict. Frozen prototype source is untouched.
No decision record, copied runtime, API conversion, milestone move, push or cleanup.
The lead regenerated and checked PLAN at the no-jobs handoff; no history/milestone
status change.
The same author's self-review follows lead merge/check. Other M5 work remains open.
