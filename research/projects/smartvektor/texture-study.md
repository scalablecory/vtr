# Texture for Contour: what the ZO2's may have been, and four trial effects

- **Observed:** 2026-12-26, vtr at 8da89f22c. Web pages and patent records as read that
  day.
- **Sources:** the measured unit's [review](https://int64.org/2012/01/27/the-digizoid-zo/)
  (text and plots); a second review's measurements, Sound & Vision's [ZO2
  page](https://www.soundandvision.com/node/111387), **of which only a search index's
  extract was read**, since the site refuses automated readers; the maker's figures in
  [New Atlas](https://newatlas.com/digizoid-zo2-personal-subwoofer-review/22320/) and [The
  Gadgeteer](https://the-gadgeteer.com/2012/09/21/digizoid-zo2-personal-subwoofer-review);
  the [two patents](../digizoid-smartvektor.md) and the [hardware
  study](../smartvektor-hardware.md); patent claims on Google Patents, linked below.
- **Reproduced:** no hardware. The trial effects are [texture.py](texture.py), measured by
  [texture_measure.py](texture_measure.py) and rendered by
  [texture_render.py](texture_render.py), with numpy 1.26.4 and scipy 1.11.4 on x86-64
  Linux.

The owner (2026-12-26): "how to make an even cooller bass boost? the analog ZO2 had a
certain noise to it that added texture to things and it'd be interesting to try to add
that in as another knob." "Noise" is a word for something heard. What it was has not been
established, here either. Sections 1 to 7 were written before anybody had listened, and
section 8 after the owner had heard the first round. So nothing in the first seven
says that one of them sounds good.

## 1. The evidence on noise and distortion

### Measured

| What | Value | By whom, how |
|---|---|---|
| Frequency response, six steps | up to 14.8 dB at 22 Hz | the 2012 review, RMAA, 75 ohm |
| Hiss | "around 3x" a Xonar D2's and "2x" a Cowon D2's, "independent of volume, gain mode, and contour level", heard with 16 ohm, 110 dB earphones | the 2012 review; how the 3x was found is not said |
| No audible noise | with headphones of 96, 98 and 100 dB | the same |
| Noise | 82.3 dB below 1 mW, A-weighted | Sound & Vision, a ZO2 of unknown revision |
| Distortion | 0.099 % at 1 kHz, 1 mW, least boost | the same |
| Largest boost, output impedance | 11.3 dB at 33 Hz, 3 ohms | the same |

The maker claims 0.004 % distortion at 1 kHz, 0.010 % intermodulation of 250 Hz with 8 kHz
and 87 dB of dynamic range, at the highest contour in high gain. The one independent
distortion figure is 25 times the maker's, at another setting.

**The 2012 review has no figure for distortion, intermodulation or dynamic range**: it
publishes four response plots, although RMAA can measure the others.

### Inferred

- **The hiss alone does not explain the texture.** 82.3 dB below 1 mW would be about 14,
  16, 18 and 28 dB(A) for headphones that give 96, 98, 100 and 110 dB at 1 mW (we take the
  review's sensitivities to be per milliwatt). Only the last would be heard in a quiet
  room, and that is what the review found. Yet it reports "a lot of texture and warmth"
  with the 96 dB headphones, on which there was "no noise to speak of". On the earphones
  that hiss it calls the hiss unacceptable, and recommends a resistor that quiets it.
- **Deep notes drove it hard.** Its input takes 250 mV in high gain and 1 V in low gain,
  the review found it "fairly easy to overload" with an ordinary 2 V output, and it raises
  28 Hz by 11.9 dB at orange. If the limit is at the output, which is not known, a 28 Hz
  note runs out at a quarter of the input that a 1 kHz note does: near 63 mV in high gain.
  Overdriven so, bass gets overtones and what sounds with it is modulated.
- **A small capacitor distorts bass first.** The patent's circuit makes its curve with
  capacitors in the signal's path. If they are ceramics of the X7R kind, common in a
  device so small, their value moves with the voltage across them, and that is largest
  near a high-pass corner. TI measured such distortion begin near 400 Hz and peak at 13
  Hz, the corner of its circuit ([SLYT796](https://www.ti.com/lit/SLYT796)). Which
  capacitors the ZO2 has is unknown.
- **The curve itself may be all of it.** It raises 100 Hz by 8.4 dB and 200 Hz by 4.5 dB
  at orange, which brings forward the overtones and the roughness that a recorded bass
  already has. The review says it "seems to pull out detail that normally remains hidden".
  Contour has this already.
- **It worked less through a large subwoofer:** "Unlike headphones, I didn't notice much
  more texture". This fits any of the three.

### Unknown

Distortion of any kind below 1 kHz or with the bass turned up; where and how the unit
limits; whether its noise changes with the signal; its amplifier chips and capacitors;
which source, level and headphones the owner's memory comes from. No published figure
speaks for or against a texture made by overload: the only frequencies that were measured
are 1 kHz, and the maker's 250 Hz with 8 kHz.

The owner found the later ZO3 "sterile". A cleaner amplifier with more room would fit the
overload idea. That is a coincidence of two remarks, not evidence of a cause.

### What would settle it on the owner's unit

For the loopback kit of phase 13d section 5, at steps 1, 16 and 32, in both gain modes,
with 75 ohm and with the owner's headphones as the load. The sound card alone comes first.

1. **30, 60 and 1000 Hz, from -50 dB to beyond the overload in steps of 3 dB:** harmonics
   and level. It decides between a clean curve, a slow bend (capacitors) and a wall
   (overload).
2. **50 Hz with 3 kHz:** the lines beside 3 kHz. Does the bass modulate the voices?
3. **Silence, then 50 Hz with its harmonics taken out of the recording:** is there more
   noise while bass plays? It decides whether any noise "moves".
4. **A passage of music at the owner's usual level**, minus the same passage through the
   unit's own measured linear response. What is left is the texture, as a file to hear.

The fourth is the most direct one and would replace this section's guesses.

## 2. Contour as it is, for a listener

What they get: the ZO2's curve, exactly; one knob that goes deeper as it goes up; voices
as loud as before; no hiss, no distortion; 0.07 % of a core.

Where it falls short of "cooler", the largest first:

1. **It is an equalizer.** It does the same to a whisper and to a blow, and adds nothing
   that was not in the recording. Whatever the unit had beyond its curve is not here.
2. **Its deepest gain is where many headphones and most speakers play little.** Orange has
   its top at 28 Hz. There is nothing for whoever cannot hear that.
3. **It lengthens everything alike.** A drum's end is raised as much as its beginning, so
   dense music gets muddy, which the review noticed of the unit, too.
4. **It costs 12 dB of volume at orange**, all of it for the few loudest moments.
5. Its treble hill is our own and says nothing about texture.

## 3. Ideas

Patents were read as claims on Google Patents, with its own status line. This is
fact-finding, no legal advice: other countries, applications not yet granted and patents
that a few searches missed were not checked.

### Texture

| | Idea | What is heard, and why | Danger | In print; patents in force |
|---|---|---|---|---|
| T1 | **Grain:** noise let through by each swing of the bass | a breath or rasp that belongs to the note, gone when it is gone; it is said that noise in time with a tone fuses with it while a steady one stands apart (Hermes 1991, breathy vowels; a lead, since only a search engine's summary was seen) | fizz on a high bass; a hiss if it is too bright | a vocoder's and speech synthesis's old means. US10805741 (to 2037) *replaces* a band by noise with an offset for hearing loss; ours replaces nothing and has no offset |
| T2 | **Warm:** a bent curve on the bass alone, even and odd | body and growl; the ear gets overtones to hold a deep note by | mud at 100 to 300 Hz; notes that sound together make tones of their own | the oldest one, expired: US5930373, US6285767, US8625813. In force: US9712916 (DTS, to 2032: one side clipped by a gain above the headroom), US12254863 (Dirac, to 2042: signs of the wave, filtered and multiplied in), US11102577 (Waves, to 2038: levels matched between channels) |
| T3 | **Pushed:** all of the music through one soft limit | a small amplifier at its end: deep notes shake what sounds with them. Of the three it is nearest to the overload that section 1 infers | mud, harshness, tired ears; voices dip with each beat | ordinary saturation; no patent searched for the plain curve |
| T4 | Rough: the bass's own level shaken by slow noise | like tape's noise beside a tone; the change stays within the bass | flutter, or a sound that seems broken | known of tape; no patent found in one search |
| T5 | A bent capacitor in Contour's own circuit | the third harmonic, mostly under 100 Hz | probably too little to hear | TI, above. Wait for measurement 1 |
| T6 | A constant floor of hiss | hiss | it is what the review disliked | nothing to recommend |

### Bass

| | Idea | What is heard, and why | Danger | In print; patents in force |
|---|---|---|---|---|
| B1 | **Punch:** louder where a note begins, softer where it dies | drums hit and get out of the way; answers shortfall 3 | peaks about 4 dB higher; pumping; a click if too fast | sold since the 1990s with two needles compared (SPL); its patents were not found. In force: US12363478 (Clarion, to 2043: the low band's range set by its transients with two slopes). Read it again before a library is built |
| B2 | Living curve: Contour's own knob moved by the bass's envelope | the hill slides down as a blow blooms; only Contour can do it | wobbling pitch balance; phase moves | nothing found, one search is not enough. Costs 0.5 µs for each new curve |
| B3 | Room saver: a soft limit on the bass alone | the same boost and more volume; answers shortfall 4 | dull drums; with T2 it is one curve | US5359665 is expired |
| B4 | Boost that follows the level, more when quiet | full bass at a low volume | pumping; needs the listener's real volume | US4739514 (Bose) is expired. US9319789 (to 2032) moves a hill of overtones with the level: keep away from it |
| B5 | Overtones for small speakers, the bass itself removed | a deep note on a phone | the wrong product for those who love 28 Hz | as T2; US10893362 (to 2035) shifts a band by the pitch |
| B6 | An octave below | weight that is not in the recording | the most mud and the most room of all; wrong notes in chords | dbx's divider is old; not checked |
| B7 | Shorter tails only | tighter, never louder: half of B1 | thin bass guitars | as B1 |
| B8 | Deep bass the same in both ears | steadier on speakers, less wide | on headphones a loss | ordinary in mastering |
| B9 | All pitches of a blow at one time (phase) | perhaps a sharper onset; the circuit spreads them by 1 to 3 ms | an early echo; likely inaudible | not searched |

**Chosen for trial:** T1, T2, T3 and B1, and one of T1, T2 and B1 together. T1 is the
owner's request taken by its word, T3 the guess from the evidence, T2 lies between them:
overtones as from overload, voices left alone. B2 is the next one worth a trial.

## 4. The trial effects, measured

All stand behind Contour orange. `play(name, sound, rate, knob)` with the knob at 0
returns Contour's samples bit for bit. Our Contour equals the library's own render of both
songs to 8.8e-6 rms, which is its rounding to 16 bits.

0 dB here is a sine that touches full scale at the effect's input. Orange takes the two
songs to 3.3 and 3.4 times that.

**Harmonics of a 50 Hz tone**, against the tone:

| | Tone at | 2nd | 3rd | 4th | 5th | the tone itself |
|---|---|---|---|---|---|---|
| Warm at 1 | -30 dB | -43 | -65 | -100 | -115 | +0.0 |
| | -10 dB | -25 | -31 | -46 | -45 | +0.1 |
| | +10 dB | -20 | -37 | -28 | -38 | +0.4 |
| Pushed at 1 | -30 dB | -52 | -81 | -127 | -162 | -0.0 |
| | -10 dB | -33 | -42 | -68 | -82 | -0.2 |
| | +10 dB | -28 | -13 | -32 | -21 | -8.1 |

Warm at 0.5 is 6 dB lower throughout. So both are clean on quiet music and grow with the
level, as an amplifier does. The other side of that: a recording that is quiet as a
whole gets little of either.

**The voices**, as 3 kHz at -12 dB with 50 Hz at +10 dB: Warm at 1 leaves the lines beside
3 kHz 73 dB below it, Punch 70 dB. Pushed at 1 has them as loud as the 3 kHz that is left
(+1 dB), and takes 13.6 dB from it. That is its character, and its danger.

**What folds back** at 48 kHz, for the worst of three inputs with the knob at 1:

| | curve at the sound's own rate | at 8 times the rate |
|---|---|---|
| Warm | -163 dB | -240 dB |
| Grain | -155 dB | -191 dB |
| Pushed | **-25 dB** | -233 dB |

Against the same curves at 64 times the rate; -240 is where the numbers end. Warm needs no
higher rate, even at 10 kHz (-126 dB), since the bass is far below the edge. Pushed cannot
do without.

**Noise.** Grain at 1 lies 24.4 dB below the bass that lets it through, at every level
from -60 to +10 dB. Silence stays silent in all four, and 1 kHz at full scale without bass
brings noise of -77 dB.

**Punch** at 1 raises the beginning of a 55 Hz burst by 4 dB, and what took 320 ms to fall
by 20 dB takes 200. A steady tone keeps its level, with a ripple of -36 dB at 30 Hz: a
small distortion of deep steady notes that a library version should have less of.

**On the two songs**, what is added against Contour's own level in each band, in the files
of the listening page, in dB; and the highest peak against Contour's:

| | 80 to 140 Hz | 140 to 300 | 300 to 600 | 900 to 1100 | 1.2 to 5 kHz | peak |
|---|---|---|---|---|---|---|
| *Represent the Game* | | | | | | |
| Grain 0.5 / 1 | -35 / -30 | -21 / -16 | -12 / -7 | -11 / -6 | -16 / -11 | -0.1 / -0.3 |
| Warm 0.5 / 1 | -17 / -11 | -11 / -5 | -12 / -6 | -25 / -19 | -39 / -33 | +0.1 / +0.4 |
| Pushed 0.5 / 1 | -10 / -8 | -7 / -3 | -8 / -3 | -8 / -5 | -10 / -6 | -3.1 / -4.7 |
| *Coven Of Witches* | | | | | | |
| Grain 0.5 / 1 | -33 / -27 | -24 / -19 | -14 / -8 | -15 / -9 | -15 / -9 | +0.1 / +0.4 |
| Warm 0.5 / 1 | -12 / -6 | -14 / -8 | -14 / -8 | -29 / -23 | -38 / -32 | +0.3 / +1.0 |
| Pushed 0.5 / 1 | -17 / -15 | -9 / -6 | -11 / -5 | -12 / -7 | -13 / -8 | -3.5 / -5.6 |

For Pushed only what no equalizer could do is counted: its plain loss of level is taken
out. Punch adds 3.6 dB at 45 to 80 Hz on the second song and 2.0 on the first. Its peaks
are 3.6 and 4.4 dB higher; those of Together 3.4 and 5.1. Pushed is the only one that
needs less room than Contour does.

**How they are matched.** Each file has Contour's level from 900 to 1100 Hz, within 0.001
dB. Grain adds noise there, so its whole mix, the bass included, is 0.1 to 1.3 dB lower
for it. Pushed is 1.4 to 3.4 dB higher. One gain for all versions of a song keeps every
peak 1 dB below full scale, counted between the samples too.

## 5. The listening page

It lies outside the repository, with its sound files; `texture_render.py` makes the files
again. Two songs, a minute each; six choices at a time; the knob at 0.5, at 1, or only
what is added; a blind round that hides the names. It was run in a headless browser with a
stand-in for the sound output: the six run in step, the place in the music is kept, the
blind round names what was marked.

## 6. What a library would look like, if the owner likes one

Nothing here is to be built before that. The primitives would be shippable components of
their own; Contour would only choose them.

| Part | What it is | For |
|---|---|---|
| a new signal-shape | bent curves without memory: soft limit, rounded size, their even and odd halves, exact near zero; optionally at a multiple of the rate, by a cascade of half-band filters | Warm, Pushed, room saver |
| a new signal-noise | a seeded noise source with the same samples in blocks of any size, and its color | Grain; dither, tests |
| a transient follower in `signal-envelope` | two needles and their distance in decibels, with a detector that does not ripple on deep notes | Punch |
| effects in `audio` | `warm`, `grain`, `pushed` and `punch` for a chain, so that they work without Contour | any program |

- **The knob:** `texture`, 0 to 1, beside `bass` and `treble`; `punch` as a second. One
  name is enough if one mechanism wins, and what it does is then said in the guide.
- **Pay for use:** a chain without the effect gains nothing. `contour::enhancer` keeps its
  656 bytes; texture is an effect of its own behind it.
- **Buffers and format:** all state is in the running effect or given by the caller;
  float32 in and out, sums in `double`, 10 to 192 kHz, blocks of any size with the same
  result.
- **Delay:** none for Warm, Grain and Punch. Pushed has that of its rate change.
- **Cost**, estimated from Contour's 0.73 µs for 1 ms of stereo at 48 kHz, so 0.24 µs for
  a section. These are counts of sections, no measurements:

| | made of | estimate | of Contour's time |
|---|---|---|---|
| Warm | 5 sections, one root a sample | 1.5 µs | 2 times |
| Grain | 6 sections, one random number a sample | 2 µs | 3 times |
| Punch | 1 section, 2 needles, a logarithm and a power | 1.5 to 3 µs | 2 to 4 times |
| Pushed | 8 times the rate and back; with today's `signal-resample` | about 85 µs | over 100 times |

  Pushed therefore needs the half-band cascade first, or the averaged curves (antiderivative
  antialiasing) that [beyond-patents.md](beyond-patents.md) names.

## 7. What it means for vtr

- Phase 13d section 5 has the open items for after the listening.
- The loopback kit of that section gets the four measurements of section 1. If the unit's
  own texture can be recorded, it is a better guide than any of these guesses.
- The second round (section 8) is what the owner hears next.
- Decision 0260 item 9 stands: Contour is no emulation, and a texture knob would not make
  it one.

## 8. The second round

The owner on the first round (2026-12-26): "i liked the 'warm' option a little. grain was
interesting but too much". They said nothing of pushed, punch or together, nor at which
knob they listened.

**Why grain may have been too much.** The measurements show three things that stand out.
Which of them the owner meant is not known.

- *Its level.* At full it was louder than the music itself in 42 to 44 % of all moments of
  23 ms on *Represent the Game*, in each octave from 300 Hz to 4.8 kHz. On *Coven Of
  Witches* it was 14 to 31 %.
- *Its bright end.* On *Coven Of Witches* the share grows with the pitch and is largest
  from 2.4 to 4.8 kHz, where the bass itself has nothing.
- *Its beating.* On a steady 50 Hz its power moves by 1.65 times its mean between 15 and
  200 Hz, that is with each swing, and by 0.24 more slowly.

**The five effects** (`SECOND` in [texture.py](texture.py)):

| | What it is | Against the first round |
|---|---|---|
| Warm with breath | the first warm, and dark noise (150 to 1000 Hz) as large as its overtones let it be | half of its knob is the first warm at full |
| Round | the even half of the curve alone, kept under 350 Hz | the octave of 50 Hz at 0 dB is 11 dB stronger than in warm |
| Edge | the odd half alone, from 150 Hz and stronger up to 800 | its 3rd and 5th are 7 dB stronger than in warm, and there is no octave |
| Breath | noise from 120 to 500 Hz that follows the bass's envelope | 33 dB below the bass, not 24; its power moves by 0.70, not 1.65 |
| Fine grain | the first grain, 9 dB less | the level alone is changed, so that it tells level from kind |

So Fine grain changes only the first of the three suspects, and Breath all three.

**Measured**, with the knob at 1:

- Overtones of 50 Hz at 0 dB. Round: 2nd -10 dB, 4th -27, 6th -40, no odd ones (below
  -180). Edge: 3rd -23, 5th -27, no even ones (below -140). Neither changes the tone.
- The lines beside 3 kHz, with 50 Hz at +10 dB, are 59 dB or more below it in all but Fine
  grain, whose own noise is there (-54).
- What folds back is -150 dB or less for the curves at the sound's own rate, so none of
  the five needs a higher one.
- Silence stays silent, and at 0 the bits are Contour's.

What is added against Contour's own level in each band, in dB; in how many moments it is
louder than the music from 300 to 600 Hz and from 2.4 to 4.8 kHz; and the highest peak:

| | 80 to 140 Hz | 140 to 300 | 300 to 600 | 900 to 1100 | louder than the music | peak |
|---|---|---|---|---|---|---|
| *Represent the Game* | | | | | | |
| Warm with breath | -5 | +1 | 0 | -11 | 54 %, 11 % | +1.2 |
| Round | -3 | 0 | -9 | -43 | 31 %, 0 | +2.5 |
| Edge | -17 | -4 | -1 | -11 | 54 %, 0 | +0.5 |
| Breath | -35 | -21 | -13 | -18 | 24 %, 5 % | -0.1 |
| Fine grain | -38 | -23 | -14 | -14 | 19 %, 31 % | -0.1 |
| *Coven Of Witches* | | | | | | |
| Warm with breath | 0 | -2 | -1 | -15 | 33 %, 7 % | +2.3 |
| Round | +4 | -3 | -11 | -48 | 12 %, 0 | +2.2 |
| Edge | -17 | -5 | -2 | -16 | 33 %, 0 | +0.5 |
| Breath | -32 | -24 | -14 | -21 | 7 %, 6 % | +0.1 |
| Fine grain | -36 | -27 | -16 | -17 | 5 %, 15 % | 0.0 |

Round's danger is mud: at full it raises 80 to 300 Hz by 1 to 4 dB in the mix.

**The page mixes live.** All five add a part that is in proportion to the knob (a knob of
0.3 and 0.3 of the part at 1 are 2e-18 apart), so [texture_render2.py](texture_render2.py)
writes Contour and that part alone, and the page adds them with a continuous knob for
each. The level around 1 kHz is kept by a formula from two numbers for each effect and
song; at 1 it is exact to 0.0001 dB. A first round's pushed or punch could not be mixed
so.

**For a library** this changes little of section 6: Round and Edge are the two halves that
signal-shape would have anyway, and cost no more than Warm. The patents are those of Warm.
