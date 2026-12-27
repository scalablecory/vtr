# 0254: An effect for everything that a Windows output plays

- Status: proposed
- Date: 2026-12-25
- Phase: 13d (section 6)
- Governs: `examples/contour-windows/`, `hal/windows/audio-effect-windows/`,
  `libraries/media/audio-effect/`, `tools/winvm/`

## Context

The owner (2026-12-25):

> add to the plan: the contour library as an EFX CAPX APO

> it can likely be worked on independently. lets start a background task working on it
> right now.

The rest is Claude's reading. Windows' audio engine loads COM objects from DLLs, audio
processing objects (APOs), and hands them the sound of an output block by block. An
endpoint effect (EFX) gets the finished mix of one output. CAPX is what Windows 11 (build
22000) added: stores for settings, notifications and logging.

| who | wants | gets |
|---|---|---|
| a listener | Contour on all that one output plays; knobs that turn while music plays; off; gone without a trace | a program `contour` with `install`, `bass 5`, `off`, `remove` |
| a programmer | the same for an effect of their own, in a page | a struct, one line, and one CMake call (item 14) |
| the owner, earlier (2026-12-10) | "it should not perform any of its allocation"; "work for audio samples that are float32"; separate shippable parts | the audio thread allocates nothing; float32 only; the adapter knows no Contour |
| the owner (2026-12-10) | "rather than use 32 levels, i want a floating point 0.0 to 1.0 on the strength. i also want it to be parametric with any number of knobs rather than having just a bass and trebble knob." | every effect has a strength from 0.0 to 1.0 that is stored and turns while it plays (item 13), and as many knobs as its struct names (item 14) |

"No source" below means that it was looked for on 2026-12-25 and not found. "General
knowledge" means that nobody looked it up. The prototype's numbers are under Evidence.

### Two risks decide whether there is a product

The experiment below answered both on 2026-12-25, for one Windows: 11 Enterprise, build
26300, in a virtual machine.

**Risk 1: the signature. It is no obstacle there.** An effect that is signed with a
certificate of our own is loaded and heard, with Secure Boot on and without test mode. An
administrator has to put that certificate into the computer's lists of trusted roots and
publishers. The engine even loaded a DLL without any signature; only the INF files'
catalogue has to be signed. The reports that said otherwise (below) do not hold for this
build.

What that does not say:

| open | what it means |
|---|---|
| A trusted root certificate counts for the whole computer: whoever has its key can sign programs and web sites for it | for one's own PC: a key made there, used once and deleted. **Never one certificate for all listeners.** To hand Contour out properly takes a signature that Windows trusts already |
| Which signature that is, and its price. Microsoft lists attestation as possible for the needed kind (PETrust) [11], but "for testing purposes only"; another page asks for its lab tests [12] | the owner decides; it takes a company's certificate and an account at Microsoft. No experiment of ours can show it |
| A film or music with copy protection was not played. By Microsoft's text a DLL without its signature may then fail to load [1] | the effect, or the film, may be missing there |
| Another Windows, a later one included, may refuse | each new one is tried on the virtual machine |

Test mode and the switch `DisableProtectedAudioDG` are not needed, and stay advised
against: the first takes Secure Boot away, the second the protection of the whole audio
engine.

**Risk 2: the effect pack. Windows does not take ours.** It is Windows 11's own form of an
effect that belongs to no sound card, so it would have worked with any output. Its keys
are named in a header of the SDK, but how a pack is installed is documented nowhere: that
was read from the pack that Microsoft ships. Windows installs ours without a complaint, as
an EFX and as an MFX, and then neither loads it nor offers it in the sound settings, also
in test mode and with four other ways to write its keys. Why is not known.

So the way is the **extension INF for one sound card** (item 19). It works, and it is
Microsoft's documented way. It costs this:

- It serves the card that the file names. The program can make the file on the listener's
  own computer, for the card that it finds, and that is also what a certificate made there
  asks for.
- Windows' own effects for that output are gone while ours is there. Those that a vendor's
  driver has in a list stay, and work beside ours. Of those that it names in the older
  ways, without a list, some do and some do not (item 19 has the table).
- Windows makes the output anew, with a new identity, when the effect comes and when it
  goes. Its volume and other settings, and what programs have remembered about it, may go
  back to how they were at first.
- Windows' own removal is not enough (item 18).

**The second way, without an APO.** Contour as an ordinary program. The listener makes an
output that nobody hears the default one (an unused socket, a monitor without
loudspeakers). `contour.exe` reads what is played there, by WASAPI's loopback, and plays
it with Contour on the real output.

- It needs no signature, no administrator and no driver, and nothing remains but the
  choice of the default output. The chain and the knobs are the same.
- It costs: a second output must exist; the sound comes later, by an amount not measured,
  which films and games may show; two outputs have two clocks, so the rate must be
  followed (`signal-resample`); the program must be running. Loopback gives the mix of
  shared streams, not exclusive ones, and may not give protected content [13].
- It is **not an EFX**, which is what the owner asked for. So it is an offer and not a
  replacement. None of it is built or measured. It would serve who does not want to trust
  a certificate, and any output.

### The first experiment, on a virtual machine

Run on 2026-12-25; its results are under Evidence. `tools/winvm/` does steps 1 and 3 to 10
by one command, but for spatial sound, which a person has to switch on. The steps as they
were planned:

| | step | needs |
|---|---|---|
| 1 | A virtual machine in QEMU, with a sound card whose output goes into a WAV file on this machine. Nothing sounds on the PC, and the file is what we measure | nothing new: the installed QEMU has `intel-hda`, `hda-output` and the `wav` driver, and `/dev/kvm` is there. Hyper-V has no sound card of its own; its sound goes through remote desktop to the PC's own output |
| 2 | Windows 11 Enterprise, 26H2, the evaluation of 90 days. Its licence allows a test, and no use beyond that | **the owner:** Microsoft's page says to register before the download, and that a Microsoft account is required. An 8.2 GB download; about 64 GB of disk (general knowledge), and 740 GB are free. Below: what else there is |
| 3 | Setup with a TPM 2.0 | `swtpm`, installed on 2026-12-25 with the owner's leave. The setup's check stays on |
| 4 | A snapshot. Then a tone at 0 dB recorded without any effect, and a list of the audio keys and the driver store: the state that a removal must come back to | the card working with Windows' own driver, to be seen at once |
| 5 | An effect that only turns the sound down by 6 dB, so that a recording shows it, signed with a certificate made for this. On Windows as it is: no test mode, and Secure Boot on: QEMU's firmware has Microsoft's keys, starts what they signed and refuses the rest | a script that signs, with `signtool` and `makecat` of the SDK. The certificate stays in the virtual machine |
| 6 | If it is refused: Secure Boot off, `bcdedit /set testsigning on`, restart, and again | Windows' "Test Mode", in the virtual machine only |
| 7 | Steps 5 and 6 with the pack and an EFX; then the pack and an MFX; then an extension INF for this card. For each: does a vendor's effect that was on the output before still work beside ours, or does ours take its place? | three INF files, and a second effect of ours in the vendor's part. The removal of each is written before its installation |
| 8 | For the one that works: a knob from a program without administrator rights; 5.1; spatial sound, if the card offers it; a 0 dB bass with +5 dB, to see what Windows' limiter does with it (item 10). The last one at full volume **and at a lowered one**: where the sound card does its own volume, Windows' limiter comes before it and may work at any setting (general knowledge) | the settings of item 11, in a first form |
| 9 | Removal, a restart, and the comparison with step 4 | |
| 10 | `DisableProtectedAudioDG` on the unsigned DLL, to know which report is right | the virtual machine only; not a way for the product |

