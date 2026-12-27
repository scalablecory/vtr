# audio-effect-windows

**Not on a real computer yet.** One Windows 11, in a virtual machine, has installed
effects of this library, played through them and removed them again (decision 0254 has the
results). Nobody has listened to one.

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
- An effect that leaves room by itself (`audio::with_room`) says how much when a program
  asks it with `settings::ask_room()`, and Windows keeps for it how much the last hour of
  sound needed (`settings::needed()`). The next sound then begins with that, also after a
  restart.
- `default_output()` and `outputs()` name the outputs of the computer, for `settings`, and
  `installed<Effect>()` says whether Windows knows the effect at all.
- `installation` puts the effect onto an output and takes it away again: the driver
  package, its signature, the output's volume, the entry under "Installed apps". It says
  that the effect is on when it has run in Windows' audio engine, and else takes all of it
  back.
- `testing::engine` runs the DLL in a test's own process. Nothing is installed and nothing
  sounds. In the audio call, a function that the DLL imports from Windows, or a method of an
  object that the engine gave it, ends the test with its name.
- An output that the effect cannot take, with 16 channels for example, plays on without it.
  The effect then shows as off, and Windows' log says why.

API: `vtr/audio_effect/settings.hpp` (`settings`), `vtr/audio_effect/settings_error.hpp`
(`settings_error`), `vtr/audio_effect/output.hpp` (`output`, `outputs`, `default_output`,
`installed`, `output_error`), `vtr/audio_effect/installation.hpp` (`installation`,
`package`, `package_of`, `install_step`, `install_end`, `install_look`),
`vtr/audio_effect/install_error.hpp` (`install_error`),
`vtr/audio_effect/testing/engine.hpp` (`engine`, `engine_error`), and the function of
`audio_effect.cmake`. The effect itself is written with `audio-effect`'s
`vtr/audio_effect/effect.hpp`.

Examples: `examples/night.hpp` and `examples/night.cpp` (an effect),
`examples/night_try.cpp` (it is tried) and `examples/night_knobs.cpp` (turned).
`tests/audio_effect_windows_night_install.cpp` installs it; no test runs that, since it
changes the computer.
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
- `include/vtr/audio_effect/installation.hpp`,
  `include/vtr/audio_effect/install_error.hpp`, `src/installation.cpp`: who may install an
  effect, and where.
- `src/install_steps.hpp`, `src/install_steps.cpp`: the order of the steps, and what is
  taken back when one fails, without a computer. `src/effect_keys.hpp`,
  `src/effect_keys.cpp`: what changes in the keys of a sound card.
  `src/driver_package.hpp`, `src/driver_package.cpp`: the texts of the INF files and of
  the script that signs them.
- `src/this_computer.hpp`, `src/this_computer_files.cpp`, `src/this_computer_signing.cpp`,
  `src/this_computer_drivers.cpp`, `src/this_computer_sound.cpp`: each step by Windows'
  calls. `src/audio_service.hpp`, `src/audio_service.cpp`: Windows' audio service, stopped
  while the card begins anew.
- `include/vtr/audio_effect/testing/engine.hpp`: for tests.
- `audio_effect.cmake`: `vtr_audio_effect`, and `vtr_carries_effect` for a program that has
  the DLL inside.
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
locked takes one block of pages for the effect and gives it back when it is unlocked.
Meanwhile these pages, the object's own page and the DLL are locked into memory: that is all
that the audio call reads, but for the engine's buffers.

The audio call allocates nothing, takes no lock and calls nothing of Windows. The object's
other methods share a lock that the audio call never touches, and that none of them holds
while it calls the store, the output or the log. Settings are read when the object is
initialized, when Windows asks which changes it wants to hear of, when a format is locked and
at each change. Of two reads that overlap, the one that began last counts.

The effect has no thread of its own. How much room it leaves goes from the audio call to its
other methods by atomics. A program that asks writes the time of its question into the part
of the store that Windows forgets with a restart; Windows tells the effect, on its thread for
that, and the effect writes its numbers there, and then the time of the question that they
answer. So an answer to an earlier question is never taken for one, and each of up to 8
sounds on the computer has a place of its own. What the sound needed is written once, one
number, when a format is unlocked and only if it differs from the stored one. If that fails,
the log has a line, and the next sound begins with the number before.

