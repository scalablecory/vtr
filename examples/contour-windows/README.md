# Contour for Windows

`contour.exe` puts [`contour`](../../libraries/media/contour/README.md) onto an output of
Windows 11, for what programs play there (decision 0254), turns its knobs, and takes it
away again. The effect itself is `contour_effect.dll`, which `contour.exe` carries inside.

**It has run in a virtual machine only**, where its installation, its removal, turning it
and the levels of its sound were tried (`tools/winvm/README.md`). It has not run on a real
computer, and nobody has listened to it. Its tests run in the engine of
[`audio-effect-windows`](../../hal/windows/audio-effect-windows/README.md).

| knob | from | to | at first |
|---|---|---|---|
| bass: 0.6 is yellow, 0.8 orange, 1 red | 0 | 1 | 0.6 |
| treble: at 1 as strong as the bass at 1 | 0 | 1 | 0 |
| movement: the bass goes deeper by itself with every beat; -1 as it hits, 0 still, 1 as it rings | -1 | 1 | 0 |
| loud, a switch: room as the sound needs it | | | off |
| strength, as every effect has it | 0 | 1 | 1 |

It delays nothing, takes up to 8 channels at 10,000 to 192,000 frames a second, and treats
the bass channel of 5.1 as the others. More channels pass unchanged. It has no limiter. At
a steady level, the one at first, it turns all of the sound down first, by as much as the
loudest pitch goes up (8.6 dB at yellow, 12 at orange, 14.9 at red, and 14.9 with the
treble at 1), so the deep bass of music at full scale comes out about as loud as it came
in and the voices softer. A movement needs more room the farther it goes, and none while
it is still:

| voices softer by, dB | bass 0.6 | 0.8 | 1 |
|---|---|---|---|
| still | 8.6 | 12.0 | 14.9 |
| 0.1, as it rings | 9.8 | 13.1 | 15.5 |
| 0.5 | 14.3 | 16.5 | 17.3 |
| 1 | 17.6 | 18.5 | 18.5 |
| -0.1, as it hits | 9.9 | 13.2 | 15.6 |
| -0.5 | 14.8 | 17.0 | 17.8 |
| -1 | 18.6 | 19.5 | 19.5 |

Music that is loud at many of the raised pitches at once can still go over full scale, by
up to about 5 dB, or 9 with bass and treble at 1; then Windows' own limiter works
(decision 0254 item 10). While a knob is turned a tone at full scale stays there too: the
sound goes down at once and comes back up when the filters have come to rest, about 0.7
seconds after the turn.

At a loud level (decision 0264) `audio`'s `headroom` stands behind the contour. All of the
sound is 3 dB softer at first. When a peak goes over full scale, it sinks by 1 dB a second
until that peak fits, and stays there until two seconds of a pause. For the first loud
seconds the bass is over full scale, and Windows' own limiter works: for the middle one of
37 records with much bass by 4.7 dB at yellow, 7.1 at orange and 8.8 at red. The voices
then dip beside each beat, for about a third of a second. A turned knob changes the bass,
and the voices stay as loud as they were.

## For listeners

Contour gives what you hear much more deep bass, without making voices boomy: music,
films, games. You need Windows 11, and it is for one output at a time, such as your
loudspeakers: one of a sound card or a USB device, not of Bluetooth. Everything but the
bass gets softer for it, so turn up the volume.

1. **Ask whether your outputs can have it.** Type `contour status` where `contour.exe` is.
   Before an installation it says for each output that is connected whether Contour can be
   added, and if not, why. It changes nothing and needs no permission:

   ```text
   > contour status
   Contour is not installed on this computer. The sound of these outputs is as Windows makes it:
     Speakers (the default output)
       Contour can be added here.
   ```

2. **Install it.** Type `contour install` in the same place. It tells you what it
   will do, asks, and then Windows asks for an administrator's permission. It takes about
   ten seconds. All sound stops for some of them, and a program that plays then may stay
   silent until you close it and open it again. `contour install --output headphones` is
   for another output than the default one: a part of its name will do.
3. **See what is set.** The program is now in `C:\Program Files\Contour`. Type there:

   ```text
   > contour status
   Speakers (the default output)
     Contour is on, at strength 1
     bass 0.6, treble 0, movement 0 (still)
     the rest of the sound is 8.6 dB softer, to make room for that
   ```

4. **Turn it while music plays:**

   | you type | it does |
   |---|---|
   | `contour bass 0.8` | more bass than at first; 1 is all there is, and 0 adds none |
   | `contour treble 0.3` | brighter; 1 is much brighter, and 0 leaves the treble as it came |
   | `contour movement hits` | the bass goes deeper by itself with every beat, in the blow |
   | `contour movement rings` | the same, but in the note after the blow |
   | `contour movement 0.3` | a little of that, as it rings; -0.3 is a little as it hits |
   | `contour movement still` | the bass stands still, as at first |
   | `contour strength 0.5` | mixes the sound as it came with Contour's |
   | `contour level loud` | everything begins louder, and gets a little softer when a song needs it |
   | `contour level steady` | as at first: always room for the loudest bass, so the level never changes |
   | `contour off` | the sound as it was, to compare; `contour on` brings Contour back |

   The movement follows how loud the programs play. Turn the music down at your
   loudspeakers rather than in the program: at 1 % there, the bass moves less as it rings.

   The farther the movement goes, the softer the rest of the sound gets. `contour status`
   says by how much: turn up the volume before you compare. At a loud level it is less at
   first, and the first loud beats of a song may sound pressed until there is room for them.

