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
| strength, as every effect has it | 0 | 1 | 1 |

It delays nothing, takes up to 8 channels at 10,000 to 192,000 frames a second, and treats
the bass channel of 5.1 as the others. More channels pass unchanged. It has no limiter.
It turns all of the sound down first, by as much as the loudest pitch goes up (8.6 dB at
yellow, 12 at orange, 14.9 at red, and 14.9 with the treble at 1), so the deep bass of
music at full scale comes out about as loud as it came in and the voices softer. Music
that is loud at many of the raised pitches at once can still go over full scale, by up to
about 5 dB, or 9 with both knobs at 1; then Windows' own limiter works
(decision 0254 item 10). While a knob moves, the sound can be a little over it too.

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
     bass 0.6, treble 0
     the rest of the sound is 8.6 dB softer, to make room for that
   ```

4. **Turn it while music plays:**

   | you type | it does |
   |---|---|
   | `contour bass 0.8` | more bass than at first; 1 is all there is, and 0 adds none |
   | `contour treble 0.3` | brighter; 1 is much brighter, and 0 leaves the treble as it came |
   | `contour strength 0.5` | mixes the sound as it came with Contour's |
   | `contour off` | the sound as it was, to compare; `contour on` brings Contour back |

5. **Remove it.** Type `contour remove`, or choose Contour under "Installed apps" in
   Windows' settings. Everything of it goes, and what you set too: installed again, it
   begins with bass 0.6. The program itself goes when the computer starts next. Remove it
   while your loudspeakers are connected, or Windows may keep what you set.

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
- `contour_windows_test.cpp` (5 cases): the DLL against the enhancer bit for bit, the
  knobs and what each turns down, every corner of them at the rates of sound cards, 5.1,
  and 10 ms of rubbish from a broken program: the output is below full scale again within
  a tenth of a second, and as it would have been, to 1 % of full scale, within 0.6 s.
- `contour_command_test.cpp` (21 cases): each command on outputs of the test, whose
  settings are the DLL's in the engine for tests; words that are not understood; no
  output, no Contour, its sound card taken out, and a Windows that fails; what `install`
  and `remove` say, ask and refuse, with rights and without; the help, which is
  `contour_help.out`; settings of the earlier knobs, in decibels, which count for nothing.
- `contour_program_test.cpp` (2 cases): the finished `contour.exe` lets Windows load no DLL
  at its start that another program could have laid beside it, and carries the effect as it
  was built last. It reads the file. No test here starts the program, which can change the
  computer: `tools/winvm` does, in a virtual machine.
- Mutations: `mutations.json`.

The program ends with 0 when it is done, 1 when it could not do it, and 2 when it did not
understand. It opens an output's settings only when Contour is installed; before that,
`status` reads what the sound card's driver names as its effects, as `install` does.

```sh
tools/check.py test -p windows-clang \
  contour_windows_test,contour_command_test,contour_program_test
```
