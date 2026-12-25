# An effect in Windows' audio engine: adversarial review

Index: ids `AEW-`. Subject: `audio-effect`, `audio-effect-windows` and Contour's DLL.

Reviewed at 35a4f14a4 by a session that wrote none of it. Nothing was fixed. Windows'
engine was not used: nothing was installed, registered or played. "Confirmed" means that a
probe or a mutant showed it on this PC (`windows-clang`), in a process of its own; "by
reading" that none did. The probe was a scratch program, built as
`audio_effect_object_test` is and not committed, so each finding says how to do it again.
"The interface file" is audioenginebaseapo.idl of the Windows SDK 10.0.22621.0.

Paths without a directory are in `hal/windows/audio-effect-windows/src/`.

## Findings, by severity

## AEW-01 — confirmed: both DLLs have a manifest inside, with which the engine does not load them

`hal/windows/audio-effect-windows/audio_effect.cmake:35`, high.

- Decision 0254 says: "no embedded manifest, or the DLL does not load even when signed".
  The file passes `/MANIFEST:NO` for that. CMake adds its own `/MANIFEST:EMBED` behind it
  on the linker's line, and the last one wins.
- `llvm-readobj-20 --coff-resources` on `night.dll` and on `contour_effect.dll`: one
  resource each, of the type MANIFEST (24), 323 bytes. `ninja -t commands night` shows
  both options.
- By that rule, which is Microsoft's and was not tried, the experiment in the virtual
  machine would fail for this, and it would look like a refused signature.
- Relinked by hand with the second option as `/MANIFEST:NO` too, the DLL has no `.rsrc`.
- **A fix must hold:** no resource of type 24 in what `vtr_audio_effect` makes, whatever
  CMake appends, and a test that reads the finished file, not the options.

## AEW-02 — confirmed: a format that the effect offered crashes the engine once the DLL is gone

`media_type.hpp:24`, `effect_object.cpp:165`, `exports.cpp:51`, high.

- `float_media_type` is an object of the DLL that the engine holds by its reference count,
  but it is not in `alive`. `DllCanUnloadNow` says yes while one is held.
- Order: ask `IsInputFormatSupported` for 32-bit integers (`S_FALSE` and an object),
  release the effect, `DllCanUnloadNow` (`S_OK`), unload, use or release the format. The
  probe ended with an access violation (0xC0000005) at `GetAudioFormat`.
- **A fix must hold:** every object that the DLL hands out counts, from before the caller
  has it until its memory is gone. A test asks `DllCanUnloadNow` while only the format
  lives.

## AEW-03 — confirmed: one wild sample makes Contour roar for seconds

`libraries/media/audio-effect/include/vtr/audio_effect/running.hpp:126`, medium to high.

- The chain makes NaN and infinity to silence, but it takes every finite `float`. The bass
  filters then ring from there. One sample in one channel, then a quiet tone, Contour's
  first settings, 48000 frames a second:

  | the sample | output above full scale for |
  |---|---|
  | 1e4 | 0.05 s |
  | 1e10 | 1.18 s |
  | 3e38 | 7.80 s |

- Without the effect that is one sample. With it the music is buried under a tail beyond
  full scale for as long, and Contour has no limiter (item 10 of the record).
- Such samples come from a program that plays memory it did not write. Whether Windows
  limits a stream before an EFX was not found out.
- **A fix must hold:** after any one block of any bits the output is back at the level of
  what plays within a time that is stated and tested. A bound on what goes in, far above
  music, is enough. It belongs to `audio` or to `running`: the lead's choice.

## AEW-04 — confirmed: the audio thread reads the object from memory that can be paged out

`effect_object.cpp:252`, `exports.cpp:27`, medium.

- `APOProcess` reads its table pointer, `channels_`, `room_` and `late_ticks_` from the
  object, which `new` puts on the heap. The chain and the DLL are locked, the object is
  not: while a format was locked, `QueryWorkingSetEx` gave `Locked` 0 for the object's
  page and 1 for a function of the DLL.
