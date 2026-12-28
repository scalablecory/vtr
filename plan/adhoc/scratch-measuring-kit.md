# A kit that measures a real sound device: the design, second version

For phase 13d section 5, "Measure the owner's own ZOs". The code is in
`research/projects/smartvektor/measuring_kit/`. No device has been measured. No choice
here is the owner's, unless their words stand beside it; the rest is Claude's.

**What changed.** The first version was judged twice. Against the owner's words it gave
numbers where they asked for a comparison ("could attach them ... on the PC for
comparison"), and it made them do by hand what a program can do. A trial with 16 devices
by another author found 9 right headlines, 2 honest ones and 5 wrong ones. So:

| | First version | Now |
|---|---|---|
| The end of the evening | a page with curves | the same song through the unit, through Contour and plain, switched while it plays; the curves are below it |
| Who plays and records | Media Player and Sound Recorder | one program |
| The first take of a unit | at a level that suits the measuring | as the person likes it best, set by ear with their own song |
| The unit's own overload | a mistake to be mended | a result |
| Two units | not foreseen | any two takes: what A does that B does not |
| "Plain filter" | nothing else was found | nothing is left over that the sound card does not leave too |

## 1. The evening

The person double-clicks `measure`. It says where to look for a loop, asks for the cable,
and lists the outputs and inputs that are there. It proposes a line input and never a
microphone. Then it asks for one yes. Before that yes it opens no device, and it never
changes a setting of the computer. Every sound begins softly. At each question the devices
can be chosen again, and the evening ended.

1. **The cable alone**, from line out to line in. This is the sound card, and is taken out
   of all that follows. Here the program finds an enhancement of the driver, and says
   which switch to turn when there is no way past it.
2. **The first unit as they like it.** The person types its name and pulls the cable out of
   the line input. The headphones go into the unit, and their song plays until it sounds
   right. The song begins at its loudest part, and they set the unit only when the program
   says "NOW". Then **the headphones' plug comes out of the unit, and the cable to the line
   input goes into the same socket**. So while headphones are on ears there is no loop that
   could howl, and nobody can wear them in the loud test. The program writes down what they
   say of gain, step and battery. Then comes the take: the test signal and 40 s of the
   song, 2:12 in all, and after it 0:31 of the signal 18 dB softer, for the curve below any
   overload. **After this the main question has an answer, and the song can be compared.**
3. **The same with headphones as its load**, for somebody who has a splitter: they lie on
   the table under a cushion. A unit that drives headphones may do something else than into
   a line input; the page compares the two.
4. **The other unit**, at the setting that sounds most like it. The page then has both.
5. Any more settings, for as long as they like: with the song again, or 0:31 for the curve
   alone. The program proposes them: the other steps, treble without bass.

Which units they are the program does not know; it takes any name.

**The page.** One song, in stereo, in several forms: each unit, Contour at the nearest
setting, and plain. One button for each, and a change is heard at once, at the same place
of the song. All are equally loud at 1 kHz. A second row hides the names, asks which is
which, and counts. Nothing sounds before "play". The recording is freed of the sound
card's curve and lies on the original's clock.

**What is kept:** each recording as it came, and beside it a file with the unit, step,
gain, volume, load, battery and date. All of it stays in the person's folder.

## 2. The program and Windows

It uses Windows' own interface, WASAPI, in shared mode, at the rate that each device runs at,
so that Windows converts nothing; the program does. Where the driver offers the raw stream,
it takes that, past the driver's effects ([Signal Processing
Modes](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-signal-processing-modes)).
A song is any file that Windows can read.

What it does is separate from how Windows does it: the evening's order runs against an
interface, and its tests against simulated devices. One is unplugged in the middle, one
has another rate, one is refused, and once the default device changes. **Nobody but the
person starts the program itself**, since even a list of devices is a look at their
computer.

### From quiet to loud

One slip never puts a loud sound on somebody's ears. These are the ways there, and for
each two things that stand between and fail apart from each other. The kit's tests
(safety.cpp, player.html) try each line but the last two.

