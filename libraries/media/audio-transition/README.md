# audio-transition

Status: experimental (0.1.0).

Names: target `vtr::audio-transition`, include `<vtr/audio_transition/...>`, namespace
`vtr::audio_transition`.

Changes from one prepared effect (a bank) to another while sound runs through, without a
jump: both run for a moment, the output fades from one to the other, and the old one is
released. It prepares no effect: the banks are `audio-process` cascades with double
output. [USAGE.md](USAGE.md) shows it in use.

- `switcher`: both effects and their memory in one object, for filters that the program
  gives it. `play(filters)` at any time; a wish that comes during a change waits, and the
  last one wins.
- `transition_to` with a warmup, in which the new bank runs unheard, and a linear fade of
  at least two frames that starts exactly at the old sound and ends exactly at the new.
- `cancel`, once a change, back to the old bank from the weight last heard.
- Banks keep their histories and pending controls; one with the same settings is answered
  with `unchanged` and not borrowed.
- `shape::equal_power`, chosen by the type, for two sounds that have nothing in common.
- Changes are timed in frames, not in calls, so the cuts between blocks do not matter.
- One frame in and one out are enough. A warmup delays the change, not the sound.

API: `vtr/audio_transition/switcher.hpp` (`switcher`, `playing`),
`vtr/audio_transition/processor.hpp` (`requirements`, `workspace_view`, `options`, `shape`,
`processor`, `admission`, `phase`, `error`, `bank_role`; the bank protocol is in its
comments).

Examples: `examples/change_first.cpp` (a recording, dark and bright by turns),
`examples/change_many.cpp` (four buttons, pressed at once), `examples/change_apart.cpp` (a
fade with equal power), `examples/change_mind.cpp` (a fade cancelled halfway), `examples/change_refused.cpp` (changes that cannot be made),
`examples/change_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `audio-transition_footprint`.

## Ownership, cancellation, allocation

A `switcher` holds all that it needs, 672 bytes for one filter in stereo on a 64-bit
machine, and is neither copied nor moved. `play` copies the filters.

A `processor`'s caller owns the banks and two frames of doubles. The active bank is borrowed until it
is replaced or `unbind`, a target from `accepted` until the fade or its cancellation has
ended; `active_bank` and `target_bank` say which. Meanwhile the caller may move a bank's
live controls, and nothing else: no processing, reset, rebind or move. Two banks may share
coefficients, not states or what their stages write. Nothing allocates or throws.

`cancel` releases the target at once while nothing of it was heard; otherwise the target
stays borrowed until the way back has ended. `reset` drops the target and clears the
active bank; `unbind` releases both and clears neither.

### Errors

Every failure is a value. A refused `bind`, `transition_to` or `cancel` changes nothing. A
failed `process` is sticky until `reset` or `unbind`; its fault names the bank and carries
that bank's own progress and cause. Frames are written whole or not at all.

## Limits and frames

- Both banks have the same number of channels. A fade is at least 2 frames; warmup plus
  fade fit a `size_t`.
- A custom stage in a bank must answer `ready` and `conflicts`, or each change is refused.
- The mix is made in doubles and converted to float32 once. No coroutine frames.

## Known hazards

- **A cold bank can be heard.** A filter that has not settled by the end of the warmup
  sounds different for a while. A `switcher` waits until it has, 480000 frames at most; a
  `processor` takes the number from the program (`signal-filter`'s `settling.hpp` has it).
- **Two sounds out of step cancel.** A linear fade does not keep the level when the banks
  shift the phase differently. With equal power two like sounds get 3 dB louder.
- **Nothing limits the output.** Values above full scale pass; only what float32 cannot
  hold is refused.

## Not supported

Scheduling a graph, banks with different delays, resampling,
concurrent mutation, automatic limiting, banks with other sample types, a queue of more than
one change.

## Verification

`audio_transition_test` covers commit ordering, preserved histories, warmup and bounded
cancellation, admission failures, count overflow, sticky publication failures, and window,
budget and backpressure invariance; `audio_transition_switcher_test` (seven cases) covers
wishes that wait, how long a filter runs unheard, both fades, and refusals. The
composition smoke runs on all four QEMU profiles. The mutation spec is
`tests/mutations.json`; `tests/README.md` has the per-test evidence, the gates and the
composition spec that holds the processor's mutations.

## Benchmarks

`audio_transition_bench`: 102.7 ns an idle frame (2026-12-16, i7-4810MQ, linux-clang,
under the measurement lock at a load of 0.99 to 1.14).