5. **Remove it.** Type `contour remove`, or choose Contour under "Installed apps" in
   Windows' settings. Everything of it goes, and what you set too: installed again, it
   begins with bass 0.6. The program itself goes when the computer starts next.

What is different while it is there:

- To Windows the output is a new one, after the installation and once more after the
  removal. Its volume stays. Other settings of it may be lost, and you may have to choose
  it again as the default output.
- Windows' own sound effects for this output are off. Those of the sound card's maker play
  on, or Contour says that it cannot be beside them, and changes nothing.
- A second sound card of the same model gets Contour too, and there Windows chooses the
  volume anew.
- A certificate made on your computer was trusted for some seconds of the installation, as
  the maker of any program or driver. Its key was deleted before that, so nobody can sign
  anything else with it. If the power went in just those seconds, it stays trusted until
  you install or remove Contour the next time, or until it ends after a day.
- A program that takes the sound card for itself, as some music players do, passes it by.
- Copy-protected films were not tried.

If something is wrong:

- **There is no sound:** `contour remove`, then restart the computer.
- **"It did not work, and all of it was taken back":** the step and the number behind it
  help whoever looks into it.
- **"no sound has gone through it since Windows started":** play something, and ask again.
  If it stays so while you hear the sound, Windows plays without Contour.
- **"it cannot play now":** connect the loudspeakers or the headphones that have Contour,
  and it plays again.
- **"it cannot be heard here", and why:** this output has more channels or another rate
  than Contour can take. The sound plays on without it.

There is no window with knobs. A window is a later item.

## For programmers

- `contour_effect.hpp`: the effect and its knobs. `contour_effect.cpp`: the DLL.
  `turned_down.hpp`: the gain in front, which keeps a turn of a knob below full scale.
- `contour_command.hpp`, `contour_command.cpp`: what the words mean and what is answered,
  without a computer; `contour_install.hpp`, `contour_install.cpp`: the same for `install`
  and `remove`. `contour.cpp`: the program, with this computer.
- `contour_dll.hpp`, `contour_dll.cpp`: the DLL inside the program. `elevation.hpp`,
  `elevation.cpp`: the program starts itself again with an administrator's rights, and
  lets nothing that another program prepared decide what then runs.
- `machine/`: for the virtual machine alone (`tools/winvm/README.md`).
  `quieter_effect.cpp` and `vendor_effect.cpp` are 6 and 3 dB down and nothing else.
  `cut_off.cpp` installs or removes Contour and ends in the middle. `plant.cpp` is a DLL
  that says who loaded it. The last two do nothing on another computer.
- `contour_windows_test.cpp` (13 cases): the DLL against the library bit for bit, still,
  moving and at a loud level, the knobs and what each turns down, a tone at full scale
  while they are turned, the voices at a loud level while they are, the way from one level
  to the other, every corner of them at the rates of sound cards, 5.1, and 10 ms of
  rubbish from a broken program: the output is below full scale again within a tenth of a
  second, and as it would have been, to 1 % of full scale, within 0.6 s.
- `contour_command_test.cpp` (24 cases): each command on outputs of the test, whose
  settings are the DLL's in the engine for tests; the level; the movement in words and
  numbers, and one in the store that Contour never put there; words that are not
  understood; no output, no Contour, its sound card taken out, and a Windows that fails;
  what `install` and `remove` say, ask and refuse, with rights and without; the help,
  which is `contour_help.out`; settings of the earlier knobs, in decibels, which count for
  nothing.
- `contour_program_test.cpp` (2 cases): the finished `contour.exe` lets Windows load no DLL
  at its start that another program could have laid beside it, and carries the effect as it
  was built last. It reads the file. No test here starts the program, which can change the
  computer: `tools/winvm` does, in a virtual machine.
- `contour_effect_bench.cpp`: 10 ms of stereo at 48 and 192 kHz, still, loud, moving,
  after silence, and without the third knob.
- Mutations: `mutations.json`.

What the effect takes of the thread that plays, for 10 ms of stereo (2026-12-27, AMD Ryzen
9 5950X, windows-clang, under the measurement lock at a load of 0.97 to 1.67, not pinned,
the middle of three runs of `contour_effect_bench`):

| µs | 48 kHz | 192 kHz |
|---|---|---|
| still | 9.8 | 40.1 |
| still, at a loud level that has come to rest | 9.9 | 40.1 |
| movement at 1 | 25.9 | 71.4 |
| movement at 1, a beat and 20 s of silence | 25.8 | 73.2 |
| the gain and the enhancer alone | 8.5 | 34.7 |

That is under a hundredth of the 10 ms.

The program ends with 0 when it is done, 1 when it could not do it, and 2 when it did not
understand. It opens an output's settings only when Contour is installed; before that,
`status` reads what the sound card's driver names as its effects, as `install` does.

```sh
tools/check.py test -p windows-clang \
  contour_windows_test,contour_command_test,contour_program_test
```
