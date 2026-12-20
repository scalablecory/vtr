# Parser experiments: same-worker self-review

## Header

Date: 2026-12-20. Task: remaining phase11b/M5 parser experiments: current split
maxima and matched costs, seam pointer lookahead, HTTP/2 header and QUIC integer
kernels. Branch: codex/m5-parser, owned warm tree /tmp/vtr-m5-tls-record.

Reviewed off-main revision: c914740a29ba8f1cf3036ac17ec9f8cf826cada5. The lead read
the final report, inventory and documentation/phase diff, then explicitly handed
off this review. Checked main7f9d3678 was already up to date in the prototype;
there were no merge conflicts or lead fixes. No implementation was adopted on main.
This review is a separate, single-file commit for cherry-picking; it is not the
fresh independent code review or an M5 completion declaration.

## Process

I would establish the exact fixture, comparator duties and prepared-start lint base
before the first costly command. The final design needed an inclusive cut selector,
an independently checked shared fixture and endpoint-aware comparators, so those
contracts should have been concrete before I built the protocol units.

The bounded unit sequence otherwise worked: implement one protocol kernel, compile
on both compilers, prove its boundaries, then move to the next. Keeping kernels in
their owning components preserved dependency direction. I retained the corrected
baseline before the two-line seam candidate, performed selected/unselected static
comparisons before broader tests, and obtained explicit GO only after committed
intent, hashes and a zero-operation inventory. No experiment was replaced by a
rejection argument, and no held task was used to stop ordinary correctness work.

## Inefficiency

My first default-base lint included inherited prototype changes: 156 translation
units took267.8s. Later commands used --base afa669c4; the first scoped HTTP2 lint
was25TUs/25.0s. This was avoidable scope, not a reason to skip the final complete
gates. The final parse lint was84TUs/112.8s because the actual unit included a
shared benchmark header; that broader selection had an identified input change.

HTTP2 and QUIC cold standalone builds took320.6s and335.5s, plus33.8s/55.1s tests.
Dependency test targets, including uring tests, were actually being built; these
were not stalled jobs. This is additional evidence for the existing standalone
consumer-scope request, not a new request or permission to omit standalone checks.

I made two accidental overlapping launches: KVM/A64 image/probe builds, then
Clang/ASan affected tests. In each case I put the next launch after a wait without
checking that the returned handle was terminal. Both were missed existing
sequencing rules. No source was edited during either overlap, and no measurement
ran then. Neither job was canceled or restarted. Later launches ended the turn on
a yielded handle and resumed only after exact-PID terminal confirmation.

The measurement estimate was about20minutes; the lead granted30. Actual loop time
was1481.531906852s,24m41.5s. The bounded process count was a better planning fact
than my initial duration estimate. Preserving the live job avoided costly replay.

## Rework

- The first HTTP2 idempotence test called run_segments at an exhausted buffer list.
  The wrapper correctly returned need_more without invoking the completed kernel.
  I corrected the test to call the kernel directly; this was an oracle mistake.
- The first differential helper calculated zero consumption for a completed header
  positioned at the list end. I fixed logical-offset accounting, preserving the
  failing log rather than describing it as a decoder failure.
- Because the HTTP2 kernel delegates decoding to read_frame_header, deriving every
  expected field from that same decoder only proved segmentation equivalence.
  Lead review added literal expectations to the same vectors. Later review also
  caught missing pointer/output postcondition checks around completed direct calls
  in both protocols. No extra scenarios were needed to strengthen those oracles.
- The new head comparator fed a complete prefix again at cut458, while the kernel
  stopped immediately. I corrected the new comparators before measurement. The
  old historical benchmark retained its explicitly separate duties.
- The moving-cut sentinel459 was initially printed as a selected cut, and the old
  case label said480bytes. The shared fixture/static assertion and compiled output
  established458bytes/459cuts; moving mode now says moving. Superseded binaries
  were retained separately rather than overwritten or measured.
- Fixed --iterations ignored --repeat but the shared harness printed a median
  label. I made the authorized small label correction, preserving normal behavior
  and the existing two-argument text-grid caller. Two killed mutations prove the
  label distinction; the fixture inspection used zero iterations or no selection.

The lead made no implementation fixes after the final handoff. Its earlier review
corrections above were incorporated and verified by this worker.

## The work product

The opt-in protocol headers, independent literal/decoder checks, exact-size QUIC
split allocations and pointer-width compile probes are a reasonable bounded shape.
Neither kernel allocates, borrows across suspension or changes transport protection.
They retain complete-codec meanings, including nonminimal QUIC widths and masking
the HTTP2 reserved bit, instead of inventing stricter comparison semantics.

