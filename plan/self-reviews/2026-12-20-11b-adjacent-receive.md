# Adjacent receive experiment self-review

2026-12-20. Phase11b, native HTTP with carry/append/adjacent refill, under
`plan/phase-11b-io-model.md`. Branch: `codex/m5-adjacent`. Reviewed off-main revision:
93108725; production/proof source1e559745, matched benchmark source653752e8.
Lead explicitly accepted the complete experiment/report, independently audited the
artifacts and exits, and handed off this review. Checked main e215c55b was already
an ancestor; lead's final merge reported already up to date, no conflicts/fixes.
This is an off-main review, not a source-adoption merge or cost-criterion waiver.

## Process

I would retain the staged ABI/capability, ownership, integration and cost checkpoints,
but settle independent connection progress before growing the ownership implementation.
The group-wide pending-receive reservation was not a viable shared-group solution:
idle A could block ready B. The bounded pinned-kernel lookup did not establish the
needed cross-request cursor/CQE guarantee; that is uncertainty, not proof of kernel
reordering. Per-fd groups with one outstanding receive provided a correct selected
experiment, while shared-group adjacency remained unproved.

For benchmarking, I would fix the workload matrix before drafting implementation:
same handler category, request, response, validation, generation and copy duties in
every mode. The canonical large-response question needs tiny GET to64KiB response;
the existing64KiB POST/echo functional peer is not a substitute. The lead corrected
my initial bidirectional cost proposal before that benchmark was implemented.

I would also budget warm idle roots first:32 idle peers plus one active connection
can retain66 roots with entries2. The common source pool became128 on all five modes,
avoiding a capacity-limited sample, while existing exhaustion tests stayed unchanged.
Initial and post-burst snapshots were necessary; constructor-only idle cost was incomplete.

## Inefficiency

The first full gate failed only on a101-character Python status line. Wrapping it
preserved exact output. I then reran component-wide lint:58TUs/67.4s, before the
required whole gate repeated58TUs/66.8s. A failed-file Python preflight followed by
the still-required full gate would have avoided that broad intermediate repeat.
The corrected full gate exited0 in288.86s; the first log's970s write interval was
not a direct elapsed-time measurement and must not be labeled one.

Cold HTTP standalone selected520 steps:360CXX compiles/160links,280.6s plus31.7s
tests; warm build0.1s/tests19.9s. This repeats the existing standalone consumer-scope
request near the top of `plan/tools.md`; cache warmth does not fix cold selection.
I did not modify tooling or interrupt the live gate because it appeared slow.

Some source lookups guessed nonexistent split headers before inventorying the actual
Files entries. A broad late grep of `plan/tools.md` also produced hundreds of hits
and truncated output. Narrow literal searches and bounded ranges would have saved
context. Long draft reports delayed concise status updates; committing the compact
evidence inventory before the gate was sufficient, with consolidation after costs.

## Rework

- The wrong-fd mutation initially survived. The repaired panic oracle exits the child
  immediately if the intended guard fails to fire, so destructor assertions cannot
  substitute for it. Ownership proof joined14 retained plus rerun11–12 into16 unique
  kills; the original15/16 result was not retrospectively called an all-killed run.
- Draft SEND handling needed32-bit length clamping and a defined zero-progress result.
  Bounded arithmetic/completion models covered those without a multi-GiB allocation.
- The selected mixed HTTP example initially returned empty ordinary greetings because
  its handler category was wrong. Making that selected handler awaited fixed dispatch;
  the peer expectation stayed exact. Its extra route/mixed handler then made it an
  unsuitable isolated adapter-cost comparator, so matched benchmarks use common handlers.
- Unexpected timeout CQE errors could cause repeated retry scheduling. The correction
  ends the actual waiting read, preserves held data and permits a later read to recover.
  A model wraps a real terminal timeout callback and labels injected dispatch errors;
  it does not claim those errors were observed from the kernel.
- The first19 integration mutants preceded that correction. Six current proofs are
  four affected reproofs plus two new timeout/callback entries; with15 retained kills,
  the result is21 unique, not25 unique. No unchanged407/169 replay was needed.

The lead's final reviewed handoff required no merge or implementation repair. Earlier
lead review caught real design/oracle gaps; I should have exposed their minimal
counterexamples before writing the corresponding broader implementation.

## The work product

The selected lifetime separation is useful: pending requests, kernel suffixes, app
parts and physical roots are distinct. Close/cancel drains before unregister; orphan
parts keep storage alive after group-ID return, with source unlink/nulling and explicit
ring/pool lifetimes. Reader fallback preserves retained bytes on refusal and prevents
the sole-entry full-root suffix from waiting forever on itself. Defaults keep ordinary
lease/table/reader sizes; unselected allocated sections passed+0 in five comparisons.

