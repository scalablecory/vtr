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
| The first take of a unit | at a level that suits the measuring | as the person has it when they listen, set before the evening with their own player |
| The unit's own overload | a mistake to be mended | a result |
| Two units | not foreseen | any two takes: what A does that B does not |
| "Plain filter" | nothing else was found | nothing is left over that the sound card does not leave too |

## 1. The evening

The person double-clicks `measure`. It says where to look for a loop, asks for the cable,
and lists the outputs and inputs that are there. It proposes a line input and never a
microphone. Then it asks for one yes. Before that yes it opens no device, and it never
changes a setting of the computer. Every sound begins softly. At each question the devices
can be chosen again, and the evening ended.

**The program never plays anything while headphones are on.** Before it starts, the person
sets the unit as always: with their own player at its full volume, a song they know and
their usual volume of Windows. They mark or photograph the knobs. Then the headphones'
plug comes out of the unit, and they lie on the table for the whole evening.

1. **The cable alone**, from line out to line in. This is the sound card, and is taken out
   of all that follows. Here the program finds an enhancement of the driver, and says
   which switch to turn when there is no way past it.
2. **The first unit as they like it.** The person types its name and sets it by their
   marks. The cable to the line input goes into the socket where the headphones were. The
   program writes down what they say of gain, step and battery. Then comes the take: the
   test signal and 40 s of the song, 2:12 in all, and after it 0:31 of the signal 18 dB
   softer, for the curve below any overload. **After this the main question has an answer,
   and the song can be compared.**
3. **The other unit**, at the setting that sounds most like it. The page then has both.
4. Any more settings, for as long as they like: with the song again, or 0:31 for the curve
   alone. The program proposes them: the other steps, treble without bass.

**What this costs.** The program does not hear how loud they had it: it takes their player
to have been at its full volume, and Windows' volume where it is in the test. If the
player was softer by some decibels, or makes all songs equally loud, the unit gets so many
decibels more here. One number depends on that: the level at which it begins to follow or
to bend, and with it how much it does so in the song. The curve of a plain filter does not
change, and the softer take shows the curve below an overload. The page says this.

Which units they are the program does not know; it takes any name.

**The page.** One song, in stereo, in several forms: each unit, Contour at the nearest
setting, and plain. One button for each, and a change is heard at once, at the same place
of the song. All are equally loud at 1 kHz. A second row hides the names, asks which is
which, and counts. Nothing sounds before "play", and that begins 30 dB down, with a slider
for more. The recording is freed of the sound card's curve and lies on the original's
clock.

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
| `off` typed with the headphones on | their plug has made room for the cable to the input, and without that cable nothing loud is played | it rises by 50 dB in 2.5 s of a tone that can be heard, and any key ends it. The question for `off` says how much louder than the song the test is in the bass, the middle and the treble |
| Windows plays the input again, and the cable makes a loop in the test | the text says how to look, before the cable goes in | 2 s of listening, then a soft chirp that must come back once: a copy is found from 0.4 ms on |
| A howl that begins later in the test, fast or slowly | the input is louder than what is played can make it: ended, and "pull the cable out" comes first | nobody wears headphones: see the first line about `off` |
| The unit is turned up in the test | the input may be 10 dB louder than the soft chirp promised, or 6 dB more than what the unit's own bass needed in the first sweep; and each chirp may be 6 dB louder than the first, and the first 10 dB louder than the soft chirp promised, so that a unit turned up before or in that sweep is found too. Beyond, it ends | nobody wears headphones |
| Windows was muted, and is turned on in the middle | nothing plays while it is muted | a change while it plays ends the sound; it begins softly again |
| Windows' volume goes up after the cable was measured | the unit's test is refused | a change while it plays ends it |
| The unit is off in the test, and comes on in the middle | without the soft chirp's return nothing loud is played | nobody wears headphones |
| The program stands still, and goes on in the middle | a pause of 0.4 s, or lost sound, ends the take | the next one begins softly |
| A file with samples beyond full scale, or none that are numbers | cut off when it is read, or refused | cut off once more before the card |
| Play, with Windows' volume at its end, since the unit's own knob did the work before | the page begins 30 dB below the song's own level each time it is opened, and nothing but its slider changes that | the program's last sentence and the page say: plug the headphones in, not yet on the ears, Windows' volume down to a tenth, then on, Play, and the page's slider first. What gets louder does so by 8 dB a second, a form with more bass too |
| A click, a tap or a swipe puts the page's slider at its end | the sound rises by 8 dB a second only, 4 s for all of it | End, Home, PageUp and PageDown do nothing there |
| The headphones go into another output while the page plays, whose volume Windows keeps apart | a change of the sound devices, or a pause that the browser makes, is silence at once | Play begins 30 dB down again |
| Two starts of the song on the page | one owner of all that sounds, and its button is off until it plays | Stop, a new place and a new start fade |
| Our stopping does not end a howl that Windows makes | the message says to pull the cable out, first | nothing: only the cable ends it |