**A way to Windows that spares the owner the registration** was looked for on 2026-12-25,
and none was found that is clean:

- The evaluation's page has a direct link to the file, without a form. The same page says
  "Register, then download", and names a Microsoft account as a requirement [14]. Taking
  the file without registering would pass by what Microsoft asks for.
- Its general licence allows evaluating and testing, but not "in a live operating
  environment", nor after the 90 days [14].
- The ordinary Windows 11 image is a free download [15]. Its licence covers one instance,
  real or virtual, so a virtual machine needs a licence of its own.
- A local account in place of a Microsoft account can be made by an answer file for the
  setup (`LocalAccounts`, `HideOnlineAccountScreens`: both documented, though not for the
  evaluation in particular) [16]. So the account may be needed for the registration only.
- Without a TPM: Microsoft's requirements name TPM 2.0 [17], also for a virtual machine,
  and the licence forbids to "work around any technical restrictions". Whether switching
  the check off is that, we do not judge; with `swtpm` the question does not arise.

**The question to the owner** (2026-12-25): "May I install `swtpm` in WSL and set up a
temporary Windows 11 test machine with a local account from that ISO, using test mode
inside it if needed?" **Their answer** (the same day): "yes you may create a windows test
image". Claude's reading: this covers the virtual machine and nothing on the PC itself.
They register for the evaluation and download it.

**What was shown without a Windows** (2026-12-25, `winvm.py prove` and `on_windows.py`):

- The firmware runs with Secure Boot in its protected mode, also inside WSL. It started a
  program that Microsoft signed and refused one that nobody did, and started that one with
  Secure Boot off.
- It measures its start into the TPM, and a Linux in the machine finds a TPM 2.0.
- A tone of -12 dB, played on the sound card's own registers, is at -12.0 dB in the file.
- Files go in and out by a USB stick's image, a snapshot comes back, and there is no
  network.
- The answer file has only settings that Microsoft documents, each where it may stand.
- Windows' own reader reads the INF files as they were meant, `makecat` makes their
  catalogues, and PowerShell parses the scripts.

### How an effect gets onto an output with another vendor's driver

| way | what it touches | on Windows 11 | removal |
|---|---|---|---|
| **Effect pack**: an extension INF on the computer itself (`COMPUTER\Generic`) adds a software component of class AudioProcessingObject, whose `EffectPackRegistration` key names the effect and the kinds of output it is for | its own keys only | Microsoft ships Voice Clarity so. Its keys are in a header of the SDK, its installation is not documented. **Ours was installed and then left alone** (Evidence) | `pnputil /delete-driver oem<N>.inf /uninstall` |
| **Extension INF beside the driver** [1, 2]: Microsoft's documented way. It may come from another company than the driver | the device's own effect keys, through the driver installation | supported. The INF must name the hardware or compatible IDs of the sound card, so a listener with another card needs another INF, and each needs a signed catalogue. **It works** (Evidence) | the same command, and then our entries in the card's keys, which it leaves (item 18); the base driver stays |
| **Writing the output's `FxProperties` key**, as Equalizer APO documents of itself [7] | keys of the vendor's driver, which belong to TrustedInstaller; the program takes them over | works by accident ("not officially supported by Microsoft" [8]): every reinstallation of the driver, and some Windows updates, undo it. Needs a restart of the audio service | the old values, the old owner and the old rights of each key must have been saved, and may be out of date |
| **A virtual sound card** in front of the real one | a kernel driver, and the default output | works, but it is another device, with its own delay, and a kernel driver's signature | the driver's |

The third way is what a removal without a trace argues against: what it has to restore
was changed by others meanwhile.

**The vendor's own effects** stay with the second way. A driver's key can hold a list of
effects since Windows 10 1803 (`PKEY_CompositeFX_EndpointEffectClsid` [5]), and ours is
added to it: in the experiment both were heard. Windows' own effects ("Microsoft Audio
Home Theater Effects") are not in that list. Windows gives them only to an output whose
driver names none, so they go when ours comes.

### What the audio engine's process accepts

- The engine runs in a protected process [9]. Its rules for a DLL: a signature with the
  attribute of the Windows Protected Environment, which Microsoft adds to what is
  submitted [6]; **no embedded manifest**, or the DLL does not load even when signed [1].
- What a missing signature costs, by Microsoft's text: the graph "is running protected
  content, and the APO is not properly signed" is one cause of a failed load [1].
- `DisableProtectedAudioDG=1` (HKLM) makes the engine run unprotected. Equalizer APO sets
  it, and says that protected content may then not play [7]. **Reports disagree about
  today's Windows:** the notes of one product (Veyra 1.2.0, July 2026) say that it has no
  effect from build 26200.8655 on and only signed effects load; a report of December 2026
  (InlineEQ, issue 17) has an unsigned one running on 26100. **In our build, 26300.9457,
  an unsigned one runs with the switch and without it.**
- What was enough there: the INF files' catalogue signed with a certificate of our own,
  and that certificate in the machine's Root and TrustedPublisher stores. Windows then
  asks nothing. Test mode changed nothing, and Windows refuses to switch it on while
  Secure Boot is on.
- The engine's account is LOCAL SERVICE, which must be able to read the DLL. It cannot
  read a user's folders [8].

This record recommends against `DisableProtectedAudioDG` on a real PC: it changes the
whole machine for one effect, and is not needed.

### What passes an endpoint effect by

| | does an EFX get it | source |
|---|---|---|
| ordinary programs, "raw" streams, calls | yes. An EFX is "always applied", to raw streams too, and belongs to no mode, so calls have it as well | [3, 10] |
| exclusive mode, WDM-KS, native ASIO | no: such a program writes to the hardware's buffer | [9], and [8] for the last two |
| hardware offload | no: the stream passes the software engine by. Desktop programs cannot ask for it; store programs' media can | [4] |
| spatial sound (Windows Sonic, Dolby Atmos) | no source for the order, and not measured: a person has to switch it on | |
| Bluetooth headphones | yes, but reportedly **not where one device is headphones and hands-free at once** on Windows 11; Equalizer APO uses SFX and MFX there | [7] |
| what a program records from the output (loopback) | no source; the question is open on Microsoft's forum | |

**EFX against MFX.** An MFX works on the mix of one mode. For a listener:

| | EFX | MFX |
|---|---|---|
| covers | everything that is mixed | the streams of the modes that the INF names, raw ones too since Windows 10; one instance for each mode, each with a state of its own |
| combined Bluetooth headsets | reportedly not | yes |
| Microsoft's advice | "used with care"; "when in doubt", the mode's place [3] | the usual place |
| in an effect pack | ours was not loaded | ours was not loaded; Microsoft's own pack is one |