The selected cost objective nevertheless failed: tiny instructions were3.59% above
adapter, ring calls did not fall, and per-fd groups add state/mapping/idle-root costs.
State304 includes control128; entries112 and descriptor page4096 are separate, plus
source40, handle8 and root loans. Measured heap448 includes32 allocator bytes beyond
state+entries. None of this proves resident total or actual coroutine-frame allocation.
Read/write awaiters avoid their own task frames; HTTP/reader frames and elision were
not exhaustively measured. Existing carry/append arena growth memcpy is not universally
charged to reader_stats; HTTP and kernel copies are outside those counters too.

Universal kernel/source support, shared-group adjacency, exhaustive state-heap/mmap/
unregister fault injection and adjacent record-endpoint integration remain unproved.
Ordinary carry/append record21 is regression evidence only. Ordinary EOF/cancel/close
was tested; the exact held heap-frame lateEOF probe, HTTP54 repair and named M6
diagnostic stream remained outside scope. Five freestanding link probes were BUILDS,
not QEMU boots. No outer/last-line/TAP measurement or M5-completion claim was made.
These are boundaries for later work, not reasons to adopt or expand this failed-cost
prototype now. Source, branches and immutable prior artifacts remain preserved.

## Scripts and tools

Existing `plan/tools.md` requests already cover the repeated manual procedures here:

- Extend `footprint.py diff` with retained inputs/full sections/compiler provenance.
  The scratch inventory/comparison/provenance scripts preserved17ELFs in6manifests;
  all allocated sizes matched. Root-normalized compiler commands and raw sections
  distinguished debug paths/build IDs and one diagnostic line word from code growth.
  A retained mode would replace those scripts without introducing another command.
- Extend retained mutation results with source/oracle identities and unique/reproof/
  retained joins. This session manually joined ownership16, integration21 and explicitly
  retained reader18 plus ownership16 at integration, rather than replaying old suites.
- Persist gate aggregate exits/elapsed independently of the owning session. The warm
  full rerun used `/usr/bin/time`; earlier live-session recovery and the misleading
  log interval are further observations for that existing request.
- Extend existing lock/collect output with sampled loads and retained raw function
  profiles. The scratch measurement script retained raw0/N profiles, six wall logs,
  two idle logs, exact commands and load samples. Lock admission0.30, sampled0.295–0.713,
  end0.737 and actual44.935s remained distinct. Wall median-of-three process medians
  was explicitly labeled, rather than silently equated with collect's fastest median.

The analysis script only summarizes captured data; it runs no benchmark. These are
evidence for extending existing requests, not proposals for parallel new tools.

## Instructions

The worker instruction says, “After a gate fails, fix and rerun only the failed steps
(`--only tests,release`), then the whole gate once before you report.” It correctly
retains the final full gate, but its stage-level wording led me to repeat broad C++
lint for a Python-only line repair. Clarify cheapest failed-file preflight followed
by the mandatory whole gate; do not add an approval pause or weaken final coverage.
`tools.md` already names `py_lint.py FILE`, but its pre-edit direction is specifically
about docstrings, not this post-failure choice.

Existing test rules already require tracing the oracle to the mutated line. The
wrong-fd survivor was my missed application, not a need for another generic rule.
Likewise, existing measure guidance requires equal duties and separates admission
from continuous quiet: the benchmark and load issues refine this task's recipe,
rather than justify duplicating those general instructions. The explicit off-main
review handoff worked and should remain separate from source adoption.

## Recommendations

1. **Agent:** clarify failed-file Python preflight versus broad failed-stage lint,
   retaining the final complete gate. Example: the one-character line repair above
   did not need an extra58-TU tidy before that full gate.
2. **Prompt:** for future incremental receive work, require idle-A/ready-B progress
   and initial/post-burst root accounting before accepting an ownership mechanism;
   require evidence for shared cursor ordering or label per-fd groups separately.
3. **Skill:** refine the matched-measurement recipe with handler category, complete
   payload oracle and exact transfer direction fixed before building comparators;
   keep idle atexit work separate from instruction/wall collection.
4. **Script, existing requests only:** append this session's standalone520-step cold
   selection and warm contrast, retained17ELF section/provenance work, mutation joins,
   aggregate-exit recovery and sampled-load evidence to their existing tool requests.
   No new standalone/footprint/mutation/lock command request is needed.

This commit changes only the self-review. Tests/QEMU/mutations: none, text only.
Documentation and whitespace checks are recorded in the worker's terminal report;
no source, phase/generated PLAN, benchmark or tooling implementation is changed.