- The interface file asks for it twice ("All APO code and data that is used in the
  processing path must be non-paged"), and the record's table says that `APOProcess`
  touches no memory that may be paged out. Under memory pressure, after a pause, the call
  waits for a disk.
- **A fix must hold:** every byte that the audio call reads or writes is locked from
  `LockForProcess` to `UnlockForProcess`, the object included, and a test asks Windows for
  the page of each.

## AEW-05 — confirmed: calls into Windows are made with the object's lock held

`effect_object.cpp:399`, `:110`, `:58`, medium. The effect of it in Windows' engine is by
reading.

- `reload` opens and reads the store, `Initialize` asks for the log, the output and the
  store, and every log line is written, all under `lock_`, which is not recursive.
- **Others wait.** With a store that took 1.5 s, `UnlockForProcess` on another thread
  waited 1.3 s for it. `GetLatency`, `LockForProcess` and the lists wait in the same way:
  an output does not start or stop for as long.
- **Itself.** A store that called `GetEffectsList` from within `GetValue` on the same
  thread never came back. `SetAudioSystemEffectState` avoids this for writing, and says
  why ("Windows may tell of the change at once"); the reading side does not.
- No case was found in which Windows' own store calls back on the thread that reads. A
  store that is served by another process can take long.
- **A fix must hold:** no call through an interface of the engine's while `lock_` is held;
  the newest read wins when two overlap; and the object stays whole for a notification
  that runs during `UnlockForProcess`.

## AEW-06 — confirmed: the effect can stay off while the store says on

`effect_object.cpp:355-369`, medium.

- `SetAudioSystemEffectState` commits, and only then takes the lock and sets `now_.on` to
  its own value. A program that writes the other value in between, with its notification
  handled, is overwritten in the object and not in the store.
- Order: switch off, commit; a program saves on, `HandleNotification`; the switch sets
  off. The probe ended with on in the store and off in the effect. It stays so until the
  next change.
- **A fix must hold:** after the last writer returned and the last notification was
  handled, the effect is what the store says, in every order.

## AEW-07 — confirmed: a change between `Initialize` and the registration is lost

`effect_object.cpp:123`, `:414`, `:177`, medium.

- The settings are read in `Initialize`. Windows can tell of changes only after it has
  asked `GetApoNotificationRegistrationInfo`. Nothing reads the store again,
  `LockForProcess` neither.
- Order: `Initialize`, a program turns the effect off, the registration, `LockForProcess`.
  The effect plays, and shows as on, until the next change of any setting.
- **A fix must hold:** what is stored before the registration returns, or before the lock,
  is what plays from the first sample.

## AEW-08 — confirmed: a knob that one rate refused is forgotten at the next rate

`effect_object.cpp:385-392`, `:200`, low to medium.

- When the chain refuses the stored knobs, `now_` keeps the old ones, and `LockForProcess`
  begins with `now_`, not with the store. A high-pass knob was set to 30000 Hz at 48000
  (refused, rightly), then the output was locked at 96000, where it is legal: the object
  that lived played the old knob (0 dB at 1000 Hz), a new object played the stored one
  (-66 dB).
- Contour's knobs are taken at each of its rates, so it is not hit. Any effect with a
  pitch is.
- **A fix must hold:** what plays depends on the store and the format, not on what the
  object lived through.

## AEW-09 — confirmed: more frames than were agreed are written behind the buffer

`effect_object.cpp:269-276`, low to medium: only an engine that breaks its own rule does
it.

- `LockForProcess` compares the two `u32MaxFrameCount` and forgets them. `APOProcess`
  takes `u32ValidFrameCount` as it is. Locked with 480 and given 960 frames into a second
  buffer, it wrote 480 frames beyond the end, with 2 channels and with 16.
- The header of the structure says that the count "must be less than or equal to" the
  maximum. The guard is one comparison, and the price without it is the sound of the whole
  machine.
- **A fix must hold:** never more than the locked maximum is read, written or reported.

## AEW-10 — confirmed: the watch does not see every call to Windows

`testing_watch.hpp:3-4`, `testing_engine.cpp:125`, medium, as it is evidence for the main
claim.

- It replaces the DLL's imports. A call through an interface that the engine gave is none:
  a mutant that wrote to Windows' log in each block ran 72 blocks of `contour_effect.dll`
  with the watch armed. Only a count of log lines in one Contour case noticed.
- By reading, it also misses functions found by `GetProcAddress` (the C++ library in the
  DLL imports that one), direct system calls, a lock that spins, and a page that is not
  there.
- `engine::process` always gives one buffer, a valid or silent block and no time stamp.
  The paths for two buffers, an invalid block and `ACP2` are never watched, and
  `audio_effect_object_test`, which has them, has no watch.
- **A fix must hold:** the watch covers each path of `APOProcess`, the interfaces that the
  test host hands out end the test when they are called in the audio call, and the
  comments claim no more than that.

## AEW-11 — confirmed: three mutants of the audio call and its memory survive all tests

Run against `audio_effect_object_test`, `audio_effect_settings_test`,
`contour_windows_test` and `audio_effect_night_try_runs`:

| in | from, to | verdict |
|---|---|---|
| `effect_object.cpp` | `Sleep(0)` before the `memcpy` of two buffers | survived |
| `effect_object.cpp` | `lock_` taken in the branch for `BUFFER_INVALID` | survived |
| `locked_pages.hpp` | `locked_pages` no longer calls `lock_pages` | survived |
| `effect_object.cpp` | `UnlockForProcess` without `lock_` | killed |

So nothing shows that the chain's own memory is locked. The existing test asks for one
page of the DLL's code. **A fix must hold:** these three are killed and in
`tests/mutations.json`.

## AEW-12 — confirmed: `Reset` leaves the tail of the old sound

`effect_object.hpp:44`, low.

- The interface file: "Resets the APO to its initial state." The method does nothing, and
  says that a new lock makes a new chain. Nothing in the interface file says that the
  engine unlocks before it. After a loud block, `Reset`, and a block of zeros, the output
  peaked at 0.49.
- **A fix must hold:** after `Reset` the object plays as after a new lock, also when it is
  called while a format is locked; or the record says why it must not.

## AEW-13 — confirmed: a switch that cannot be switched answers `S_OK`

`effect_object.cpp:346`, low.

- With 16 channels the effect shows `canSetState` false. `SetAudioSystemEffectState` still
  writes the store and answers `S_OK`, while what Windows shows stays off. Asked for on,
  it says that it is done and it is not.
- Every value of the state but `ON` is taken for off.
- **A fix must hold:** the answer agrees with `canSetState`, whichever way is chosen.

## AEW-14 — confirmed: a time stamp of 0 wraps to nearly 2^64

`effect_object.cpp:262`, low. Whether the engine ever gives 0 is not known.

- `u64QPCTime - late_ticks_` wraps: 0 became 18446744073709533283 with a limiter's delay.
  Contour has no delay, so it is not hit.
- **A fix must hold:** a stamp smaller than the delay does not wrap.

## AEW-15 — by reading: two sides of integers are refused, not answered with float32

`effect_object.cpp:155-159`, low to medium.

- Asked with the other side, both 32-bit integers, the answer is
  `APOERR_FORMAT_NOT_SUPPORTED`. The interface file allows `S_FALSE` and a format for a
  pair that is not supported. Item 7 of the record promises that answer, and says why a
  refusal is dear: at ten, Windows switches all effects of the output off. The existing
  test asserts a refusal for an integer other side.
- **A fix must hold:** float32 is offered whenever it would be taken, or the record says
  for which pairs it is not.

## AEW-16 — by reading: smaller hazards

- **No memory at a notification** (`effect_object.cpp:399-411`): the change is lost, "off"
  included, and nothing tries again. `turn` allocates a whole chain on the heap to try it,
  and "off" needs none of that.
- **The last instructions of the DLL** (`effect_object.cpp:28-31`): `--alive` comes before
  the members are released and before `Release` returns. A `DllCanUnloadNow` and an
  unloading in that moment take the code away. COM's own delay makes it unlikely.
- **Locks of others** (`locked_pages.cpp:50-54`): Windows does not count locks of pages,
  as the file says. If the engine itself locks the pages of its effects, the last unlock
  takes that lock away too.
- **The raise of the working set** (`locked_pages.cpp:27-35`) is a read and a write. Two
  DLLs at once can lose one of the two, as the comment says. Where locking still fails
  after a raise, the raise stays, and the next lock raises again. Neither was seen in
  2,000 rounds.

## Checked and found sound

- **References:** aggregated and alone, in both orders, with a failed `CreateInstance`,
  and the output's reference in the registration. A constructor that throws leaves `alive`
  right.
- **`newest.hpp`:** each side takes a slot with an acquire of the exchange that gave it,
  and gives it with a release, so it holds on Arm too. The relaxed load decides only
  whether to exchange. Slots are places and not pointers, and each is owned by one side:
  ABA does no harm.
- **The audio thread and `lock_`:** it never takes it. `lock_` and `users_lock` are always
  taken in this order.
- **Formats:** a structure is read to 18 bytes, and to 40 only where it says so. A wrong
  block size, valid bits, an unknown kind, no rate and too many channels are refused or
  not float.
- **Numbers:** NaN, infinity and denormals in the sound give finite samples at the same
  time a block (11 to 13 µs), in a silent tail too. Stored NaN and infinity end at a stop
  or default.
- **Zero frames, silent and invalid blocks**, and a buffer that is read and written at
  once.
- **Locked memory over time:** two DLLs and three objects over 2,000 rounds: the smallest
  working set went from 200 KB to 600 KB in the first and stayed. Two threads for 1,000
  rounds each: no change and no line in the log.
- **Unloading:** 300 loads with work on another thread left no handle (81 and 81) and no
  memory. The DLL starts no thread, and imports kernel32 and ole32 only.
- **Exceptions:** each method is `noexcept`, and what can throw is in `guarded`.

## The close-out questions

1. **Unwritten contracts.** The engine must keep the frame count within the maximum
   (AEW-09). A store must not call back while it is read (AEW-05). `drop` says "with
   `lock_` held", and the destructor calls it without.
2. **Contracts without cases.** That the chain's memory and the object are locked; that an
   offered format counts for `DllCanUnloadNow`; that the DLL has no manifest; `Reset` with
   a tail; the watch with two buffers.
3. **Callers that repeat an old belief.** For AEW-10: the README ("calls nothing of
   Windows", "A call to Windows in the audio call ends the test"), engine.hpp and the
   record's Evidence. For AEW-04: the record's item 6 and its table, and the ticked line
   on pageable memory in `plan/phase-13d-audio.md`.
4. **Rows that cite a dispatcher.** None: there is no matrix for these interfaces.
5. **Comments checked and found wrong.**

   | path:line | says | code does |
   |---|---|---|
   | `audio_effect.cmake:31` | the DLL has no manifest inside | it has one (AEW-01) |
   | `testing_watch.hpp:3` | all that allocates, locks or waits goes through the table | AEW-10 |
   | `effect_object.hpp:44` | a new lock makes a new chain | true, but `Reset` may come without one |
   | `include/vtr/audio_effect/testing/engine.hpp:5` | `engine.start(audio::stereo(48000))` | does not compile: `start` wants an `audio::form` |
   | `effect_object.hpp:115` | `drop` is called with `lock_` held | not by the destructor |

   The interface file wants the format "left untouched" on a failure; the code sets it to null,
   and a test asserts that. It is COM's general rule and does no harm. Checked and found
   correct: the comments of `newest.hpp`, `running.hpp`, `wave_format.hpp`, `store.hpp`.

## What was read, and what was not

- **Read in full:** every header and source of the two components and of the example,
  their mutation lists, the object's and the settings' tests, the running and threads
  tests, the fuzz target, the record, `chain.hpp`, `limiter.hpp`, `enhancer.hpp`, and the
  comments of the two interface files and of AudioAPOTypes.h.
- **Not read:** both USAGE.md, the benchmarks, the examples' sources,
  `audio_effect_knobs_test` and `audio_effect_wave_format_test`.
- **Not run:** the components' own mutation lists (estimated at 9 to 24 minutes), the fuzz
  target, ThreadSanitizer, an Arm build, a run without memory. The four Windows tests
  passed.

## For the lead

- `plan/phase-13d-audio.md`, "The adapter, in our own process": not done while AEW-01, 02
  and 04 are open. Its line on pageable memory is not met.
- The same file's "Tests that need no installed driver": `partial` until AEW-10 and
  AEW-11.
- AEW-01 to AEW-07 and AEW-09 before the first try in a virtual machine: a failure there
  would be laid to Windows.