An EFX serves this product better: one instance, everything heard the same. Microsoft's
advice is about effects that a raw stream must not have, such as echo cancellation.
Contour on a raw stream is what "everything this output plays" asks for. An MFX would
serve better in one case, the combined headset. The object is the same for both: only the
installation says which it is.

## Alternatives

- **Microsoft's base class** (`CBaseAudioProcessingObject`) and its samples. They would
  save the format questions and the registration. The project is from scratch, so
  neither is used. The interfaces are seven and a class factory, and Evidence has them
  working.
- **All in the DLL's one header, as a template over the effect.** That was the first
  prototype. Every effect then compiles Windows' headers, whose macros `small`, `near`
  and `far` broke the audio headers at once. Item 1 has the COM half compiled once, with
  a table of functions; the page that a user writes names nothing of Windows.
- **Refusing what the chain cannot take** (16 channels, 384 kHz). Windows counts refusals
  of a format as failures, and at ten it switches all effects of the output off, until
  one succeeds [1]. So our effect would silence the vendor's, for a format that the
  listener chose and that everything else can play. Item 7.
- **A limiter at the end of our chain by default.** Item 10 has what it costs.
- **Settings in a file, or in shared memory.** The engine's account cannot read the
  user's folders, and what Windows offers for it lasts through updates (item 11).
- **A lock around the settings.** The audio thread could wait for a thread of lower
  priority. Item 12.
- **An installation without a signed package:** the program writes the entries of the
  card's keys and of the effect itself, by the registry. The engine asks for no signature
  of the DLL, so it may well work. Its gain would be that no certificate is needed. It is
  not taken: Microsoft documents no such way, an update of the card's driver would drop
  the entries, and Windows' own removal would know nothing of them. It was not probed.
- **Editing what a maker's driver says**, so that its effect and ours are heard together
  where Windows would play only one (item 19). It was tried far enough to know that it can
  work, and left: a removal would have to restore a value that others may have changed
  meanwhile. Such a card is refused.

## Decision

### The parts

- **1. Two libraries** with the namespace `vtr::audio_effect`, as `x509` and
  `x509-windows` are. Together they make an APO of any chain of `audio`, and no header of
  theirs includes one of Windows'.
  - `audio-effect` in libraries/media/ is portable: what an effect is, what runs, and the
    readers of what comes from outside. There the fuzzer and ThreadSanitizer run, which
    `windows-clang` does not have, and the second way above needs just this part.
  - `audio-effect-windows` in hal/windows/ is the COM object, the settings and the test
    host.

  | header | of | for |
  |---|---|---|
  | `effect.hpp` | `audio-effect` | the page of an effect: `about`, `knobs`, `VTR_AUDIO_EFFECT(type)` |
  | `running.hpp` | `audio-effect` | an effect that runs, turned by another thread |
  | `host.hpp` | `audio-effect` | a library for one system, such as `audio-effect-windows` |
  | `settings.hpp` | `audio-effect-windows` | a program that turns the knobs of one output |
  | `testing/engine.hpp` | `audio-effect-windows` | tests: calls a DLL as the engine does (item 15) |
  | `install.hpp`, after the experiment | `audio-effect-windows` | a program that installs and removes |

- **2. `contour-windows`** in examples/ is the product: contour_effect.dll, its two INF
  files, and `contour.exe`. An example, since `hal/` holds nothing that names Contour. A
  window with knobs is a later item, on the same `settings.hpp`.
- **3. One DLL is one effect**, in one struct: its fields are the knobs, `effects()` gives
  the chain's parts. Everything that the engine asks (names, formats, sizes, delay) comes
  from the struct and the chain, so a programmer says nothing twice.

### The object

- **4. COM as the engine uses it.** The engine puts an object of its own around ours
  (aggregation), so the inner `IUnknown` is separate, and every other interface passes its
  questions to the outer one. One public effect recursed to a crash for want of this
  (AuraDSP, issue 5). The class factory is a constant without a count.
- **5. No exception leaves a method.** Each is `noexcept`, with a boundary for what may
  throw (`std::bad_alloc`, from the first call only). A failure is an `HRESULT` from the
  table below. The audio call has no result, so there sound passes through unchanged.
- **6. Memory.** `LockForProcess` takes one block of pages for the chain (3,584 bytes for
  Contour), locks it in memory, and `UnlockForProcess` gives it back. If Windows does not
  grant the lock, it goes on, and logs it. The whole DLL is locked in the same way while
  an output of it plays, code and data: a section for the code of the audio call alone
  would miss every function of the C++ library and of the chain that the compiler left
  outside. Windows lets a process lock about 200 KB at first, less than the DLL, so the
  effect raises that limit (`SetProcessWorkingSetSize`) when it is in the way. The object
  itself has a page of its own, which is locked for the same time, because the audio call
  reads it. The audio call allocates nothing.
- **7. Formats.** 32-bit floats, 10,000 to 192,000 frames a second and up to 8 channels
  run through the chain.
  - Another number format is answered with "not this, but float32" (`S_FALSE` and a
    format object of ours), also when the other side is in integers as well: a refusal
    there would count towards the ten failures. That object keeps the DLL loaded for as
    long as the engine has it. The engine's mix is in float32 already.
  - Another rate or more channels are taken, **and pass through unchanged**. The effect
    then shows as off and not to be switched on (`canSetState` false), the log says why,
    and `contour status` says it: "this output has 16 channels: Contour takes 8". This
    departs from the plan's "says so at the format question": ten refusals would switch
    off the vendor's effects as well (Alternatives). What the plan wants to prevent is
    that nobody is told.
  - Input and output must have the same rate and channels. All channels get the same
    treatment, the bass channel of 5.1 included, so that the balance between it and the
    others stays as it was mixed.
- **8. The audio call.** It reads the flags, copies only if the engine gave two buffers
  (we allow it to give one), takes a new setting if there is one, runs the chain, and
  sets the frames and the flags of the output. It never writes to the input buffer. A time
  stamp that came with the block goes out with it, minus our delay.
  - **Silence** (`BUFFER_SILENT`) means that the buffer's content does not count. The
    chain gets zeros and its tail is heard. The output is marked silent once a whole
    block is exactly zero and no sound is left in a delay. For Contour that was 9.7 s
    after noise: the last trace of a bass filter gets very small before it is zero.
  - `BUFFER_INVALID` goes through as it is. Of a block that is longer than was agreed, the
    agreed part is played and reported, and nothing is written behind it.
  - **A sample beyond 64, or one that is no number,** goes into the chain as silence. A
    broken program can put any bits into the mix, and one sample of 1e30 would ring in a
    bass filter for seconds. 64 is 36 dB over full scale, far more than a mix reaches;
    every sample up to it goes in bit for bit.
  - A tail longer than the stream is cut off when the engine stops: no interface of an
    APO says "I have a tail".
- **9. Delay** is the chain's `delay()`: 0 for Contour. It is fixed while the format is
  locked. An effect that is switched off keeps its delay, so switching does not jump.