| The way | One thing | Another |
|---|---|---|
| A key too often, and the test starts | old keys are dropped, and those of a question's first half second | the test needs the word `off`, before each playing, also after a failure |
| `off` typed with the headphones on | their plug has made room for the cable to the input; only with a splitter can they be on the unit | it rises by 50 dB in 2.5 s of a tone that can be heard, and any key ends it. Its bass is no louder than the song's, unless `louder` was typed; its treble from 2 to 5 kHz is at most 12 dB below the bass, and `off` says how much louder than the song each is |
| The song starts while the unit is turned up | the text asks to turn it down first, each time | it rises over 5 s, and only while it can be heard |
| A song that begins softly, then is loud: the unit is set by the soft part | the song begins with its loudest 8 s | "NOW" comes only when the rise is over; a key before it counts for nothing, and the song is asked for again |
| Something howls while headphones are on ears | no cable is in the input: the text has it pulled out first, and it shares a socket with the headphones | the program does not open the input |
| Windows plays the input again, and the cable makes a loop in the test | the text says how to look, before the cable goes in | 2 s of listening, then a soft chirp that must come back once: a copy is found from 0.4 ms on |
| A howl that begins later in the test, fast or slowly | the input is louder than what is played can make it: ended, and "pull the cable out" comes first | nobody wears headphones: see the first line about `off` |
| The unit is turned up in the test | the input may be 10 dB louder than the soft chirp promised, or 6 dB more than what the unit's own bass needed in the first sweep; beyond, it ends | nobody wears headphones |
| Windows was muted, and is turned on in the middle | nothing plays while it is muted | a change while it plays ends the sound; it begins softly again |
| Windows' volume goes up between the song and the test, or before the next song | the test is refused; before a song it is told once, and the unit is to be turned down | a change while it plays ends it |
| The unit is off in the song, and comes on in the middle | its volume was turned down before, as the text asks each time | the person hears nothing and does not turn a unit up that is off. The program cannot see it, since the input is closed |
| The unit is off in the test, and comes on in the middle | without the soft chirp's return nothing loud is played | nobody wears headphones |
| The program stands still, and goes on in the middle | a pause of 0.4 s, or lost sound, ends the take | the next one begins softly |
| A file with samples beyond full scale, or none that are numbers | cut off when it is read, or refused | cut off once more before the card |
| Two starts of the song on the page | one owner of all that sounds, and its button is off until it plays | Stop, a new place and a new start fade |
| Our stopping does not end a howl that Windows makes | the message says to pull the cable out, first | nothing: only the cable ends it |

Windows keeps nothing of this program's volume in the mixer for its next start
([`AUDCLNT_STREAMFLAGS_NOPERSIST`](https://learn.microsoft.com/en-us/windows/win32/coreaudio/audclnt-streamflags-xxx-constants)).
Within an evening a level that somebody has lowered there should stay: one stream that never
plays holds the program's session open. That has not been seen on a real computer yet.

## 3. The signal: 1:32, then the song

Silence, a chirp left and one right, sweeps at -18, -6 and -30 dB, steady tones in steps
of 6 dB, two jumps, bass blows; between them chirps, all alike, that give the clock. Two
things are new. **72 tones at once**, 36 left and 36 others right, loud and then 40 dB
softer, take the place of the tone pairs. What lies on the other channel's tones is
crosstalk. What repeats from one period to the next beside the tones is overtones. What
does not is noise. And the song is the person's own, in stereo, and no longer 20 s in one
channel.

## 4. How it decides

The program computes what the measured curve alone would make of the signal. Then it asks
what explains the rest. Each answer needs a sign of its own:

| It says | when |
|---|---|
| follows the level | a gain that moves leaves clearly less over, and overtones do not account for the change |
| bends the wave | gain is lost and overtones appear together; so no time is given |
| overloads | the same, at the top alone |
| adds overtones | at any step or pitch, above the noise |
| noise comes with the sound | more of it under the tones than in silence |
| mixes the channels | always told, against the cable's |
| changes slowly | the chirps get louder or softer from one to the next, whatever lies between |
| rings longer than this can see | the curve is not yet over at the end of its window; then no more is said |
| plain filter | what is left over is near what the sound card alone leaves |
| so much is unexplained | none of these |

Noise and overtones are measured to understand the units. Nothing of that becomes an
option of Contour ("lets drop Texture from vtr").

## 5. Afterwards

The transform, the sweep and its response, and reading a sound between its samples stay in
files of their own, so that they can become libraries ("separate shippable bits"). That,
and an example for anybody with a sound device, come after the evening, as open items of
13d.

**What it would miss** so far: a gain that moves by less than 0.1 dB; how fast a gain
falls below 5 ms at 1 kHz; a constant delay; overtones above 20 kHz; what a warm unit or a
low battery changes; noise under loud sounds in a unit whose gain moves too.

## 6. What the trials showed

The first version called 5 of 16 devices of another author by a wrong name. Now all 62
simulated cases have the right one: 38 of the kit's author and those 16 with 8 more of the
other author. **They are known devices now**: the limits below were chosen with them in
view, so only new ones are a trial.

| What was wrong | What it is now |
|---|---|
| "follows the level" for noise, overtones, a crossover, a bent curve, filters that ring | a change of a steady tone counts beyond five times its overtones; or the moving gain takes 3 dB off the rest of the song, 6 dB when the wave is bent |
| the response cut at 1.2 s | 8 s below 150 Hz; one that is not over by then is told, and nothing else |
| "the treble moves by 41.5 dB" | the clock follows the marks only when that leaves 3 dB less over |
| overtones looked at in the two loudest steps | in all steps and all pitches of three sweeps, 13 dB above the noise beside them |
| crosstalk and a widener called plain | the 72 tones; told with every device |
| a hold not named | the wait before the gain comes back |

The song that a simulated evening recorded through a filter differs from the song computed
through the same filter by -53 dB on the left and -47 dB on the right (up to 15 kHz).