The seam candidate is not an HTTP optimization success. Mean instructions rise
6031.432710→6031.596410; cut440 regresses6165.440→6171.435. Several cuts regress
about6instructions although median pointwise delta is−0.003. Comparing only maxima
6171.451at205/6171.435at440 would have hidden this localized regression. Protocol
kernel means improve, but remain far above matched existing codecs. Selected code
also grows. I would retain the evidence and leave source disposition to the lead,
not keep modifying the candidate until a favorable benchmark appeared.

The report separates object caps, selected prologues, complete physical sections
and actual unselected programs. Native HTTP selects the pointer parser but contains
no seam instantiations; calling it a selected seam program would have been wrong.
Linker padding absorption is not zero selected code cost. Link probes are builds,
not boots; unchanged prologues are not universal peak-stack or allocation proof.
No additional implementation work is justified before the independent review and
source verdict.

## Scripts and tools

The scratch driver retained1850rows and9258distinct terminal process records:
9250benchmark processes and8annotations; inventory zeros were separate. Assertions
checked actual458/459/fixed/requested-cut metadata, exact comparator and iteration
count for both callgrind0/N and wall processes. The final audit checked all four
exact0..458sets and all38artifact hashes. The imported insn.py hash was separately
pinned when the lead identified that additional input. The reducer recomputed
means, independent maxima/ties and pointwise costs from raw data without reruns.

Recommendations below extend existing tools rather than create another framework:

- Existing retained footprint work should absorb the repeated small-consumer and
  nine-program full-section comparisons: inputs are two saved ELFs plus compiler/
  source manifests; output is compact allocated-size/content deltas and a retained
  all-section JSON. This duplicates the requests already identified in the adjacent
  and counted-parts self-reviews; the new evidence is the padding and unwind costs.
- Existing retained insn/collect work could accept a bounded parameter list and
  expected stdout metadata, retaining raw0/N profiles, repeated process samples,
  source/module hashes and pointwise summaries. It would replace the scratch driver
  and manual data-reduction commands. Retention/load/statistic portions duplicate
  those earlier requests; the concrete addition is459-cut identity validation.
- Existing durable gate/mutation provenance should retain owner/handle/PID, start/
  end/exit/elapsed and full spec/oracle identities. The mutation tool did not emit
  total batch elapsed; log capture duration is not a substitute. Existing requests
  already cover this, as well as unique-entry versus repeated-proof joins. Final
  batch25/25 and separate label2/2 are entry results, not27new unique faults.

The actual wait result was sufficient to distinguish running from terminal. My
failure to inspect it does not justify another tool interface or standing rule.

## Instructions

The worker procedure already says, “A foreground command the harness moves to the
background is the same: end the turn and act on the notice.” I failed to apply it
twice. The later one-launch-per-call continuation enforced that existing rule;
it was not a security deferral or a new standing policy.

The measure skill already says, “For a gap against a hand-written baseline, first
give the baseline the same duties”. My endpoint correction was a missed application
of that instruction. The brief's warning that a mean is not a worst offset was also
correct; paired per-cut comparisons were needed in addition to both maxima.

The instruction “a minute at most” for release/lint preflight was optimistic here:
the initial inherited lint alone took267.8s. The useful correction is explicit
prepared-start scope and realistic retained timing, not weakening gates. The brief
supplied the start revision, and --base was available; I should have connected them
before the first gate. Existing failed-file Python-preflight guidance was already
present and did not need another copy or amendment in this unit.

Admission load0.83, sampled range0.826660–1.782715 and release1.134766 describe
different moments. Three independent process samples per cut did not establish
continuous quiet or a confident wall speedup. Existing measurement guidance already
covers that limitation. The explicit off-main review handoff correctly separated
this retrospective from code adoption and should remain intact.

## Recommendations

1. [prompt] Put the prepared lint base beside the warm-tree revision before the first
   gate. This is a task-recipe clarification, not another general scope rule.
2. [agent] Apply the existing yielded-job rule literally: inspect terminal exit in
   a separate step before another launch. No new standing policy is proposed.
3. [skill] Refine the existing matched-comparator recipe with endpoint completion,
   compiled fixture labels and requested-parameter assertions. Equal duties, load
   scope and exact statistics are existing requirements, not new general rules.
4. [script] Append this session's cold standalone timings, padding/unwind deltas,
   retained hashes/process exits and mutation reproof observations to the existing
   standalone/footprint/gate/mutation/measurement requests. Do not create duplicates.
5. [code] Keep the negative HTTP and expensive protocol results visible pending the
   independent review/source verdict; do not claim adoption from completed evidence.

This commit changes only this self-review. Tests, experiments, gates and reruns:
none, text only, as the explicit handoff requires. No phase/source/configuration
changes, source adoption, pushes or cleanup were performed.