- **10. No limiter of ours.** Contour turns the sound down first, by what its loudest
  pitch goes up (decision 0260 item 8), so a full-scale tone ends at full scale. Sounds
  that are loud at many deep pitches at once can go over it still. Floats carry that, and
  Windows' own limiter follows an EFX. What that limiter does was recorded with a Contour
  that lifted 60 Hz by 5 dB and turned nothing down:
  - **The recording:** a full-scale 60 Hz tone came out with Contour as it does without:
    at -0.1 dB, and with the same trace of other pitches (-54 dB). So Windows takes the 5
    dB away again, and cleanly.
  - **With the volume at a half it is the same,** where the sound card does the volume:
    Windows limits first. So bass that is mixed at full scale gets no more bass at any
    volume. We had hoped for more: that a listener whose volume is down has nothing
    limited. That may still be so where Windows does the volume, which was not measured.
  - Ours would do the same, and costs 1.8 ms of delay, 38,064 bytes in place of 3,424, and
    about six times the time for a block. If music shows that Windows' sounds badly,
    `limiter` ends the chain, which is one line in `effects()`. Only a steady tone was
    measured, and nobody has listened.
  - **While a knob is turned,** the room comes before what it is for (`turned_down` in
    `examples/contour-windows`): the sound goes down in 10 ms, by 1.6 dB more than the new
    setting needs, and comes up half a second later, when the filters hold no bass of the
    old setting any more. With the 20 ms of every other gain a tone went up to 3.4 dB over
    full scale for some milliseconds. With no knob turned it is the same gain as before,
    bit for bit.

### Settings

- **11. Where they are.** In the store that Windows 11 keeps for each effect on each
  output, in its "User" part, which survives a restart and an update of Windows. The key
  is the effect's own UUID with a number. What is missing, of another type, not a number
  or beyond a stop is the default. `settings` stores nothing beyond a stop, so somebody
  else did, and the stop would be a sound that nobody chose.

  | number | what | type | default |
  |---|---|---|---|
  | 2 | on or off | `VT_BOOL` | on |
  | 3 | strength, 0.0 to 1.0 | `VT_R8` | 1.0 |
  | 4 and up | the knobs, in the order of the struct | `VT_R8`, and `VT_BOOL` for a switch | the struct's |

  - So **knobs are only added at the end**, which the header says. When they become others,
    the effect's `retired_knobs` moves the new ones behind all that were there, and what is
    stored of the old ones is ignored: Contour's bass of 5 dB is not a bass of 1 (decision
    0260 item 2). Strength, on and off stay, since they mean the same.
  - The defaults are in the struct alone, not also in the INF.
  - From 1000 up are numbers that nobody sets: how much room the sound needed, and, in the
    part that Windows forgets at a restart, a question and its answers (decision 0264 item
    7).
  - **Who may write.** Microsoft's guide says services, store programs, "non-admin desktop
    applications, and APOs" [2]. It is so: `contour.exe`, a plain program of a user
    without administrator rights, turned a knob, and it was heard while a tone played. A
    packaged program needs the restricted capability `audioDeviceConfiguration` [2].
  - **The INF has to declare the store:** below the card's `FX\0`, a key with the effect's
    UUID, the kind of output in it, and the empty keys `Default`, `User` and `Volatile`.
    Without them Windows says "element not found", to an administrator too.
  - **Which output:** `Initialize` gives a list of devices. The last one is the output.
    The index beside the list names a part of the card, which has no store.
