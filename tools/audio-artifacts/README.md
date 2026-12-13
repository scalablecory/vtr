# Offline audio artifact investigation

Development tools only; none of these dependencies enters the runtime libraries.
Install the pinned `requirements.txt` in a virtual environment. Run from the root:

```
tools/check.py test audio_artifact_calibration
OPENBLAS_NUM_THREADS=1 tools/probe.py tools/audio-artifacts/export.cpp build/artifacts/raw
cp build/probe/export build/artifacts/renderer
OPENBLAS_NUM_THREADS=1 python3 tools/audio-artifacts/run.py build/artifacts/raw build/artifacts/report --renderer build/artifacts/renderer --check
```

The native exporter retains exact float32 inputs/outputs, double intermediates,
first-node gain traces, complete case parameters and a separately tracked re-enable reference.
Files are exclusive-created; choose a new directory for every render. The analyzer
checks frame counts and calibration, ranks worst cases, writes JSON metrics,
plots, short WAVs and causal first-violation prefix specifications. The optional
native arguments `CASE_INDEX MAX_FRAMES` reproduce those prefixes. Prefixes retain
all required prehistory; they are not minimum-parameter counterexamples.

The coherent DFT analyzer reports resolved product families and collisions.
Folded-product energy is evidence of alias candidates, not a complete alias
separation: colliding bins, high-order products and control transients require
additional references. Stored-coefficient SciPy filtering checks recurrence and
rounding independently; it does not validate the coefficient design itself.
Reconstruction is a finite estimate with convergence checks, not a
certified upper bound or a BS.1770 conformance claim. WAV rates are integers;
fractional rates remain exact in JSON and rounded-rate WAVs are explicitly labelled.

Baseline and acceptance results live in the owning ad-hoc plan. Generated audio,
plots and raw exports stay under `build/`; no music or patent PDFs are checked in.

`matrix-v2.json` fingerprints all 732 primary IDs, configurations and exact input
samples, including six each of identity/linear/clipping calibrations. `--check`
rejects missing, extra, duplicated or changed cases; `--metrics-only` deliberately
validates only that measurement scope. Versioned budgets are read by the checker;
native meter/transition/window criteria are explicitly listed as separate C++ test
obligations, with a guard against silently changing their documented limits.
`--compare BASELINE_RAW` requires exact unchanged-law output identity, except the
re-enable cases whose intended behavior changed.

Schema 2 records every effective control. Archived schema 1 inputs require an
explicit preserved-renderer interpretation and complete raw-record hashes; the
checker cannot relabel or mix freeze/track archives. `matrix-v1.json` is historical.
Keep the native renderer executable with its raw files. Analysis records its hash
and source hashes; a source checkout alone cannot identify an archived binary.

Version 2 corrects an invalid settling qualifier: different half-window means
are ordinary multitone modulation. Primary records retain startup histories;
`render_settled.py` renders all 594 periodic cases with a 40-time-constant horizon
informed by actual poles and controller settings plus three prior full periods.
It uses at most two workers. New runs bind immutable renderer/request identity
and a content-hashed completion ledger under an exclusive directory lease that
surviving renderer children retain. Changed or missing completed files fail;
legacy or foreign directories are never adopted. An explicit
supplemental manifest and `--require-settled` qualify these windows using repeated
output closure and a separately bounded actual input-cycle mismatch. No v1 hard
or output-regression limits were relaxed.

Peak estimates search a Fourier-interpolated global grid, then independently
refine the selected candidate with direct long-double finite-record sinc sums.
The same measured interval is checked with wider actual neighboring context as
well as Fourier grid/padding convergence. Candidate agreement and context checks
are finite estimates, not independently certified global maxima or upper bounds.
Reconstruction runs on the retained worst-case subset and requested IDs;
sample-domain metrics run over the whole matrix. Do not report those different
scopes as a reconstruction guarantee for every input/window.
The older windowed-sinc helper remains a calibration cross-check, not the final
reference for arbitrary near-Nyquist records. Listening files preserve raw audio
and add explicitly labelled whole-excerpt RMS matches with common sample-peak
scaling; these are not perceptual loudness matches or automatically applied gain.

`alias_reference.cpp` holds the base-rate band response fixed, interpolates its
analytic coherent tones, and evaluates an independent long-double controller at
higher rates. `analyze_alias.py` verifies the factor-one floor before ideal
periodic Fourier downsampling; Richardson cancellation requires actual doubling
pairs, and extrapolated convergence is recorded separately from raw-rate/model
changes. Analytic-vs-quantized input mismatch belongs to the calibration floor.
`reduce_events.py` rerenders earliest failing prefixes with the preserved baseline
binary and verifies the one-frame-shorter nonfailure byte-for-byte against the
complete histories. `attack_measure.cpp` separately quantifies causal gain
recovery; no onset anticipation or performance conclusion is inferred.

The Fourier grid also reports a curvature-based deficit bound for its finite
interpolant. Equal adjacent grid estimates alone can miss a peak (retained case
330); that plateau cannot establish convergence. This bound does not bound the
unknown continuous signal outside the finite record/context model.

The checked-in `mutations.json` records 19 compile-valid runtime/analyzer faults
that the tests must catch. With other builds/analyses stopped, remove generated
Python bytecode caches and run `PYTHONDONTWRITEBYTECODE=1 tools/mutate.py --spec
tools/audio-artifacts/mutations.json`; then rerun the normal suites after source
restoration. Keeping bytecode disabled avoids stale same-length Python mutants.
