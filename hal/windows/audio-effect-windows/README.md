# audio-effect-windows

**Windows has not loaded an effect of this library yet.** All that is said here was tried in
a program of our own that plays the part of Windows' audio engine. How an effect is installed
is not solved here either: decision 0254 says what decides it.

Status: experimental (0.1.0). Windows 11 only. Not reviewed for production use.

Names: target `vtr::audio-effect-windows`, include `<vtr/audio_effect/...>`, namespace
`vtr::audio_effect`: the Windows part of
[`audio-effect`](../../../libraries/media/audio-effect/README.md).

Makes a DLL of an effect, for everything that an output of Windows plays: an audio processing
object (APO). A programmer writes one struct and one line of CMake, and nothing of COM.
[USAGE.md](USAGE.md) shows it in use.

- `vtr_audio_effect(NAME night SOURCES night.cpp)` in CMake makes `night.dll`, which needs
  no other file beside it.
- `settings<Effect>` turns the knobs from another program, by their names in the struct:
  Windows 11 keeps them for each output, and tells the effect of a change.
- `testing::engine` runs the DLL in a test's own process. Nothing is installed and nothing
  sounds. A call to Windows in the audio call ends the test, with the function's name.
- An output that the effect cannot take, with 16 channels for example, plays on without it.
  The effect then shows as off, and Windows' log says why.

API: `vtr/audio_effect/settings.hpp` (`settings`), `vtr/audio_effect/settings_error.hpp`
(`settings_error`), `vtr/audio_effect/testing/engine.hpp` (`engine`, `engine_error`), and the
function of `audio_effect.cmake`. The effect itself is written with `audio-effect`'s
`vtr/audio_effect/effect.hpp`.

Examples: `examples/night.hpp` and `examples/night.cpp` (an effect),
`examples/night_try.cpp` (it is tried), `examples/night_knobs.cpp` (and turned).
`examples/contour-windows` in the repository is Contour.

Untrusted input: `audio_effect_fuzz` of `audio-effect` (the engine's formats and the stored
values are read there)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/audio_effect/settings.hpp`, `include/vtr/audio_effect/settings_error.hpp`: for
  a program with knobs.
- `include/vtr/audio_effect/output.hpp`: the outputs of this computer, and whether an effect
  is installed.
- `src/devices.hpp`, `src/output.cpp`: how these are read.
- `include/vtr/audio_effect/testing/engine.hpp`: for tests.
- `audio_effect.cmake`: `vtr_audio_effect`.
- `src/effect_object.hpp`, `src/effect_object.cpp`: the object that the engine calls.
- `src/exports.cpp`: the class factory, and what the DLL exports.
- `src/media_type.hpp`: formats as the engine asks for them.
- `src/store.hpp`, `src/store.cpp`: Windows' store for the settings; `src/settings.cpp`: the
  same for a program.
- `src/locked_pages.hpp`, `src/locked_pages.cpp`: memory that is not paged out.
- `src/testing_engine.hpp`, `src/testing_engine.cpp`, `src/testing_engine_here.cpp`,
  `src/testing_fakes.hpp`: the engine for tests.
- `src/testing_watch.hpp`, `src/testing_watch.cpp`: what finds a call of Windows in the audio
  call.
- `src/windows.hpp`: Windows' headers, and the little that all of these need.

## Ownership, cancellation, allocation

The engine owns the object through its reference count, and the object holds what the engine
gave it: the output, its store, the log, and events by handles of its own. A format that is
locked takes one block of pages for the effect, locked into memory as the DLL is, and gives
it back when it is unlocked.

The audio call allocates nothing, takes no lock and calls nothing of Windows. The object's
other methods share a lock that the audio call never touches. Settings are read when an
output starts and at each change, on Windows' thread for that.

`settings` holds a reference to the store and nothing else: each call reads or writes there.
It belongs to one thread.

### Errors

No exception leaves the object: its methods answer with an `HRESULT` by decision 0254's
table. An effect whose `effects()` throws plays nothing of itself: the sound passes.

- `settings`: `io_failure` (`settings_error::store`) when Windows gives no access to the
  store; `state_conflict` (`settings_error::no_right`) when this program may not write;
  `std::bad_alloc`. Nothing has changed then.
- `testing::engine`: `invalid_argument` (`engine_error::no_dll`, `no_effect`),
  `state_conflict` (`refused`), `std::bad_alloc`.

A setting that the effect cannot have at this sample rate, or a store that cannot be read, is
a line in the log. The knobs then stay as they were, and strength, on and off still count.

## Limits and frames

Up to 8 channels, 32-bit floats, and the rates of the effect's parts. No coroutines.

## Known hazards

- **Nobody has seen it in Windows' engine.** The order of the calls, the store and the
  notifications are as Microsoft's reference has them.
- **Windows may refuse to lock the memory.** At first a process may lock less than the size of
  this DLL, so the effect raises the smallest working set of the engine's process, and leaves
  it raised. Where Windows refuses that too, the effect runs in memory that could be paged
  out, and says so in the log. In a program of our own it was granted.
- **Off takes effect with the next sound at the latest, but a refused output stays refused.**
  An effect that began with a setting that it cannot have passes the sound on until the
  output starts anew, also when the knob was turned back.
- **An effect without a limiter can be too loud.** What Windows does with samples beyond 1 is
  not known here yet.

## Not supported

- Installing: no INF files, no signature, no program that does it.
- Finding the store of an output from a program: `settings` wants the interface.
- Windows 10's store and its property pages: there an effect plays as it is at first.
- Effects that change the sample rate or the number of channels, or that listen to a
  reference signal.

## Verification

All of it in the `windows-clang` preset, on Windows (decision 0210 item 5).

- `audio_effect_object_test` (28 cases): every method in the engine's order and in wrong
  ones; blocks of 1 to 2,048 frames in one buffer and in two, bit for bit those of the chain;
  silence, tails, time stamps, invalid blocks; stores that fail; the switch; events;
  references; another thread that turns while formats are locked and unlocked.
- `audio_effect_settings_test` (14 cases): what a program stores, and what is refused; the
  same effect in a DLL and in the test's program; the DLL's code, locked while it plays.
- `audio_effect_rude_runs`: an effect that calls Windows for each sample is found out.
- `audio_effect_night_try_runs`, `audio_effect_night_knobs_runs`: the guide's programs.
- Mutations: `tests/mutations.json`.
- **Not tested:** no memory at all (`E_OUTOFMEMORY`), and anything in Windows' own engine.

## Benchmarks

`audio_effect_windows_bench`: not measured yet on a quiet machine.
