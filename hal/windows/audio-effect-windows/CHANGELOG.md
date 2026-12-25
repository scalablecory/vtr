# Changelog: audio-effect-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: an audio processing object for Windows 11 around any effect of
  `audio-effect`, `vtr_audio_effect` in CMake that makes its DLL, `settings` for a program
  that turns the knobs, `default_output()`, `outputs()` and `installed()` for the outputs of a
  computer, and `testing::engine`, which runs the DLL in a test (decision 0254). Windows has
  not loaded one yet, and nothing installs one.
- Known hazards (README): Nobody has seen it in Windows' engine; Windows may refuse to lock
  the memory; Off takes effect with the next sound at the latest, but a refused output stays
  refused; An effect without a limiter can be too loud; `Reset` keeps the tail; A change can
  come too early to be heard of; Without memory, a change is lost; Locked pages are not
  counted by Windows; A DLL that Windows unloads at once; The test's engine does not see
  everything.