The program asks Windows to keep nothing of its own volume in the mixer for its next start
([`AUDCLNT_STREAMFLAGS_NOPERSIST`](https://learn.microsoft.com/en-us/windows/win32/coreaudio/audclnt-streamflags-xxx-constants)).
That has not been seen on a real computer yet.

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
| goes up and down by itself | the chirps go both ways by more than 0.1 dB, and so do the soft steps of at least two tones; then nothing is said of the level |
| loud treble comes out softer, or louder | the sweeps differ where a wave's overtones would lie beyond 20 kHz; bent or turned down cannot be told |
| the two sides are not alike | more than 1 dB apart at some pitch from 28 Hz to 16 kHz; the song keeps the difference |
| rings longer than this can see | the curve is not yet over at the end of its window; then no more is said |
| plain filter | what is left over is near what the sound card alone leaves |
| changes nothing | the same, and both curves within 0.2 dB of the cable's |
| so much is unexplained | none of these |

Below each stands one line "to the ear": what it might sound like, and whether it is
large, small or too small to hear. Its bounds are rules of thumb (Claude's), not measured,
and the page says so.

A channel that is missing ends the take: no verdict, and no form of the song. No form is
ever raised by more than 24 dB (Claude's bound); one that would need it is left out, and
the page says why.

Noise and overtones are measured to understand the units. Nothing of that becomes an
option of Contour ("lets drop Texture from vtr").

## 5. Afterwards

The transform, the sweep and its response, and reading a sound between its samples stay in
files of their own, so that they can become libraries ("separate shippable bits"). That,
and an example for anybody with a sound device, come after the evening, as open items of
13d.

**What it would miss** so far: what the unit does with headphones as its load; a gain that
moves by less than 0.1 dB; how fast a gain falls below 5 ms at 1 kHz; a constant delay;
overtones above 20 kHz; what a warm unit or a low battery changes; noise under loud sounds
in a unit whose gain moves too; an echo; clicks and short breaks from a worn plug or knob;
up to 2 dB of a narrow peak in the bass; what moves the loudness, not always; a slow unit
that has not recovered after a loud part. And it finds things far too small to hear, and
cannot tell which of them makes a unit sound sterile or alive: only listening can. The
page says these too.

## 6. What the trials showed

The first version called 5 of 16 devices of another author by a wrong name. In the third
trial 15 of 18 devices with new numbers were told right, and none of six new kinds fully.
Now `run.py` passes with all of them, and with other numbers of the kit's author for those
that had failed. **They are known devices now**: the limits below were chosen with them in
view, so only new ones are a trial.

| What was wrong | What it is now |
|---|---|
| "follows the level" for noise, overtones, a crossover, a bent curve, filters that ring | a change of a steady tone counts beyond five times its overtones; or the moving gain takes 3 dB off the rest of the song, 6 dB when the wave is bent |
| the response cut at 1.2 s | 8 s below 150 Hz; one that is not over by then is told, and nothing else |
| "the treble moves by 41.5 dB" | the clock follows the marks only when that leaves 3 dB less over |
| overtones looked at in the two loudest steps | in all steps and all pitches of three sweeps, 13 dB above the noise beside them |
| crosstalk and a widener called plain | the 72 tones; told with every device |
| a hold not named | the wait before the gain comes back |
| hum called a follower | soft tones that lie on something heard in the silence are left out |
| overtones from one noisy step | the step beside it must have them too, but for the loudest; and those of the sweeps alone must be above the noise under the tones |
| a soft tone moved by the noise in a soft recording | what noise alone does to it, four times, is taken off |
| a missing channel judged and played, 71 dB louder | the take ends there; no form is raised by more than 24 dB |
| both sides made equally loud, so that a lopsided unit was not heard | one correction for both |

The song that a simulated evening recorded through a filter differs from the song computed
through the same filter by -53 dB on the left and -47 dB on the right (up to 15 kHz).
