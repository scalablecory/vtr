# The measuring kit

What does a headphone amplifier do to your song? You put it between the line output and
the line input of a Windows computer. One program plays, records and says what to do next.
At the end there is a page: the same song through the unit, through Contour at its nearest
setting, and plain, changed while it plays. The design and its reasons are in
`plan/adhoc/scratch-measuring-kit.md`.

No real device has been measured with it yet.

## The evening

You need the unit, your headphones, and two cables: one that reaches from the line output
to the line input, and one more. Double-click `measure.exe` and read. It names the two
sound devices that it would use, and opens nothing before you type `yes`. It changes no
setting of the computer. About 15 minutes for the cable and the first unit.

Before you start it, set the unit as you always do: with your own player at its full
volume, a song you know, and your usual volume of Windows. Mark the knobs, or take a
picture of them. Then take the headphones' plug out of the unit, and lay them on the
table. **The program never plays anything while headphones are on.**

```
line output ---> unit ---> line input          (headphones: on the table)
```

The test has loud tones at every pitch, and waits until you have typed `off`. Any key in
the window stops it; from anywhere else, pull the cable out.

It does not tell what the unit does when it drives headphones, which may be something
else than into a line input.

Listen to the page straight from the computer's output, without the unit: what it does is
in the recording already. Plug the headphones in, but do not put them on before you have
turned Windows' volume down to about a tenth; then use the page's own slider first.

It makes a folder beside itself, `evening` with the date. In it are `listen.html`, each
recording as it came, and beside each a text with what you said of the setting.

**Only the person whose computer it is starts `measure.exe`.** No test, tool or agent
does, whatever the arguments: even the names of the devices are a look at the computer.
This makes it, and starts nothing:

```sh
tools/probe.py research/projects/smartvektor/measuring_kit/measure.cpp -p windows-clang --no-run
```

It is then `build/probe/measure.exe`, one file that needs no other.

## Without a sound device

`kit.cpp` reads recordings that are there already, also those of an evening:

```sh
tools/probe.py research/projects/smartvektor/measuring_kit/kit.cpp --cxx gcc --no-run
build/probe/kit read test.wav "1 cable.wav" "2 blue.wav" blue "3 red.wav" red page.html
```

## Files

| | |
|---|---|
| `measure.cpp` | the program: a window to read and type in |
| `evening.hpp` | the order of the evening, without Windows |
| `person.hpp` | what it needs of the person, and what it tells them of devices and failures |
| `excerpt.hpp` | the part of the song, and how loud the test may be beside it |
| `card.hpp`, `pass.hpp` | what it needs of a sound card; and one sound played through it, safely |
| `windows_card.hpp`, `windows_song.hpp` | the real card (WASAPI), and any song that Windows can read |
| `score.hpp` | the signal: what comes when |
| `take.hpp`, `align.hpp` | one recording: is it usable, and on which clock |
| `reading.hpp`, `many.hpp`, `song.hpp` | what it says: curve, steps, jumps, 72 tones, the song |
| `verdict.hpp`, `curves.hpp`, `words.hpp` | what the device does, its curve, and both in words |
| `versions.hpp`, `page.hpp`, `player.hpp` | the song in its forms, and the page |
| `fourier.hpp`, `sweep.hpp`, `between.hpp` | they know nothing of the kit, and can become libraries |

## Tests

None of them opens a sound device or makes a sound.

- `tests/run.py FOLDER` reads recordings of simulated devices whose answer is known: 38 of
  `tests/simulate.cpp`, and those of `tests/trial.cpp`, `tests/trial_second.hpp` and
  `tests/trial_third.hpp`, which somebody wrote who wanted to mislead the kit. Pairs of
  them try what one unit does that the other does not. `run.py FOLDER second` tries a
  class, `run.py FOLDER NAME...` a few. The first run in a new folder only makes the
  recordings, and the second reads them.
- `tests/loudness.py PAGE [LEAN]` computes from a page alone that all forms of the song
  are equally loud at 1 kHz, and that a unit whose sides differ still leans by as much.
- `tests/evening.cpp` is a whole evening with a simulated card and person: a device that
  is unplugged in the middle, other rates, another default device, a refused recording.
- `tests/safety.cpp` has the ways from quiet to loud: old keys, a loop, a howl, mute, a
  unit that is off or turned up, and that nothing sounds before `off`. Both use
  `tests/pretended.hpp`. Its first lines say how to run it in parts, side by side.
- `tests/page.py FOLDER` presses the page's buttons in a headless browser whose sound is a
  pretended one: how fast it gets louder, and that nothing is louder than its slider.
- `tests/song.cpp` reads a song through Windows.
- `tests/once.py` reads one simulated device. It is the only one that ctest runs, as
  `measuring_kit_test` (`tools/check.py test measuring_kit_test`). `CMakeLists.txt` says
  when nothing runs it, and builds `measure.exe` on Windows without a test.
