# GIF HTTP startup investigation self-review

Date: 2026-12-18. Task: phase 12g's animated capture delay before HTTP.
Branch: `codex/m5-gif-http-start`. Lead merge: `ee414144`, no conflicts or
implementation corrections. Lead post-merge deps passed in 190 s. Clang's outer
tests passed 1131 selected tests (1129 passed, two disabled); other stages remained
ongoing and the separate GCC no-fetch footprint failure still needed repair. No
outer pass, push or milestone closure is claimed here.

## Process

The owner's roughly 50-second observation identified a real regression, but was
not an exact measurement of the committed animation. Decoding its font pixels
located first HTTP at 18.78 seconds of encoded playback, against 3.48 seconds in
the previous capture. The regressed GIF lasted 24.75 seconds in total. Browser
playback was not measured, so these figures do not reinterpret the owner's
observed display behavior as a browser measurement.

The same frame showed ensemble acquisition at 15:39:02.505, refinement at
15:40:06.562 and first HTTP at 15:40:06.683. The capture driver explicitly waited
for refinement before driving traffic. That was scheduling in the screenshot
tool; no server-readiness defect was demonstrated.

A fixture test reproduced the ordering before another QEMU boot. The tool now
drives HTTP after its existing basic readiness and first clock adjustment, then
waits for genuine refinement. Simply moving the wait would have put background
convergence into the traffic's 2x playback interval and extended the tail. The
lead selected explicit phases: driven HTTP at the existing 2x rate, boot and later
convergence at the existing 4x rate. A boundary test covers the return to the
background rate. The actual scheduling fix is evidenced independently by raw
request and response timestamps, rather than by playback acceleration.

## Inefficiency

The full screenshot suite took about 29 seconds. Broad dependency checks took
138 seconds during development and 158 seconds on the final stable source. The
first broad check began before the final timestamp and caption refinements, so it
was not counted as final validation. Running it before those small edits settled
bought little; waiting for a stable source and the completed capture was better.

The capture needed a quiet window while the lead's outer tier ran. It used one
boot with bounded live requests and no retry. Image encoding and PNG optimization
continued after network capture finished. Sending completion only when the lock
actually released was necessary: the lead could then resume builds while encoded
timeline analysis and documentation continued.

## Rework

The initial timing audit called an ensemble-ready field meaningful in fixture
mode, although fixture mode never waits for the live milestones. Lead review
caught that before capture; the field is now null outside live modes. Likewise,
the first-request timestamp moved from the drive loop's start to the actual
HTTP client call. Timing names need to match exactly what was observed.

Changing the frame-speed expression and boot result invalidated three existing
mutation entries. Their source text was updated and rerun: four relevant mutants
were killed, and the existing boot-only timestamp expected survivor remained.
The generated PLAN conflict on merging main was resolved through `plan.py
resolve`, preserving the separate no-fetch gap. A documentation check briefly
failed after the scratch file was deleted but before that deletion was staged;
staging the intended deletion fixed the tracked-file scan without a code change.

## The work product

The fixed GIF first shows HTTP at 3.55 seconds, lasts 23.43 seconds, and occupies
366,873 bytes. Its final pixels equal the final PNG. The first-HTTP frame, final
refinement frame and filled dashboard were inspected. The raw audit records
15.628150 seconds to first request, 15.630461 to response and 79.626610 to ensemble
readiness: HTTP precedes refinement by roughly 64 seconds. Each of four real peers
answered six requests, within the existing request budget.

The existing image was reused with its source explicitly identified as
`80f7b5f61a46`, and capture tools identified separately as `fa2cb58a`. No runtime
code changed and no new image build was required. The lock started at load 0.64;
load after encoding and optimization was 5.22. Both values are recorded truthfully.
The latter is not a quiet-machine latency measurement, and no such claim is made.

## Scripts and tools

The existing font source made exact frame-text identification possible without
OCR guesses. A scratch analysis decoded the old and new GIFs using the installed
Pillow reader and the in-tree glyph shapes. This was analysis only; no new
dependency or generic repository tool was introduced. The retained git revisions
and committed artifacts preserve the comparison inputs.

`capture-timing.json` makes raw boot-to-request and response timing visible on
future captures. It is captioned separately from GIF playback timing. The final
157-test screenshot suite, relevant mutation selection, Python and size lint,
documentation, plan and README-source checks all passed. The stand-in HTTP server
printed one connection-reset traceback during the passing suite; no failed test
or reproducible product defect was observed from it.

## Instructions

The brief's separation of owner-observed delay, encoded animation time and raw
service scheduling was useful. Its requirement to preserve genuine refinement
prevented solving the visible pause by removing the evidence the showcase needs.
The lead's explicit phase decision resolved the tail tradeoff before capture.
No new orchestration rule or generic tooling is justified by this task.

## Recommendations

- **prompt:** For capture timing changes, name each timestamp's observation site
  and which modes actually observe it before adding its audit field.
- **prompt:** Compare first-activity time and full animation duration together;
  moving a wait can restore early activity while creating a longer tail.
- **agent:** Stage an intentional tracked-file deletion before running document
  scanners that enumerate `git ls-files`; an unstaged deletion is still listed.
