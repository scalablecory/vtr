# audio tests

The evidence behind the Verification summary in `../README.md`.

## audio_effects_test

`tests/audio_effects_test.cpp`, 10 cases. Each filter on a sine, measured after it has
settled, against `response_db`, which `filter-design` tests against the analog formulas.
The compressor's curve on sines, with 0 dB for one that touches full scale; its times to
63 % of the way; its gain, which stands still under a steady bass. The first refused and
the last accepted value of each setting. The sentence of each refusal, whole.

## audio_chain_test

`tests/audio_chain_test.cpp`, 14 cases. One sound in blocks of 1, 8, 65 and 85, and 1000
frames, compared bit for bit, with settings that change at the same frames. NaN,
infinities and what grows beyond `float`, through 32 effects too. What the program's own
effect is given, and what it returns. `operator new` is replaced and fails the test if the
audio thread's calls reach it; each of them is `noexcept` by the compiler. A sound that
dies away ends in exact zeros.

## audio_change_test

`tests/audio_change_test.cpp`, 12 cases. A filter that was changed against one that had
been running all along, on 50 Hz, 30 Hz, 41 Hz and a constant offset, from four phases
each: the difference is under a thousandth of the sound's peak (-60 dB), and the case
fails if the worst is under -80 dB, so that the bound means something. The frame at which
a new filter is first heard; the 10 s at most, also for a filter that never settles;
wishes that wait or are taken back; the largest step between two samples during a change
against the sound's own.

## audio_chain_fuzz

`fuzz/audio_chain_fuzz.cpp`: a form, settings and samples of any bits, in any pieces,
against a second chain that gets the sound in one piece. Its first campaign found a filter
with a q of 1e-9, whose time to settle came out as minus infinity: the change was heard at
once. The input is the seed `widest_band_pass`.

## Mutations

`tests/mutations.json`, run with `tools/mutate.py --spec`.
