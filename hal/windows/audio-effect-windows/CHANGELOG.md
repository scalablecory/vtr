# Changelog: audio-effect-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: an audio processing object for Windows 11 around any effect of
  `audio-effect`, `vtr_audio_effect` in CMake that makes its DLL, `settings` for a program
  that turns the knobs, `default_output()`, `outputs()` and `installed()` for the outputs
  of a computer, and `testing::engine`, which runs the DLL in a test (decision 0254).
- `installation` puts an effect onto an output and removes it (decision 0254 items 17 to
  19): a driver package signed on the computer itself, with a certificate that is trusted
  for some seconds; the volume set back; an entry under "Installed apps"; and "on" only
  when the effect has run in Windows' engine. Tried in a virtual machine only.
  `vtr_carries_effect` in CMake puts the DLL into the program that installs it.
  `settings::has_played()` says whether a sound went through the effect, and
  `settings_error::elsewhere` tells an output without it from a fault.
- A knob is stored at its `place`, behind the effect's `retired_knobs`: settings of knobs
  that an earlier version had are ignored.
- What is stored beyond a knob's stops counts as not stored, so the knob is where it was
  at first; before, it was put at the stop. `save` still puts a number at the nearest
  stop.
  Usage guide unchanged: it does not speak of values that somebody else stored.
- `settings::ask_room()`: an effect with `audio::with_room` answers how much room it leaves
  now, and `settings::needed()` is what the last hour of sound needed, which Windows keeps
  for the next sound (decision 0264 item 7). Known hazard: What a sound needed is lost if it
  never ends.
  Usage guide unchanged: its effect leaves no room by itself.
- Fixed, found in the virtual machine: `installation::remove` left what a listener had set
  in the registry, and the next installation took it up. Now it is forgotten.
- Fixed, found by the first run in a real Windows 11 (in a virtual machine): the effect asked
  a part of the sound card for its settings instead of the output, and so never saw a knob.
  `testing::engine` had the same mistake, and gives the devices as Windows does now.
- Known hazards (README): Little was seen in Windows' engine; The knobs need keys that the
  installation makes; The computer trusts a certificate for some seconds; An installation
  is for a model of sound card; An output that is unplugged may keep the settings; The
  program that installs may run from a folder that others can write to; All sound stops
  while the card begins anew; Windows may refuse to lock the memory; Off takes effect with
  the next sound at the latest, but a refused output stays refused; An effect without a
  limiter is limited by Windows; `Reset` keeps the tail; A change can come too early to be
  heard of; Without memory, a change is lost; Locked pages are not counted by Windows; A
  DLL that Windows unloads at once; The test's engine does not see everything.
