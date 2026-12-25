# audio-effect-windows: your own effect for everything that Windows plays

It is late, the film whispers and then explodes, and the neighbours sleep. You want one
effect for everything: the browser, the player, the game. In Windows that is a DLL which its
audio engine loads, and writing one means COM, seven interfaces, and a thread that must not
wait. Here you write only the effect.

**You cannot install it with this library yet, and Windows has never loaded one of its
DLLs.** You can write an effect, make the DLL, and try it in a program of your own, as below.
Still open are how a DLL gets onto an output, and the signature that Windows wants on it.
**For an effect on your PC tonight, take Equalizer APO**, which installs itself. **For the
sound of your own program** you need no DLL: [`audio`](../../../libraries/media/audio/USAGE.md)
changes it before it is played.

## A first program

The source of the DLL has two lines:

<!-- example: examples/night.cpp -->
```cpp
// night.dll: the effect of night.hpp for Windows' audio engine.
#include "night.hpp"

VTR_AUDIO_EFFECT(night)
```

The effect itself is a struct whose fields are its knobs, and `effects()` is an ordinary
chain of [`audio`](../../../libraries/media/audio/USAGE.md): take out the deepest bass, hold
back what is loud, and let nothing beyond the end.

<!-- example: examples/night.hpp -->
```cpp
// Films at night: loud scenes softer, and less bass for the neighbours.
#pragma once
#include <vtr/audio/limiter.hpp>
#include <vtr/audio_effect/effect.hpp>

struct night {
  static constexpr vtr::audio_effect::about about{
      .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", // make a new one: uuidgen
      .name = "Night",
      .maker = "Example"};
  double hold = 12; // decibels
  bool less_bass = true;
  static constexpr auto knobs =
      vtr::audio_effect::knobs(&night::hold, "hold", 0, 24, &night::less_bass, "less-bass");

  auto effects() const {
    namespace audio = vtr::audio;
    return std::tuple{audio::high_pass(audio::hertz(less_bass ? 80 : 20)),
                      audio::compressor{.threshold = audio::decibels(-10 - hold), .ratio = 4},
                      audio::limiter{.ceiling = audio::decibels(-1)}};
  }
};
```

In CMake, `vtr_audio_effect(NAME night SOURCES night.cpp VERSION 1.0)` after
`vtr_require(audio-effect-windows)` makes `night.dll` of it, which needs no other file.

Now try it. `testing::engine` loads the DLL and calls it as Windows would. Nothing is
installed, and nothing sounds.

<!-- example: examples/night_try.cpp -->
```cpp
// Tries night.dll in this process, as Windows' audio engine would use it: nothing is installed,
// and nothing sounds.
#include "night.hpp"

#include "loud_scene.hpp"
#include <cstdio>
#include <vtr/audio_effect/testing/engine.hpp>

int main() {
  vtr::audio_effect::testing::engine engine("night.dll", night::about.id);
  engine.start({.rate = 48000, .channels = 2});
  std::printf("a loud scene:      %5.1f dB, %.1f ms late\n", loud_scene(engine), engine.delay_ms());

  engine.start({.rate = 48000, .channels = 16});
  std::printf("with 16 channels:  %s\n", engine.shown_on() ? "on" : "off, and the sound passes");
}
```

<!-- output: examples/night_try.out -->
```text
a loud scene:      -16.7 dB, 1.8 ms late
with 16 channels:  off, and the sound passes
```

`loud_scene` plays a second of a loud tone through the engine and measures the end. An output
that the effect cannot take plays on without it, and shows it as off.

Link `vtr::audio-effect-windows` for the engine.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Turn the knobs while it plays

A program with a window turns them from outside, by their names in the struct:

<!-- example: examples/night_knobs.cpp#knobs -->
```cpp
vtr::audio_effect::settings<night> settings(engine.store());
night now = settings.load();
now.hold = 18;
settings.save(now);
std::printf("held more:       %5.1f dB\n", loud_scene(engine));

settings.set_strength(0.5);
std::printf("half as strong:  %5.1f dB\n", loud_scene(engine));

engine.switch_to(false); // as a listener does it in Windows' settings
std::printf("off:             %5.1f dB, stored as %s\n", loud_scene(engine),
            settings.is_on() ? "on" : "off");
settings.turn_on();
std::printf("on again:        %5.1f dB\n", loud_scene(engine));
```

<!-- output: examples/night_knobs.out -->
```text
held more:       -21.2 dB
half as strong:   -6.1 dB
off:              -0.9 dB, stored as off
on again:         -6.1 dB
```

- **Windows 11 keeps the settings for each output.** Here the engine keeps them. A program
  for listeners has `vtr::audio_effect::default_output()` in place of `engine.store()`, or
  one of `outputs()`, from `<vtr/audio_effect/output.hpp>`. `settings` throws until the
  effect is installed, which nothing here does yet: ask `installed<night>()` first.
- **Strength goes from 0, the sound as it came, to 1.** Off and on again, it is as strong as
  it was.

## When it goes wrong

- **Your effect throws, or cannot have a setting:** the sound goes on without it, or with the
  old setting. The reason is in Windows' log for effects, and in `engine.log()`.
- **`settings` throws `state_conflict`:** this program may not write there. **`io_failure`:**
  Windows gives no access to the settings of this output. Nothing has changed in either case.
- **A knob has a strange value after an update:** Windows stores a knob by its place in the
  list, not by its name. Add new ones at the end, and take none away.
- **Two effects share their settings:** they have one `id`. `uuidgen` makes a new one.

## Testing your program

`testing::engine` is the test, as above. It also watches: an effect that calls Windows while
it plays, to get memory or to wait for a lock, ends the test with a sentence such as "the
audio call must not call Windows, and it called HeapAlloc". Switch that off with
`engine.watch(false)` for blocks during which another thread turns the knobs.

`engine.object()` is the object itself, for a test that asks its interfaces.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

An effect can be written and tried. It cannot be used in Windows yet, and whether Windows
takes it as it is we have not seen.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Windows has not loaded an effect of this library yet" breaks 4: it is what a user wants
  the DLL for. Wanted: a run in Windows' own engine.
- "Installing: no INF files, no signature, no program that does it" breaks 4: a DLL alone
  does nothing. Wanted: one command that installs it, and one that removes it.
- "**Not tested:** no memory at all (`E_OUTOFMEMORY`), the store of a real output" breaks
  3: a program with knobs has only opened the engine's. Wanted: `examples/night_knobs.cpp`
  with `default_output()`, run where the effect is installed, without administrator
  rights.
