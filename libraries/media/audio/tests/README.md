# audio tests

The evidence behind the Verification summary in `../README.md`.

## audio_effects_test

`tests/audio_effects_test.cpp`, 10 cases. Each filter on a sine, measured after it has
settled, against `response_db`, which `filter-design` tests against the analog formulas.
The compressor's curve on sines, with 0 dB for one that touches full scale; its times to
63 % of the way; its gain, which stands still under a steady bass. The first refused and
the last accepted value of each setting. The sentence of each refusal, whole.

## audio_chain_test

`tests/audio_chain_test.cpp`, 15 cases. One sound in blocks of 1, 8, 65 and 85, and 1000
frames, compared bit for bit, with settings that change at the same frames. NaN,
infinities and what grows beyond `float`, through 32 effects too. What the program's own
effect is given, and what it returns. `operator new` is replaced and fails the test if the
audio thread's calls reach it, the player's and the held band's too; each of them is
`noexcept` by the compiler. A sound that dies away ends in exact zeros.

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

## audio_band_test

`tests/audio_band_test.cpp`, 16 cases. The named settings give what those of
`audio-dynamics` give, and a short notice catches what a long one lets pass. A tone in the
band goes down as the threshold, the ratio and the most say, worked out from the settings;
the threshold is the compressor's. What is quiet passes bit for bit, and tones outside the
band stay. A changed band against one that always ran so, and a slow one, which goes on
from how far it is down. Sounds of 1e162, whose power no `double` can hold, and sounds
that die away to exact zeros. A setting that cannot be is refused by name.

## audio_duck_test

`tests/audio_duck_test.cpp`, 9 cases, most on a sound of ones, so that what comes out is
the gain. A loud voice turns it down by what was asked for to 1e-4 dB, one under the
threshold not at all, bit for bit. 63 % of the way in the attack, and up again in the
release. A voice in one channel, in all of them or upside down; one of NaN or without end;
pieces of any size; a changed setting without a step; and a voice of another length, which
panics.

## audio_player_test

`tests/audio_player_test.cpp`, 15 cases. At every place of a fade the squares of both
weights add up to one. A press at any place of a fade, with any sound, makes no larger
step between two samples than the sounds do. Four sounds at once, and a fifth that waits.
The seam of a loop, an empty sound, mono in stereo, and what does not fit.

## audio_player_rate_test

`tests/audio_player_rate_test.cpp`, 7 cases. A sound of another rate is heard with the
bits that `apply` with `to_rate` gives, at once and to its last frame. A loop of whole
waves is one tone; a loop of one sample at 96 times the rate; fades between sounds of two
rates; pieces of any size; and `same_rate`, which refuses others and has no memory for
them. That it has no code either is `audio_same_rate_footprint`, beside
`audio_any_rate_footprint`, which finds the table in the default player.

## audio_rate_test

`tests/audio_rate_test.cpp`, 13 cases. A tone from four rates to four others against the
tone at the new rate, to 1e-6. Which effect is told which rate. The same bits in blocks of
any two sizes, by `apply` and by hand, with a limiter on both sides; a click that stays
where it was; `needed` against a block that is one frame short; a sound that ends anywhere
in a block; no memory for the new samples, where the sound stays as it was.

## audio_limiter_test

`tests/audio_limiter_test.cpp`, 10 cases. Six sounds that are hard to hold (noise, clicks,
drums, bursts, a bass, a tone at a quarter of the rate), at five rates and two ceilings:
no sample above the ceiling, `true_peak` at most 0.01 dB (0.03 at 10,000), and the ceiling
used. What is below it passes bit for bit. A bass 7 dB too loud has no harmonic above -110
dB. The release, a new ceiling without a step, half of the strength, and the delay taken
out by `apply`.

## audio_refused

`tests/audio_refused.cpp`, compiled by sixteen tests: what a chain takes, and fifteen
programs that must not compile, each with a sentence that says why.

## audio_room_test

`tests/audio_room_test.cpp`, 21 cases, at 8000 samples a second, so that an hour of sound
is played in a moment. Tones far below a shelf, which need as much room as their size
says: where each way begins, how fast it makes room and where it stops, what a pause is
and what is too short for one, the hour that is forgotten, knobs turned there and back,
ways that change while it plays, and a way of the test's own. The room of a filter against
tones through it. That no way gets louder while something plays is checked on every
sample, with `fuzz/room_check.hpp` and an effect that is the same for each pitch; a case
shows that this check sees a level that comes up.

## audio_room_fuzz

`fuzz/audio_room_fuzz.cpp`: any ways, knobs, kept numbers, sounds and pauses, with the
same check, against a second chain that gets the sound in other pieces. Its seeds found
that `gives_way` took more than the full room when both of its halves met the end at once.

## audio_rate_fuzz

`fuzz/audio_rate_fuzz.cpp`: any two rates and samples through a chain with a limiter on
both sides of the change where the rate allows it, by `apply` and in pieces, with room for
a million samples.

## audio_loudness_test

`tests/audio_loudness_test.cpp`, 4 cases: a sound turned by the difference to -16 LUFS is
measured at -16, each reason for having no loudness, named channels, and the highest peak.
The meters themselves are held to the standard's numbers by `audio-meter`'s tests.

## audio_player_fuzz

`fuzz/audio_player_fuzz.cpp`: sounds of any bits and lengths and presses in any order,
against a second player that fills other blocks.

## Mutations

`tests/mutations.json`, run with `tools/mutate.py --spec`.
