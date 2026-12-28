# A kit that measures a real sound device: the design

For phase 13d section 5, "Measure the owner's own ZOs". The prototype is
`research/projects/smartvektor/measuring_kit/`; `run.py FOLDER` there builds it and tries
it on simulated devices. Nothing was played, recorded or measured: every number below is
from a simulation. No choice here is the owner's; all are Claude's.

## 1. The evening

**Before:** charge the ZOs and unplug their USB. Windows: Sound settings, the line out
**and** the line in, Audio enhancements Off (Contour's own effect too), Format 2 channels,
48000 Hz. Sound Recorder: Settings, format WAV.

**Every recording:** start Sound Recorder, play `test.wav` in Media Player, stop the
recorder when it is silent. Save it into the kit's folder. The finished program watches
that folder, answers in seconds, and says what to plug or turn next. Then nobody has to
know a file name.

| | What is connected | Length | Why |
|---|---|---|---|
| 1 | cable from line out to line in | 1:54 | the sound card, taken out of all others |
| 2 | ZO2 at step 16 (orange), headphones on a splitter | 1:54 | **the main question** |
| 3 | the same at step 32 (red) | 1:54 | the loudest, where it overloads first |
| 4 | the same at step 8 (yellow) | 1:54 | |
| 5, 6 | steps 4 and 1 | 0:31 each | the curve only |
| 7 | step 16 without the headphones | 0:31 | what the load does |
| 8 | ZO FS, bass off, treble at most | 1:54 | the treble knob's reference |
| 9, 10 | ZO FS: treble at half; bass and treble at most | 0:31, 1:54 | |

That is 14 minutes of sound. With a minute for each change (my guess) and five to set up
it is 30, and leaves 10 for repeats. After recording 2 the main question has an answer, if
the evening ends there. The "ZO3" waits for another day. The headphones lie on the table:
the signal has deep, loud bass.

**Levels.** A line out gives about 2 V, and the ZO2 takes 1 V in its low-gain mode (the
owner's review), so low gain, and Windows' volume well below full. Only the kit can say
whether that is right: it finds overload by its distortion. It cannot tell the ZO's from
the line input's, so it asks for the input to go down first, and if nothing changes it is
the ZO.

**What goes wrong, and is said in plain words** (each tried, with these messages): too
loud, too soft, silent, the wrong file, an M4A, one channel, both channels the same, left
and right swapped (swapped back), begun too late, ended too early, a gap in the sound with
its place, an enhancement that follows the level, one that silences pauses, an equalizer,
an overloaded output. Another sample rate and a drifting clock are corrected without a
word.

**What Windows does**, from documentation:

- Programs that share a device run at the device's "Default Format", and the engine works
  in floating point ([Device
  Formats](https://learn.microsoft.com/en-us/windows/win32/coreaudio/device-formats)). So
  48 kHz on both sides avoids a conversion.
- A recording may have the driver's effects in it, among them gain control and noise
  suppression, unless a program asks for the raw stream ([Signal Processing
  Modes](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-signal-processing-modes)).
- Sound Recorder records up to three hours beside other programs
  ([Microsoft](https://support.microsoft.com/en-US/Windows/Apps/sound-recorder-app-for-windows-faq)).
  AAC is its default and WAV a choice
  ([Thurrott](https://www.thurrott.com/books/windows-11-field-guide/digital-media/286243/sound-recorder)).
  **I found no source for its bits and rate, nor for whether it takes the raw stream.** The
  first recording shows both.
- Audacity, if it is there, plays and records at once, and in WASAPI with "Exclusive Mode"
  gets the sound without resampling
  ([manual](https://manual.audacityteam.org/man/device_toolbar.html)).

## 2. The signal: 1:54, 48 kHz, 24 bits, never above -3 dB

| Seconds | What | What it is for |
|---|---|---|
| 2 | a chirp in the left, then in the right | swapped, mono, missing |
| 4 | silence | noise and hum |
| 3 × 11.5 | sweeps of 4 Hz to 22 kHz at -18, -6 and -30 dB | magnitude, phase and overtones at three levels |
| 3 × 7.5 | 70, 35 and 1010 Hz in 8 steps from -48 to -6 dB | does the gain follow the level, and from where |
| 2 × 7.6 | 24 dB louder for 2 s, with a soft tone of the other pitch beside it | how fast it reacts and lets go; does bass turn down the middle |
| 6 | 70 with 7000 Hz, 41 with 67 Hz | what two tones make together |
| 4 | six bass blows | |
| 20 | music | does all that matter in a song |

A short recording stops after the second sweep, at 0:31. No tone or its overtones lies on
a mains hum. The music is a stand-in that the program makes, or 20 s of any WAV: best a
song that the owner knows well. The two licensed excerpts are AAC, and the tree cannot
decode it.

**Alignment.** Nine short chirps, all alike, lie between the parts. Their places say where
the recording begins, how far the clocks are apart, and where sound is missing. A smooth
curve through them follows clocks that wander; the music, which has none inside, corrects
itself against what was computed.

## 3. What it tells

The soft sweep gives the filter. The program computes what **that filter alone** would
make of everything else, and compares. Whatever rings in the filter is in both, so it is
not mistaken for a gain that reacts. What is left over is the answer, in one of these
headlines or several: a plain filter; it follows the level; it adds overtones; something
is overloaded; it does something that this cannot name. For example, for a simulated
device:

> IT FOLLOWS THE LEVEL: a steady 35 Hz changes by -5.2 dB between soft and loud, from -30 dB
> on. In the music the bass moves by 4.0 dB, the middle by 3.8 and the treble by 4.1. [...]
> The curve alone gives its music to -10 dB, and with a gain that moves in three bands to
> -37 dB (the sound card alone: -70).

Below it come the curve beside Contour's nearest setting, both knobs found by the program
(so a miscounted step shows), the phase, distortion, noise, and six pictures. They are
drawn as SVG in one HTML file, which any browser opens and enlarges; `raster` would add a
picture format for nothing. The numbers are a CSV: pitch, dB at three levels, phase. The
finished program also writes the lines `{step, hz, db}` that `zo_fit.py` reads.

## 4. How true it is

The device is computed at 192 kHz, through a card with noise at -100 dB and a clock 50 ppm
off. "Poor card" means noise at -80 dB, 0.01 % distortion and a clock that wanders.

| Simulated | True | The kit says |
|---|---|---|
| Contour at bass 0.8 | plain filter | plain filter, bass 0.80; curve within 0.01 dB, phase within 0.3° |
| bass 0.6 and treble 0.5 | plain filter | bass 0.60, treble 0.50; phase up to 6° off at 10 kHz |
| gain follows the level | 35 Hz by -5.24 dB; 10 ms, back in 1013 ms | -5.2 dB; 9 ms, 1012 ms |
| the same, slow | -2.28 dB; 82 ms, 1621 ms | -2.3 dB; 81 ms, 1621 ms |
| the same, tiny | -0.39 and -0.13 dB | -0.4 and -0.1 dB |
| 0.4 dB through the poor card | -0.39 dB | -0.4 dB |
| Contour whose knob moves | no plain gain | follows the level; bass moves by 3.0 dB, middle 0.2, and three gains do **not** explain it (-14 dB) |
| amplifier that clips | plain below | overloaded from -12 dB on, 0.0 dB of change below |
| second harmonic of 70 Hz | 0.796 and 0.024 % (by formula) | 0.797 and 0.024 % |
| extra phase, no change in level | an all-pass at 80 Hz | found, 145° at 29 Hz |
| hum at -65, noise at -75 dB | plain filter | plain filter, hum at 60 Hz named; curve 0.13 dB off at 61 Hz |
| played at 44.1, or recorded at 44.1 kHz, or 16 bits | plain filter | the same to 0.01 dB |

The trials found faults of the kit's own, now mended: hum was taken for a moving gain, a
16-bit file for a clipped one, and 1 % distortion was called a plain filter.

When the gain follows the level, the "curve" is what the soft sweep met, and that sweep
already moves the gain a little: it was up to 0.47 dB off, 0.65 for the slow one. With
extra phase, the phase was up to 8° off at 10 kHz. Through the poor card, one time was
wrong: a move of 0.2 dB at 1 kHz was said to come back in 5 ms, and it takes 625.

**What it would miss:**

- a gain that moves by less than 0.1 dB, or overtones below 0.02 % (or below the card's
  own);
- how fast a gain reacts below 33 ms at 70 Hz, or 5 ms at 1 kHz; one that lets go over
  more than some 3 s is seen, but not timed;
- a constant delay, since play and record start apart, and overtones above 20 kHz;
- **noise that rides on the music.** It counts in what is left over, without a name. The
  finished program should measure it, the hiss beside a loud tone against the hiss in
  silence, since the owner called the later unit "cleaner". That is to know the device,
  not to put it into Contour;
- a difference between left and right in anything but the curve, and what only a warm
  device, a low battery or other headphones do.

## 5. What becomes a library

There is no Fourier transform in the tree. Proposed, with decision 0270:

- `signal-spectrum`: the transform, one tone's strength and phase, harmonics and noise;
- `signal-response`: a sweep and what it says (response, harmonics by order), the phase
  that a magnitude implies, and the alignment of a recording by its marks.

They exist already: `wav`, `signal-resample` (it can take a measured rate and replace the
prototype's own interpolation), `filter-design`'s `response_db`, `contour`. The program, a
new example named measure-sound, keeps the signal, the sentences, the page and the
evening's order, with the simulated device as its tests. Both are for anybody with a
headphone amplifier: the ZOs are only a list of settings, and Contour's curve one line.

## What I am least sure of

1. **Sound Recorder.** If it adds effects that no setting turns off, recording 1 says so,
   and the evening needs Audacity or a small recorder of our own. Ten minutes with the
   bare cable on any earlier day, if the owner allows it, would settle that.
2. **The level at which the ZO is used.** A gain that moves only near overload is easy to
   mistake for overload. The steps of 6 dB are coarse there.
3. **The simulation is mine, as the kit is.** What neither thinks of, neither shows. A
   real device that does something unnamed ends in "it does something else", which is
   honest but no answer.
