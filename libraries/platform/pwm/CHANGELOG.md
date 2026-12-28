# Changelog: pwm

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `vtr/pwm/inverted.hpp`: `pwm::attach_inverted(timer, index)`, a channel on a wire that a
  transistor turns round (decision 0274). How the wire is connected is said once, and
  every waveform is the one at the far end.
- The guide's board is a whole device: a fan that follows a thermometer, run on simulated
  parts, compiled for a Raspberry Pi 3, and a whole program for a Raspberry Pi Pico 2
  (`pico2_cooler`). It reads the thermometer with `ti`'s `thermometer`, and starts a
  watchdog in each round that set a speed.
- `vtr/pwm/say.hpp`: `pulse(period, width)` and `duty(hertz, part)` make a waveform, and
  `apply` refuses what is none (decision 0243).
- A new error, `timed_out`, from `io::within`. Breaking for a `switch` over all values.
- The guide's programs are written with these, and with `exec::run`.
- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API: a
  servo, a fan with its faults, and the fan on a Raspberry Pi 3 (compiled, not run). The
  README has the common sections.
- `update_slot::commit()`: from there to the boundary, or to `fail()`, an apply is past
  withdrawing; neither a cancel nor a newer apply changes what the driver loads. The
  contract allows it and has two new cases, `cancel_loaded` and `cancel_behind`;
  `sim::options::commits` makes the simulated controller do it.
- Fixed: a restore for a canceled apply that the boundary overtook was still loaded, so the
  old waveform came back after the apply had completed with the new one.
- `update_slot::due()`: whether `service()` has something to do that no boundary decides. A
  driver's `next_due()` is then now; without it a program that sleeps until `next_due()`
  sees the cancel of a waiting apply only at the boundary. The simulated controller had
  that fault for an apply already loaded.

## 0.1.0

- First version (phase 13f, decision 0088): waveforms changed at period boundaries,
  quantization to counter ticks, `apply` completing when in effect (superseded by a newer
  apply, cancel restoring the old waveform), the update slot drivers share, the concepts,
  a simulated controller with faults, and the contract suite.
- Known hazards: a canceled apply may have taken effect.
