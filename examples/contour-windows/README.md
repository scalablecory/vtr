# Contour for Windows

`contour_effect.dll`: [`contour`](../../libraries/media/contour/README.md) as an effect of a
Windows 11 output, for everything that it plays (decision 0254). **Windows has not loaded it
yet, and nothing here installs it.** It runs in the engine for tests of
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

- `contour_effect.hpp`: the effect and its knobs. `contour_effect.cpp`: the DLL.
- `contour_windows_test.cpp` (4 cases): the DLL against the enhancer bit for bit, the knobs
  in decibels, every corner of them at the rates of sound cards, and 5.1.

```sh
tools/check.py test contour_windows_test -p windows-clang
```
