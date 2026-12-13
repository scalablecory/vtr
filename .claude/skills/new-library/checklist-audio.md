# Checklist: audio and DSP

For the audio libraries in `libraries/media` and anything that processes sampled
signals. Walk it before the review does.

- Define artifact budgets, and validate them over the supported parameter, rate, level
  and state/event domain, not at a few settings.
- Cover control updates, bypass and re-enable, structural transitions and reset, and
  the interactions between stages, as they apply.
- Distinguish intended response or control modulation, and source quantization, from
  added noise, aliasing, DC, ringing, discontinuities and peak growth.
- Calibrate the analyzers, and validate that the reference converges.
- Keep each worst case found as a regression test.
- A few stationary tones do not establish the quality of a general processing surface.
- Subjective voicing is separate from the objective numerical and artifact evidence.
