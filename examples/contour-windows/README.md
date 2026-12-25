# Contour for Windows

`contour_effect.dll`: [`contour`](../../libraries/media/contour/README.md) as an effect of a
Windows 11 output, for everything that it plays (decision 0254), and `contour.exe`, which
turns its knobs. **Windows has not loaded the effect yet, and nothing here installs it.** It
runs in the engine for tests of
[`audio-effect-windows`](../../hal/windows/audio-effect-windows/README.md).

| knob | from | to | at first |
|---|---|---|---|
| bass, dB at 60 Hz | -11.7 | 5.5 | 5 |
| treble, dB at 16 kHz | 0 | 6.4 | 4 |
| hold back loud bass | | | off |
| strength, as every effect has it | 0 | 1 | 1 |

It delays nothing, takes up to 8 channels at 10,000 to 192,000 frames a second, and treats
the bass channel of 5.1 as the others. More channels pass unchanged. It has no limiter: a
loud bass comes out louder than 1, which Windows is to take care of (decision 0254 item 10
says what is not known about that).

## For listeners (a draft)

**You cannot use this yet.** There is no installer, so `contour` finds nothing to set. What
follows is how it is meant to be. The commands were tried with an imitation of Windows' audio
engine only.

Contour gives everything that you hear more bass and more treble: music, films, games. You
need Windows 11, and the changes are for one output, such as your headphones.

1. **Install it.** *Not there yet.*
2. **See what is set:**

   ```text
   > contour status
   Speakers (the default output)
     Contour is on, at strength 1
     bass 5 dB, treble 4 dB, loud bass is not held back
   ```

   Today it says that Contour is not installed on this computer, and lists your outputs.
3. **Turn it while music plays:**

   | you type | it does |
   |---|---|
   | `contour bass 3` | less bass than at first; 0 leaves it alone, below 0 takes some away |
   | `contour treble 2` | less treble than at first |
   | `contour strength 0.5` | less of everything at once |
   | `contour hold on` | holds back the bass where it is loud; `contour hold off` ends that |
   | `contour off` | the sound as it was, to compare; `contour on` brings Contour back |

4. **Another output than the default one:** add a part of its name, in capitals or not:
   `contour bass 3 --output headphones`. If two outputs fit, it changes nothing and lists them.
5. **Remove it.** *Not there yet.* It is written and tested before the installer is.

Each output has its own settings, and Windows is to keep them over a restart.

If something is wrong:

- **"Contour is not installed on this computer":** so it is for everybody, today.
- **"it cannot be heard here", and why:** this output has more channels or another rate than
  Contour can take. The sound plays on without it.
- **It says that it may not write the settings:** whether that happens without administrator
  rights is not known yet.

Also not there, or not known: a window with knobs; whether Windows takes Contour without a
signature from Microsoft; what it does with bass that gets louder than full scale.

## For programmers

- `contour_effect.hpp`: the effect and its knobs. `contour_effect.cpp`: the DLL.
- `contour_command.hpp`, `contour_command.cpp`: what the words mean and what is answered,
  without a computer. `contour.cpp`: the program, with this one.
- `machine/quieter_effect.cpp`, `machine/vendor_effect.cpp`: 6 and 3 dB down and nothing
  else, for the virtual machine that finds out whether Windows loads an effect of ours
  (`tools/winvm/README.md`).
- `contour_windows_test.cpp` (5 cases): the DLL against the enhancer bit for bit, the knobs
  in decibels, every corner of them at the rates of sound cards, 5.1, and 10 ms of rubbish
  from a broken program: the output is below full scale again within a tenth of a second,
  and as it would have been, to 1 % of full scale, within 0.6 s, or 1.5 s with `hold`.
- `contour_command_test.cpp` (10 cases): each command on outputs of the test, whose settings
  are the DLL's in the engine for tests; words that are not understood; no output, no Contour,
  and a Windows that fails. `contour_help.out` is what `contour help` prints.
- Mutations: `mutations.json`.

The program ends with 0 when it is done, 1 when it could not do it, and 2 when it did not
understand. It opens an output's settings only when Contour is installed.

```sh
tools/check.py test contour_windows_test,contour_command_test,contour_runs -p windows-clang
```
