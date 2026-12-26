# Contour for Windows

`contour.exe` puts [`contour`](../../libraries/media/contour/README.md) onto an output of
Windows 11, for what programs play there (decision 0254), turns its knobs, and takes it
away again. The effect itself is `contour_effect.dll`, which `contour.exe` carries inside.

**It has run in a virtual machine only**, where it was installed, heard, turned and
removed (`tools/winvm/README.md`). It has not run on a real computer, and nobody has
listened to it. Its tests run in the engine of
[`audio-effect-windows`](../../hal/windows/audio-effect-windows/README.md).

| knob | from | to | at first |
|---|---|---|---|
| bass, dB at 60 Hz | -11.7 | 5.5 | 5 |
| treble, dB at 16 kHz | 0 | 6.4 | 4 |
| hold back loud bass | | | off |
| strength, as every effect has it | 0 | 1 | 1 |

It delays nothing, takes up to 8 channels at 10,000 to 192,000 frames a second, and treats
the bass channel of 5.1 as the others. More channels pass unchanged. It has no limiter:
Windows keeps a loud bass at full scale, so what is at full scale already gets no more
bass (decision 0254 item 10).

## For listeners

Contour gives what you hear more bass and more treble: music, films, games. You need
Windows 11, and it is for one output at a time, such as your loudspeakers: one of a sound
card or a USB device, not of Bluetooth.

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
     bass 5 dB, treble 4 dB, loud bass is not held back
   ```

4. **Turn it while music plays:**

   | you type | it does |
   |---|---|
   | `contour bass 3` | less bass than at first; 0 leaves it alone, below 0 takes some away |
   | `contour treble 2` | less treble than at first |
   | `contour strength 0.5` | less of everything at once |
   | `contour hold on` | holds back the bass where it is loud; `contour hold off` ends that |
   | `contour off` | the sound as it was, to compare; `contour on` brings Contour back |

5. **Remove it.** Type `contour remove`, or choose Contour under "Installed apps" in
   Windows' settings. Everything of it goes. The program itself goes when the computer
   starts next.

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
  knobs in decibels, every corner of them at the rates of sound cards, 5.1, and 10 ms of
  rubbish from a broken program: the output is below full scale again within a tenth of a
  second, and as it would have been, to 1 % of full scale, within 0.6 s, or 1.5 s with
  `hold`.
- `contour_command_test.cpp` (19 cases): each command on outputs of the test, whose
  settings are the DLL's in the engine for tests; words that are not understood; no
  output, no Contour, its sound card taken out, and a Windows that fails; what `install`
  and `remove` say, ask and refuse, with rights and without. `contour_help.out` is what
  `contour help` prints.
- `contour_program_test.cpp` (2 cases): the finished `contour.exe` lets Windows load no DLL
  at its start that another program could have laid beside it, and carries the effect as it
  was built last.
- Mutations: `mutations.json`.

The program ends with 0 when it is done, 1 when it could not do it, and 2 when it did not
understand. It opens an output's settings only when Contour is installed; before that,
`status` reads what the sound card's driver names as its effects, as `install` does.

```sh
tools/check.py test -p windows-clang \
  contour_windows_test,contour_command_test,contour_program_test,contour_runs
```