`settings` holds a reference to the store and nothing else: each call reads or writes there.
It belongs to one thread. `ask_room` alone waits: 0.05 s after the first answer, for others,
and at most about 0.4 s when none comes.

`installation` keeps a view of the DLL's bytes, which must outlive it, and allocates from
the heap. What it did is written down in the registry (`HKLM\SOFTWARE\vtr\<name>`) before
it is done, so any later `installation` of the same effect can remove it, whatever became
of the first program. `install` and `remove` have no cancellation: each step ends by
itself, and the longest, the signing, is ended after three minutes.

### Errors

No exception leaves the object: its methods answer with an `HRESULT` by decision 0254's
table. An effect whose `effects()` throws plays nothing of itself: the sound passes.

- `settings`: `io_failure` (`settings_error::store`) when Windows gives no access to the
  store; `state_conflict` (`settings_error::no_right`) when this program may not write;
  `std::bad_alloc`. Nothing has changed then.
- `outputs`, `default_output`, `installed`, and `settings` of an output: `io_failure`
  (`output_error::untold`) when Windows does not answer; `std::bad_alloc`. Also
  `state_conflict`: from `default_output` when nothing is connected (`none`), and from
  `settings` when the output has gone (`gone`) or Windows does not know the effect
  (`not_installed`). An installed effect that is not on this output is `state_conflict`
  (`settings_error::elsewhere`).
- `installation`: `state_conflict` for what it refuses before anything has changed: every
  `install_error` up to `busy`. `io_failure` when it had begun: `windows` and `not_heard`,
  and all was taken back; `left_over`, and `remove` can be tried again, best after a
  restart. The constructor: `invalid_argument` for a version or a name that Windows cannot
  write down.
- `testing::engine`: `invalid_argument` (`engine_error::no_dll`, `no_effect`, `manifest`),
  `state_conflict` (`refused`), `std::bad_alloc`.

A setting that the effect cannot have at this sample rate, or a store that cannot be read, is
a line in the log. The knobs then stay as they were, and strength, on and off still count.

## Limits and frames

Up to 8 channels, 32-bit floats, and the rates of the effect's parts. No coroutines.

## Known hazards

- **Little was seen in Windows' engine.** One build of Windows 11 (26300), emulated sound
  cards, tones, and one hour of sound at most. Other Windows, real cards, sleep and a
  change of the format are not tried.
- **The knobs need keys that the installation makes.** Windows opens a store only if the
  INF file has declared one for the effect (`FX\0\{id}` with `Default`, `User` and
  `Volatile`), as `installation` does. Without it `settings` throws `elsewhere`, and the
  effect plays as it is at first.
- **The computer trusts a certificate for some seconds.** Windows wants the driver package
  signed, so `install` makes a certificate, uses it, deletes its key, and has the computer
  trust it until the package is in. If the power goes in these seconds, it stays trusted
  until `install` or `remove` runs next, or until its end, a day after it was made. Its
  key was gone before the trust began.
- **An installation is for a model of sound card.** A second card of the same model gets
  the effect too, and its volume is not set back: Windows gives it one of its own.
  Bluetooth and virtual outputs are refused.
- **An output that is unplugged may keep the settings.** `remove` has Windows forget what
  a listener set, on every output whose store opens. An output that refuses is passed
  over, and an effect that is installed there again begins with the old settings. The one
  output that was tried, a USB card taken out in the virtual machine, kept nothing.
- **The program that installs may run from a folder that others can write to.**
  `installation` reads nothing from there and nothing that the environment names. But
  Windows loads DLLs from beside a program before its first line runs: one that takes
  `ncrypt.dll` at its start, which this library brings, runs a planted `ntasn1.dll` with
  an administrator's rights. Such a program has to load these DLLs later, behind
  `SetDefaultDllDirectories`, as `examples/contour-windows/CMakeLists.txt` does. No
  program can know whether it was itself exchanged before Windows asked for the rights.
- **All sound stops while the card begins anew.** Windows' audio service is stopped for
  it, for about two seconds, since a card that plays cannot begin anew without a restart
  of the computer. A program that played may stay silent until it is closed and opened
  again; a new one plays at once. If the installing program is
  killed in these seconds, sound is back after `install`, `remove` or the next start.
- **Windows may refuse to lock the memory.** At first a process may lock less than the size of
  this DLL, so the effect raises the smallest working set of the engine's process, and leaves
  it raised. Where Windows refuses that too, the effect runs in memory that could be paged
  out, and says so in the log. In a program of our own it was granted.