- **12. To the audio thread without a lock.** Windows tells the APO of a change on a
  serial queue, where it reads all values and puts them into one of three slots. The
  audio call takes the newest with one atomic exchange, or sees with one load that there
  is none. Neither waits for the other, and the audio call never sees half of a change.
  The chain then glides (20 ms), or settles a filter first (decision 0247 item 13).
  Turning both knobs costs the audio thread half a microsecond (`contour`'s README), once
  a block at most. How far the sound is turned down for them (item 10) is computed before,
  by the thread that calls.
  - The store, the output and the log are Windows' and may take their time or call back,
    so the object calls them without its own lock. Each read of the store takes a number
    when it begins, and one that is older than the newest that counted is dropped.
  - The store is read again when Windows asks which changes to tell of, and when a format
    is locked: a change that came in between would not have been told.
- **13. Strength, and on and off,** are two settings that every effect has beside its
  knobs. Strength goes evenly from 0.0, the sound as it came, bit for bit, to 1.0, all of
  the effect. Off sounds like 0.0 and does not change the strength that is stored: on
  again, the effect is as strong as it was. Both glide (`set_strength` of the chain).
  - A program sets it with `settings.set_strength(0.5)`, a listener with
    `contour strength 0.5`.
  - Windows' own switch (`SetAudioSystemEffectState`) and the program both end in the
    store, so there is one truth.
  - A stored knob that the effect cannot have at this sample rate leaves all knobs as they
    were. Strength, on and off still count: "off" must always work. The object remembers
    what is stored, so the knob plays at the next rate that can have it.

### What a programmer writes

- **14.** The whole of an effect of one's own:

  ```cpp
  // night.cpp: films at night, without the explosions.
  #include <vtr/audio/limiter.hpp>
  #include <vtr/audio_effect/effect.hpp>
  namespace audio = vtr::audio;
  using namespace vtr::audio::literals;

  struct night {
    static constexpr vtr::audio_effect::about about{
        .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", // make a new one: uuidgen
        .name = "Night",
        .maker = "Example"};
    double hold = 12; // decibels
    bool less_bass = true;
    static constexpr auto knobs = vtr::audio_effect::knobs(
        &night::hold, "hold", 0, 24, &night::less_bass, "less-bass");

    auto effects() const {
      return std::tuple{audio::high_pass(less_bass ? 80_Hz : 20_Hz),
                        audio::compressor{.threshold = audio::decibels(-10 - hold), .ratio = 4},
                        audio::limiter{.ceiling = -1_dB}};
    }
  };
  VTR_AUDIO_EFFECT(night)
  ```

  ```cmake
  vtr_audio_effect(NAME night SOURCES night.cpp VERSION 1.0.0)
  ```

  This makes night.dll. Its INF files name a sound card, so they are made where it is
  installed (item 17). The
  struct in a header of its own is also what a program needs to turn the knobs, with their
  names and types:

  ```cpp
  auto output = audio_effect::default_output();
  auto settings = audio_effect::settings<night>(output);
  night now = settings.load();
  now.hold = 18;
  settings.save(now);
  settings.set_strength(0.5);
  settings.turn_off();
  ```

  A knob that does not exist does not compile, and neither does an effect whose calls may
  throw or that changes the sample rate.

### Tests

- **15. The test host** loads the DLL into the test's own process, asks its class factory
  for an aggregated object, and calls it in the engine's order. Nothing is registered, no
  device is opened, nothing sounds. The prototype's host does this. That the engine keeps
  to the same order is read, not seen; the virtual machine shows it. The tests:
  - every format question; lock and unlock in every wrong order; release in any order;
  - blocks of 1 to 2,048 frames, one buffer and two, equal to the bit to the chain itself;
  - silence, tail, time stamps, a block marked invalid;
  - settings from another thread while blocks run (also under ThreadSanitizer on Linux,
    for the slots of item 12, which name nothing of Windows);
  - an allocation, a lock or a system call within the audio call fails the test:
    `operator new`, a hook on the DLL's imports, and every object that the host gives the
    effect. Not seen are a function found by `GetProcAddress`, a direct system call, a
    lock that spins and a page that is read from the disk; for the last one, a test asks
    Windows which pages are locked;
  - a fuzz target for the format structure and for the property values, which come from
    outside; benchmarks of a 10 ms block.
- **16. What needs the virtual machine:** everything about installing and removing, and
  that each later Windows still takes the signature. Removal is written and tested first.

### Installing and removing

Both are `installation` in audio-effect-windows, for any effect; `contour.exe` has the
sentences, the questions and the rights.

- **17. `contour install`** says in plain words what it will do, asks, and gets an
  administrator's rights from Windows. **One effect, on one output at a time.** The steps,
  and what takes each back:

  | step | what is written | taken back by |
  |---|---|---|
  | journal | `HKLM\SOFTWARE\vtr\Contour`, one value: whether the installation is whole, the card, the output's volume | deleted last, and only when all else is gone |
  | program | `C:\Program Files\Contour`: `contour.exe`, and for now the DLL, two INF files and the script | deleted. `contour.exe`, while it runs, gets another name and goes when Windows starts next |
  | listed | its entry under "Installed apps", whose removal is `contour remove` | deleted |
  | signing | by PowerShell: a certificate for code signing, for one day, its key not exportable; a catalogue; both signed | the key is deleted before the script ends, the certificate with it |
  | trust | the certificate in the computer's lists of roots and of publishers | deleted there, and where Windows puts a copy (intermediate ones) |
  | effect | the effect's driver package | `DiUninstallDriver`, and its device, which Windows leaves |
  | card | the extension of the card's driver; the card begins anew | our entries out of the card's keys, then `DiUninstallDriver` |
  | cleaned | nothing: the trust ends, and the package's files go | |
  | volume | the output's volume, as it was before | the volume from before the removal |
  | heard | nothing: silence is played | |

  A step that fails takes all of them back. Another product's folder of that name is
  refused before the first step.

  **While the card begins anew, Windows' audio service is stopped.** With a sound playing the
  service holds the card, and Windows then only notes that the computer has to be restarted.
  It refuses every later try, also with the service stopped. So the service, and what
  depends on it, stops before that and starts again behind it, in the removal as well.

  **How the files are signed.** `New-SelfSignedCertificate`, `New-FileCatalog` and
  `Set-AuthenticodeSignature` are in every Windows 11 and documented. No output of theirs is
  read. `makecat` and `signtool` are not needed. Windows asks for the certificate only while
  it takes the package: with it gone from every list, and past its end, the effect still
  loads, after a restart and after the card was found anew.

  **When it says "on".** The effect leaves a mark in its volatile store when the audio engine
  locks a format in it: the time. `contour.exe` plays silence on the output and waits for a
  mark that is younger than the installation.
  - The mark comes: "Contour is on".
  - The engine plays for 6 seconds and no mark comes within 20: Windows runs without it.
    All of it is taken back.
  - The output cannot be opened, because a program has it for itself: "installed, but not
    heard yet". `contour status` says later whether a sound went through.

  **Before that, `contour status`** says for each connected output whether `install` would
  take it, and if not, for the same reason that `install` gives. It reads what the card's
  driver names, changes nothing and needs no rights.

- **18. `contour remove`** takes back what the table has, from whatever is there, also
  after an installation that was cut off, and in this order: first the trust, then the
  card's keys, then the packages. Every part is tried, whatever fails before it, and the
  journal goes only when nothing has failed. `install` begins with it when it finds a
  journal that is not whole.
  - Of the card's keys only what is ours is taken: our entry in the list, the list if it
    is then empty, and the key if it has nothing else but what we put there. While our
    entries are there, Windows' own effects do not come back.
  - What a listener set is forgotten, by `ResetUserPropertyStore` and before the card's
    keys go, since Windows opens the store only while they are there. An output that
    does not open its store then, as one that is unplugged may, keeps the settings.
  - Two empty keys of the effect stay under the output, where its settings were. They
    belong to Windows, and hold nothing.
  - What cannot be brought back is the output's old identity: it is new once more.

- **19. The form** is the extension INF for one model of sound card, by the shortest of
  its hardware IDs that names the model, since a pack was not taken. Another card needs
  the installation again; a second card of the same model gets it too. Writing to the
  vendor's `FxProperties` is ruled out. Bluetooth and virtual outputs are refused, and
  every Windows but 11 on x64, and Smart App Control where it is on, since it was not
  tried.

  **Beside a maker's effect**, which its driver may name in several ways:

  | the maker's driver names it as | what is heard with ours in the list | so |
  |---|---|---|
  | entries of lists (13, 14, 15, 19, 20) | both | installed, ours behind theirs |
  | one stream or mode effect (5, 6) | both | installed |
  | one endpoint effect (7) | the maker's alone | refused |
  | in the way of Windows Vista (1, 2) and as 5 or 6 too, for old and new Windows | both | installed |
  | in the way of Windows Vista alone | ours alone | refused |

- **What another program can prepare.** The installer runs with an administrator's rights,
  perhaps from a folder that every program of the user can write to. A program without
  rights must not decide what then runs:

  | it could plant | why that does nothing |
  |---|---|
  | a DLL, an INF file, a script beside `contour.exe` | none is read: the DLL is inside the program, the texts are made by it, and all are written to Program Files, where only administrators write |
  | a DLL with the name of one of Windows', there, in the current folder or on the path; a folder `contour.exe.local` | at its start the program loads only DLLs of which Windows takes its own without a search. The others come later, when it has told Windows to look in System32 alone. It has a manifest inside. A test looks at the finished file |
  | the user's environment (`PATH`, `PSModulePath`, `COR_PROFILER`, `windir`), PowerShell's profile | the program takes no path from it. PowerShell is started by its full path, without a profile, in an environment that is made anew |
  | a journal | only administrators can write its key |
  | another `contour.exe` in the place of this one, before Windows asks | **this it can do**, as with every program that is started from such a folder. Afterwards the program is in Program Files |

### The methods

**The log** is Windows' own for APOs, new in Windows 11: the object asks the service
provider that `Initialize` gives it for `IAudioProcessingObjectLoggingService`. Windows
writes the lines to the trace "Microsoft.Windows.Audio.ApoTrace". It is not for the audio
thread. Where there is none, nothing is logged.

"Any" is a thread of the engine that is not the audio thread. "Fixed" means: answers may
not change while the format is locked. Every method that takes a pointer answers
`E_POINTER` for none. No method may throw.

| method | what it does | thread | may not | failures |
|---|---|---|---|---|
| `DllGetClassObject` | the factory for our one class | any | | `CLASS_E_CLASSNOTAVAILABLE`, `E_NOINTERFACE` |
| `CreateInstance` | one object, the engine's around it | any | | `E_OUTOFMEMORY`; `CLASS_E_NOAGGREGATION` if the outer one asks for more than `IUnknown` |
| `DllCanUnloadNow` | whether an object is alive | any | | `S_FALSE` |
| `Initialize` | keeps the output and the store, reads the settings | any | be called twice | `APOERR_ALREADY_INITIALIZED`, `E_INVALIDARG` for a structure that is too short, `APOERR_INVALID_APO_CLSID`. A store that cannot be read is no failure: the defaults, and a line in the log |
| `GetRegistrationProperties` | our name and connections, in memory that the caller frees | any | | `E_OUTOFMEMORY` |
| `IsInputFormatSupported`, `IsOutputFormatSupported` | item 7 | any | keep the caller's format without a reference; change while fixed | `S_FALSE` and a format; `APOERR_FORMAT_NOT_SUPPORTED` if the two sides differ in rate or channels, or float32 is asked beside integers |
| `GetInputChannelCount` | the locked format's | any | | `APOERR_NOT_INITIALIZED` |
| `GetLatency` | item 9 | any | change while fixed | |
| `Reset` | nothing: a new lock makes a new chain, and the tail of the old sound stays without one | any | block, touch memory that may be paged out | |
| `LockForProcess` | reads the settings, takes the memory and locks it, makes the chain | any, never the audio thread | | `APOERR_NOT_INITIALIZED`, `APOERR_APO_LOCKED`, `APOERR_NUM_CONNECTIONS_INVALID`, `APOERR_INVALID_CONNECTION_FORMAT`, `APOERR_INVALID_OUTPUT_MAXFRAMECOUNT`, `E_OUTOFMEMORY` |
| `UnlockForProcess` | gives the memory back | any | free what a notification still uses | `APOERR_ALREADY_UNLOCKED` |
| `APOProcess` | item 8 | **audio** | allocate, lock, wait, call the system, touch memory that may be paged out | none can be told: sound passes unchanged |
| `CalcInputFrames`, `CalcOutputFrames` | the same number | **audio** | the same | |
| `GetEffectsList` | our effect, if it is on | any | | `E_OUTOFMEMORY` |
| `GetControllableSystemEffectsList` | our effect, its state, whether it can be switched | any | keep the event without a copy of the handle | `E_OUTOFMEMORY` |
| `SetAudioSystemEffectState` | item 13 | any | | `E_INVALIDARG` for another effect or a third state; `ERROR_INVALID_STATE` while `canSetState` is false; the store's failure, and then nothing has changed |
| `GetApoNotificationRegistrationInfo` | asks for changes of our store, and reads it | any | | `E_OUTOFMEMORY` |
| `HandleNotification` | reads the settings, item 12 | Windows' serial queue; may still run during `UnlockForProcess` | block for long | none can be told: the old settings stay, and a line in the log |

### What a programmer asks first

| | |
|---|---|
| Where does it allocate? | the object when it is made, pages when the format is locked, small answers that COM has the caller free. Never on the audio thread |
| How large is it? | 280 bytes, and the chain: 3,584 for Contour with room for 8 channels, each in pages of its own. The DLL is 234 KB, Microsoft's C++ library within it, and needs only kernel32 and ole32 |
| How long does a block take? | 0.01 ms for 10 ms of stereo, by one run on a busy machine; a number to rely on comes with the benchmark |
| What do errors look like? | the writer of an effect has none to handle. `settings` throws vtr's kinds: no such output, no right to write. A `save` that throws has changed nothing |
| What can go wrong at run time? | the effect passes the sound through, and `status` says why |

### Not now

| | what it would take | who decides |
|---|---|---|
| a window with knobs | a user interface on `settings.hpp` | the owner |
| a store program | the restricted capability, and Microsoft's review as a "hardware support app" | the owner |
| an MFX for combined headsets | a second class in the INF, the same object | the lead, after the probe |
| effects on a microphone | the same object, another key | the lead |
| Arm | a cross build; the engine loads only its own architecture | the lead |

### What the owner should hear

**It works.** A normal Windows 11, in a virtual machine, played through Contour at the
place that you asked for. The bass could be turned while a tone played, without
administrator rights. It needed no signature from Microsoft, no test mode, and Secure Boot
stayed on.

**There is an installer now**: `contour install`, which asks first, and `contour remove`.
Both have run in the virtual machine only. Nobody has listened to it, and nothing on your
PC was changed.

**What it is like:**

- **It is for one output at a time.** Windows did not take the form that is for all of
  them. For another output you remove it and install it there.
- **Installing needs an administrator. Your computer trusts a certificate of ours for some
  seconds**, and not longer, as we first thought. The certificate is made on your PC, its
  key is deleted before the trust begins, and Contour goes on without it. If the power
  goes in just those seconds, it stays trusted until `contour` installs or removes the
  next time; it ends by itself after a day. To give Contour to others properly still takes
  Microsoft's signature, and that costs a company's certificate and an account there. That
  is your decision, and it can wait.
- **All sound stops for some seconds** when Contour comes and when it goes. A program that
  plays then may stay silent until you close it and open it again.
- **Windows treats the output as a new one** each time. Its volume is set back. Other
  settings of it may be lost.
- It played for an hour in the virtual machine without a change. Sleep was not tried, and
  neither was a real sound card.
- Windows' own sound effects for that output are off while Contour is there. Those of your
  sound card's maker go on, or Contour refuses that output and says so.
- The voices get softer, by 8.6 dB as Contour comes, 19.5 at most with the knobs turned
  up: that is the room for the bass. You turn the volume up for it, and a small amplifier
  or loudspeaker may have less left than that.
- It is heard on everything, calls included. Programs that take the sound card for
  themselves (some music players and studio programs) pass it by.
- On Bluetooth headphones with a microphone it reportedly does nothing on Windows 11.
- With more than 8 channels, or over 192 kHz, the sound plays unchanged, and
  `contour status` says so.
- Films and music with copy protection were not tried.
- A later Windows may refuse it. We expect that the sound then plays on without it.
- The first version has a command line and no window.

### The cut

- Built: the object and the test host (items 1 to 10 and 15), strength, the knobs and the
  settings (11 to 13), the DLL (14), and Contour's.
- Done: the experiment above. It answered items 10, 11, 17, 18 and 19.
- Built: `installation` and the program (17 to 19), tried on the virtual machine
  (Evidence).
- Next: a real computer, when the owner says so.

## Consequences

Contour gets its first use outside of files, and a second effect costs its struct.

Costs: one effect is one DLL of about 230 KB; two libraries; two INF files whose form
Microsoft may change, since nobody promised it.

An effect that crashes in the engine's process stops the sound of the whole machine until
that process runs again (general knowledge). That is why the audio call has no failure
path beyond passing through, and why no effect is installed on a real PC before the
virtual machine has had it for hours.

We revisit: the pack, if Microsoft documents how one is installed; item 10, if Windows'
limiter sounds badly with music, or turns out not to be there on some output.

## Evidence

A prototype, built with the flags of the `windows-clang` preset and run on 2026-12-25 in
a process of our own. It was a scratch program and is not in the tree. Each line passed
or was measured in one run, with other work on the machine (load 2), so the times are
only an order of magnitude.

- **It loads and runs.** The DLL exports a class factory, which gives one object,
  aggregated within one of the host's. `Initialize`, the format questions,
  `LockForProcess`, 300 blocks of 10 ms of stereo noise from one buffer into another,
  `UnlockForProcess`. The output is that of the `audio` chain, bit for bit.
- **Refusals:** locking before `Initialize`, locking twice, unlocking twice, integers. All
  references came back, and `DllCanUnloadNow` said so.
- **16 channels** lock and pass unchanged.
- **Off**, by `SetAudioSystemEffectState`: after 100 ms the output is the input, bit for
  bit.
- `operator new` was not called during the 300 blocks. System calls and locks were not
  watched.
- **An effect's page without Windows:** the `night` of item 14 compiles and links as its
  own DLL against the prototype's header, with the names of the prototype. It was not run.

| | Contour | Contour and `limiter` |
|---|---|---|
| what runs, in pages of its own, room for 8 channels | 3,424 bytes | 38,064 bytes |
| the object beside it | 744 bytes | 744 bytes |
| the DLL | 211,456 bytes | 222,720 bytes |
| a block of 10 ms, stereo, 48 kHz | 0.0105 ms | 0.0617 ms |
| delay | 0 | 1.83 ms |
| silence until the output is exactly zero | 9.67 s | 9.67 s |

| knobs: bass, treble | noise at 0 dB peaks at | 60 Hz at 0 dB peaks at |
|---|---|---|
| 0, 0 | +2.32 dB | +0.00 dB |
| +5, +4 (the prototype's start) | +6.57 dB | +5.00 dB |
| +5.5, +6 | +8.88 dB | +5.50 dB |

### The libraries

Built on 2026-12-25 after the prototype, still in a process of our own: `audio-effect`,
`audio-effect-windows` and Contour's DLL in examples/contour-windows. Their tests, which
the two READMEs list, cover what the prototype left open: the store, notifications and
strength (items 11 to 13), against a store of the test's own; the suggestion of another
format; time stamps; one buffer for input and output; the event of the effect lists; an
output that is not taken, and shows as off.

- **Another setting while it plays** comes from another thread. The three slots of item 12
  ran under ThreadSanitizer.
- **The audio call calls nothing of Windows** that the watch of item 15 sees. The test
  host replaces the DLL's imports during the call, its objects ask whether a call is under
  way, and two tests show that each finds an effect that does call.
- **Locked memory:** Windows refused to lock the DLL (`ERROR_WORKING_SET_QUOTA`), until
  the limit was raised. Now Windows' own list of pages shows the code, the chain and the
  object as locked while a sound plays, and not after it.
- **No manifest:** the finished DLLs have no resource at all. The linker's default is one,
  which our first DLLs had, and with which Windows' engine would not have loaded them.
- **Rubbish in the mix:** after 10 ms of the worst samples that still count, Contour was
  over full scale for 85 ms at most. The music was as it would have been, to 1 % of full
  scale, after 0.56 s, and after 1.4 s where the loud bass is held back.
- **The outputs of a computer** are found and read, in every state that one computer had.
  None was active then, so the default output was only seen to be missing.

| | Contour | `night`, with a limiter |
|---|---|---|
| what runs, in pages of its own | 3,584 bytes | 35,736 bytes |
| the object, in a page of its own | 280 bytes | 280 bytes |
| the DLL | 234,496 bytes | 229,888 bytes |

### The installer in Windows

`contour.exe` on 2026-12-25, in the machine of the experiment below, by the parts of
`tools/winvm/installer.py`. Contour lifts the 60 Hz tone by 5.0 dB. "Clean" means: no
file, folder, package, device, certificate, key, journal or entry of ours, and the tone as
before.

| tried | what was found |
|---|---|
| installed and removed | +5.0 dB at 60 Hz, 0.0 at 1 kHz; the volume at -10.42 dB before, with it and after; clean. In the registry 8 places differ from before: two empty keys of the effect, the empty list of publishers' certificates, four values and a date of Windows' own |
| stopped at each step: 10 of the installation, 8 of the removal | removed from there, clean |
| the power cut after the steps "effect", "card" and "volume" | the journal is there after the start, and `remove` cleans |
| the card restarted, removed and found again, its driver installed again | +5.0 dB each time |
| the card taken out | put back: +5.0 dB. Removed while it is out: clean when it is back |
| two cards; two of one model; a card without a volume of its own; a card with a microphone | clean. Of two cards only the chosen one has it; of two alike both have it, and only the chosen one's volume is set back |
| beside a maker's effect | as the table of item 19 says |
| by a user without rights | permission refused: nothing changed. Given: installed, and removed by the entry under "Installed apps" |
| planted: 3,434 DLLs with the names of Windows' own, a profiler, modules, a profile | none was used. A control program and a PowerShell without our care did load them, with an administrator's rights |
| installed, off, on and removed while a tone plays | -12, -7, -12, -7, -12 dB, by a new player after the installation and the removal |
| one hour, twice | 60 minutes at -7.0 dB without a gap. Then Windows, whose trial had ended, switched itself off, before the last look at what is there. So once more for 55 minutes: the same level, the engine's process held as much at the end as after a quarter of the time (7.5 MB), and Contour was there as after the installation |
| `contour status` before an installation, by a user without rights | it says that the output can have Contour, and the registry of cards and outputs is the same as before |

**Three faults that only this could find:**

- `ntasn1.dll`, laid beside `contour.exe`, ran with an administrator's rights: a DLL that
  the program is linked with loads it before the first line runs. Hence the late loading.
- With a sound playing, the installation failed, and so did each later try until a
  restart. Hence the pause of the audio service.
- A program that plays during a removal gets no sound from Windows afterwards, until it is
  closed and opened again. A new one plays at once. The questions say so.

**Once more on 2026-12-26, with the sound of decision 0260.** All rows of the table but
the last two were run again, and nothing was wrong at the end. What differs:

- Contour turns the 1 kHz tone down by 8.57 dB now, and is recognized by that. The levels
  at 30, 60, 1000 and 10,000 Hz are in 0260.
- The loudest bass, at Windows' full volume, comes out clean: what is beside the tone is
  92.7 dB down. It was 53.9 with the earlier sound, and 53.8 without an effect.
- Knobs turned while a tone plays: from red to no bass, 1 kHz goes from 14.91 dB down to
  where it was, in the program that plays.
- **The settings stayed after a removal**, and the next installation took them up. They
  are forgotten now (item 18), and the machine finds none. Whether an output that is
  unplugged keeps them was not looked at: nothing had been set there.
- **From the earlier Contour**, with 3 and 2 dB, `hold` and strength 0.8 set: `install`
  refuses until `remove`, which takes the earlier one away whole. Until then the new
  program shows bass 0.6, treble 0 and strength 0.8: decibels and `hold` count for
  nothing. Installed anew, it is at bass 0.6 and strength 1.

**A third time on 2026-12-26, with the movement** (decision 0263), for the rows
"installed", "taken out", "while a tone plays" and the levels of 0260: nothing was wrong,
and the levels are the same to 0.01 dB. What was new:

| bass 0.8, a 50 Hz note struck each half second | as it hits | 0.3 s later | 1 kHz |
|---|---|---|---|
| still | 0.7 dB down | 1.2 | 12.0 |
| 0.1 | 1.8 | 1.6 | 13.1 |
| -0.5 | 3.9 | 6.2 | 17.0 |
| -1, as it hits | 5.2 | 8.7 | 19.5 |
| 1, as it rings | 6.0 | 4.2 | 18.5 |

- They are what the effect computes, to 0.13 dB, and the last line is the same, to 0.2 dB,
  after a restart of the machine and of Windows' two services for sound.
- **A program's own volume acts before the effect.** With the program at 1 %, the three
  levels are those of a sound that is 40 dB softer, to 0.2 dB: it moves its whole way as
  it hits, and less as it rings. The volume of the output comes after the effect where the
  sound card does it, as here; where Windows does it, that was not measured.
- **No click at a turn of the knob** was found, in two recordings of 7 turns. This PC did
  seven other things, so all recordings have gaps of 10 ms and some lone jumps: 7 and 0 in
  the first, 5 and 2 in the second, 96 and 12 in one as long without Contour.
- **55 minutes of the struck note at 1:** the same level at the end as at the start and as
  computed, -12.4 dB as it hits and -26.4 as it rings, and the engine's process held 7.4
  MB, as after a quarter of the time. 11 of 330 pieces of ten seconds read otherwise, by
  0.3 to 3.6 dB. Blocks that a busy host plays twice give such values; whether it was that
  is not known, since the recording was gone. It is kept now when that happens.
- **With the card taken out,** `remove` forgot the settings, too, and they stayed away
  when it was back.

**Not tried:** a real sound card; an HDMI output whose screen sleeps, but as a card that
is taken out; sleep, which this machine does not have; a power cut while the certificate
is trusted; Windows other than build 26300; and nobody has listened.

### The experiment in Windows

Run on 2026-12-25 by `tools/winvm/`: Windows 11 Enterprise, evaluation, English, x64,
build 26300.9457, in QEMU without a network. It was not activated. "Heard" is a tone of
-12 dB in the recording, measured against the same tone without an effect.

| step | what was found |
|---|---|
| 2, 3 | the setup needed 12.6 minutes and nobody's hand, with Secure Boot and a TPM |
| 4 | the tone of -12 dB is recorded at -12.0 dB, one of 0 dB at -0.1 dB |
| 5 | **the extension INF for the card: 6.0 dB down**, with Secure Boot on, no test mode and our own certificate. The DLL is in the engine's process (`audiodg.exe`) |
| 5 | the pack, with an EFX and with an MFX: installed, its device "OK", its keys written, **not heard**, not in the engine's process, and not offered in the sound settings |
| 6 | the same in test mode: the extension 6.0 dB down, the packs not heard. Windows refuses test mode while Secure Boot is on |
| 7 | with another effect of 3 dB on the card, by an extension too: 3.0 dB before ours came, 9.0 dB with both |
| 8 | Contour at first lifts 60 Hz by 5.0 dB (-12.0 to -7.0). `contour.exe`, run by a user at the medium integrity level, set the bass to 1 dB: -11.0 after a restart; and to 0 dB while the tone played: from -11.0 to -12.0 |
| 8 | 60 Hz at 0 dB with 5 dB more: -0.11 dB at full volume, -1.51 dB at a half, other pitches at -54 dB. **The same three numbers without an effect** |
| 8 | a card on USB: the extension 6.0 dB down, both packs not heard. As an output with 8 channels: the effect is in the engine's process. Its sound was not measured, since QEMU records two channels at most |
| 9 | after the removal, the tone at -12.0 dB again. The packs leave an empty list of certificates; more is below |
| 10 | a DLL without any signature, outside the driver package: 6.0 dB down, with `DisableProtectedAudioDG` and without it |

**The packs** were also tried with the kinds of device named (`HDAUDIO`, `USB`,
`BTHENUM`), without them, for loudspeakers only, and with single values in place of lists.
None was offered or heard. The pack that comes with Windows is only a placeholder there,
which asks Windows Update for its effect.

**What `pnputil /delete-driver /uninstall` leaves of the extension** was found by
comparing the registry's audio and driver keys with those before, where an output's
identity counts as the same place: 42 places. All of our entries were still in the card's
keys and in those of the output, Windows' own effects were not back, and the component was
a device that is not there. With the clean-up of item 18, 10 are left: two empty keys of
the effect under the output, the empty list of certificates, the date of the last
deletion, and six values of Windows' own about the output, which it made anew.

**A defect that only this could find:** no knob was heard at first. The effect asked the
device for its store that `nSoftwareIoDeviceInCollection` names. Windows gave three
devices, two parts of the card and at the end the output, and 0 for that index. The engine
for tests had been written with the same wrong idea.

**Windows' own limiter** (the class `CAudioLimiter` of AudioEng.dll) was made in the same
host, and refused `Initialize`: `E_POINTER` without a structure, although the interface
file allows none, and `E_INVALIDARG` for the common one. So it is not measured.

## Sources

Read on 2026-12-25, documentation and public descriptions only. No source code of
another effect was read. Microsoft's samples and base class were not used; its guides show
pieces of the samples, which were seen there and not copied. Text that a web page quotes
of a GPL program was left out.

1. [Implementing audio processing objects](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)
2. [Windows 11 APIs for audio processing objects](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/windows-11-apis-for-audio-processing-objects),
   [`IAudioSystemEffectsPropertyStore`](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-iaudiosystemeffectspropertystore),
   [Using an extension INF file](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file)
3. [Audio processing object architecture](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture)
4. Microsoft's pages on hardware-offloaded audio processing and on deploying APOs
5. [`PKEY_CompositeFX_EndpointEffectClsid`](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)
6. Microsoft's device requirements, `Device.Audio.APO.WinPEConformance` (an old edition)
7. Equalizer APO: its documentation, its configuration tutorial and its release notes on
   SourceForge
8. The public notes in the README of `dechamps/apo`, and the README of
   `dechamps/WinSoftVol` (the order of effects, volume and limiter)
9. Microsoft's pages on exclusive-mode streams and on user-mode audio components
10. [Audio signal processing modes](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-signal-processing-modes)
11. [Driver signing options](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings)
    and [attestation signing](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation)
12. [INF `SignatureAttributes` section](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)
13. [Loopback recording](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording)
14. [The evaluation's download page](https://www.microsoft.com/en-us/evalcenter/download-windows-11-enterprise),
    and the general licence for evaluations (`license.rtf`, 14.d)
15. [Download Windows 11](https://www.microsoft.com/en-us/software-download/windows11), and
    its licence terms
16. Microsoft's reference of answer files for Windows' setup
17. [Windows 11 requirements](https://learn.microsoft.com/en-us/windows/whats-new/windows-11-requirements)

The experiment's facts: [test-signed code](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option),
[Windows 11 Enterprise evaluation](https://www.microsoft.com/en-us/evalcenter/evaluate-windows-11-enterprise),
and the lists of devices and audio drivers that the installed QEMU prints.

And from this machine: the interface files of the Windows SDK 10.0.22621.0
(audioenginebaseapo.idl, audioengineextensionapo.idl, mmdeviceapi.idl), whose comments
have most of the table of methods; and the text of two INF files that come with every
current Windows 11, VocaEffectPack-Extension.inf and voiceclarityep_audio_component.inf,
for the form of an effect pack.
