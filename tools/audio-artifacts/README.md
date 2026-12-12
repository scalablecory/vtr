# Offline audio artifact investigation

Development tools only; none of these dependencies enters the runtime libraries.
Install the pinned `requirements.txt` in a virtual environment. Run from the root:

```
tools/check.py test audio_artifact_calibration
OPENBLAS_NUM_THREADS=1 tools/probe.py tools/audio-artifacts/export.cpp build/artifacts/raw
OPENBLAS_NUM_THREADS=1 python3 tools/audio-artifacts/run.py build/artifacts/raw build/artifacts/report
```

The native exporter retains exact float32 inputs/outputs, double intermediates,
gain traces, complete case parameters and a separately tracked re-enable reference.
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
Windowed-sinc reconstruction is a finite estimate with convergence checks, not a
certified upper bound or a BS.1770 conformance claim. WAV rates are integers;
fractional rates remain exact in JSON and rounded-rate WAVs are explicitly labelled.

Baseline and acceptance results live in the owning ad-hoc plan. Generated audio,
plots and raw exports stay under `build/`; no music or patent PDFs are checked in.