- **Off takes effect with the next sound at the latest, but a refused output stays
  refused.** An effect that began with a setting that it cannot have passes the sound on
  until the output starts anew, also when the knob was turned back.
- **An effect without a limiter is limited by Windows.** A steady 60 Hz tone that the effect
  made 5 dB too loud came out as without the effect: as loud, and as clean. That was so with
  the volume turned down too, where the sound card does the volume: a boost of loud sound is
  then not heard. How the limiter treats music was not measured.
- **`Reset` keeps the tail.** Windows may call it to begin anew without a new format. What
  still sounds in the filters is then heard. The interface lets the effect choose, and to
  clear the chain there would race with the audio call.
- **What a sound needed is lost if it never ends.** The number is written when Windows ends
  the sound's format. If the computer is switched off while it plays, the next sound begins
  with the number from before.
- **A change can come too early to be heard of.** What is stored after the effect has said
  which changes it wants, and before Windows has set that up, plays from the next change or
  the next start on.
- **Without memory, a change is lost.** The sound goes on as it was until the next change or
  the next start. Strength, on and off need no memory for a new chain, but the store's answer
  may.
- **Locked pages are not counted by Windows.** When the last output stops, the DLL's pages
  are unlocked, also if the engine had locked them itself. Two effects of different DLLs that
  raise the working set at the same moment can lose one of the raises, and a raise stays where
  locking still failed; the log then says that memory may be paged out.
- **A DLL that Windows unloads at once.** `DllCanUnloadNow` says yes when the last object has
  gone, and the last instructions of its `Release` may then still run. COM waits before it
  unloads; an engine that does not would crash there.
- **The test's engine does not see everything.** Not a function that the DLL found by
  `GetProcAddress`, a direct system call, a lock that spins, or a page that is read from the
  disk.

## Not supported

- An effect on two outputs of a computer at a time, on every output, or on a microphone.
- A signature that other computers trust already, which handing an effect to others takes
  (decision 0254, risk 1). Smart App Control is refused for the same reason.
- Windows 10's store and its property pages: there an effect plays as it is at first.
- Effects that change the sample rate or the number of channels, or that listen to a
  reference signal.

## Verification

All of it in the `windows-clang` preset, on Windows (decision 0210 item 5).

- `audio_effect_install_test` (14 cases): the changes in a card's keys, beside a maker's
  and back; the texts of the packages; the steps, failed and cut off at every place,
  against a computer of the test. It changes nothing.
- `audio_effect_object_test` (40 cases): every method in the engine's order and in wrong
  ones, with other calls in between; blocks bit for bit as the chain makes them; what is
  locked in memory. Audio calls are watched, but where another thread turns knobs.
- `audio_effect_settings_test` (16 cases): what a program stores; the DLL's code, locked
  while it plays; no manifest in the finished DLL.
- `audio_effect_room_test` (12 cases): questions about the room and their answers, by none,
  one or several sounds, also while an effect ends; what a sound needed, kept for the next.
- `audio_effect_output_test` (10 cases): the outputs of this computer, only read; the
  settings forgotten, on outputs of the test.
- `audio_effect_rude_runs`, `audio_effect_rude_log_runs`: calls that the watch finds.
- `audio_effect_night_try_runs`, `audio_effect_night_knobs_runs`: the guide's programs.
  `audio_effect_night_install` is compiled only; `contour.exe` makes the same calls.
- Mutations: `tests/mutations.json`.
- In Windows itself: `tools/winvm/` installs effects in a virtual machine, by hand-made
  files and by `installation`, and measures what is played. It is run by hand; decision
  0254 has the results of 2026-12-25.
- **Not tested:** no memory at all (`E_OUTOFMEMORY`), and a real computer.

## Benchmarks

`audio_effect_windows_bench`, a high-pass and a gain on 10 ms of stereo at 48 kHz:
2026-12-25, AMD Ryzen 9 5950X, windows-clang (clang 20, optimized), not pinned, under the
measurement lock at a 1-minute load of 0.98, one run (the median of its 5):

| | µs |
|---|---|
| 10 ms of sound by the chain alone | 3.41 |
| the same through the object, as the engine calls it | 3.71 |
| a format locked and unlocked | 18.65 |
| a knob saved, read again and told | 0.41 |

The store is the test host's: Windows' own is not measured.
