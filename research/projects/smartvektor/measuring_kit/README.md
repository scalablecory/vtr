# The measuring kit

What does a headphone amplifier do to your song? You put it between the line output and
the line input of a Windows computer. One program plays, records and says what to do next.
At the end there is a page: the same song through the unit, through Contour at its nearest
setting, and plain, changed while it plays. The design and its reasons are in
`plan/adhoc/scratch-measuring-kit.md`.

No real device has been measured with it yet.

## The evening

You need a cable from the line output to the line input, the unit, a second cable, and a
splitter so that your headphones stay on the unit while it is measured. Double-click
`measure.exe` and read. It names the two sound devices that it would use, and opens
nothing before you type `yes`. It changes no setting of the computer. About 15 minutes for
the cable and the first unit.

The test has loud and deep tones. It plays only after you have typed `off`, for headphones
that are off your ears. Any key in the window stops a sound; from anywhere else, pull the
cable out.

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
  `tests/simulate.cpp`, and 24 of `tests/trial.cpp`, which somebody wrote who wanted to
  mislead the kit. It takes some ten minutes; `run.py FOLDER NAME...` tries a few.
- `tests/evening.cpp` is a whole evening with a simulated card and person: a device that
  is unplugged in the middle, other rates, another default device, a refused recording.
- `tests/safety.cpp` has the ways from quiet to loud: old keys, a loop, a howl, mute, a
  unit that is off, a song that begins with silence. Both use `tests/pretended.hpp`.
- `tests/page.py FOLDER` presses the page's buttons in a headless browser whose sound is a
  pretended one.
- `tests/song.cpp` reads a song through Windows.
