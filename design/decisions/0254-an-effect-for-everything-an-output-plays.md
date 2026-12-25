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

The effect itself works in a process of our own (Evidence). Whether Windows takes it is
open, and nothing here has been installed anywhere.

**Risk 1: the signature.** On today's Windows 11 the audio engine may load only what
Microsoft has signed. Reports disagree, and so do Microsoft's own pages about what it
takes to get that signature.

| if it turns out that | what settles it | then |
|---|---|---|
| an effect with a certificate of our own loads on a normal Windows | steps 5 and 6 of the experiment | anybody can install it who trusts that certificate. The best case, and the least likely |
| it loads only in test mode | the same steps | we can build and test. It then does not run on anybody's normal Windows, the owner's included, without Microsoft's signature. For their own PC there are two other ways, below |
| Microsoft signs it by attestation, without its lab tests. One page lists the needed kind (PETrust) as possible so [11], and says that attestation is "for testing purposes only" | one submission, which needs a company's certificate (EV) and an account in the hardware program. No experiment of ours can show it | the owner decides on the cost; then the installer can be handed out |
| Microsoft signs it only after its lab tests. Another page says that these signatures "will only be applied if your Hardware Certification Kit package contains the proper Features and passing Tests" [12] | the same submission | much more work: a test setup with Windows' lab kit, for each release |
| none of these is worth it | the owner | the second way, below |

**The owner's own PC without Microsoft's signature.** It is their machine and their
choice. Neither way has been tried.

| way | what it costs the PC | our advice |
|---|---|---|
| Test mode (`bcdedit /set testsigning on`) | Secure Boot has to be off. Windows shows "Test Mode" on the desktop, and loads kernel drivers signed with any certificate, so one line of defence against malware is gone. A certificate of ours is trusted by the whole machine. Programs that check for test mode, such as the cheat protection of some games, may refuse to start, and BitLocker may ask for its recovery key when Secure Boot changes (both general knowledge) | not on a PC in daily use |
| The switch `DisableProtectedAudioDG` | Windows' audio engine runs without its protection, for every program and not only for Contour; protected films and music may then not play. Reports disagree whether today's Windows still obeys it | not either, but it is the smaller of the two if it works; step 10 of the experiment shows that |

**Risk 2: the effect pack.** It is Windows 11's own form of an effect that belongs to no
sound card, so it is the only way found that works with any output, touches no vendor's
key and is removed by Windows' own command. Its keys are named in a header of the SDK
(audioenginebaseapo.h: the pack's schema, and for which outputs it is). How a pack is
installed is documented nowhere: that was read from the pack that Microsoft ships with
Windows.

| if it turns out that | what settles it | then |
|---|---|---|
| a pack of ours is taken, with an EFX | step 7 | as decided here |
| it is taken, but only with a mode effect (MFX) | step 7 | the same DLL as an MFX in all modes. That is not what the owner asked for, so they hear of it first |
| it is refused | step 7 | an extension INF for one sound card (item 19): Microsoft's documented way, and also through Microsoft's signature. It serves people with that card only |
| Microsoft changes the form in a later Windows | each new Windows, on the virtual machine | the same way back. The risk stays for as long as the product lives |

**The second way, if Windows loads only what Microsoft signed.** Contour as an ordinary
program, without an APO. The listener makes an output that nobody hears the default one
(an unused socket, a monitor without loudspeakers). `contour.exe` reads what is played
there, by WASAPI's loopback, and plays it with Contour on the real output.

- It needs no signature, no administrator and no driver, and nothing remains but the
  choice of the default output. The chain and the knobs are the same.
- It costs: a second output must exist; the sound comes later, by an amount not measured,
  which films and games may show; two outputs have two clocks, so the rate must be
  followed (`signal-resample`); the program must be running. Loopback gives the mix of
  shared streams, not exclusive ones, and may not give protected content [13].
- It is **not an EFX**, which is what the owner asked for. So it is an offer and not a
  replacement. None of it is built or measured.

### The first experiment, on a virtual machine

Prepared, and not run: it waits for the Windows of step 2. `tools/winvm/` does steps 1 and
3 to 10 by one command, but for spatial sound, which a person has to switch on. Hyper-V is
not needed.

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
  catalogues, and PowerShell parses the scripts. The toolchain has no checker for drivers
  (`infverif` comes with another kit), so whether Windows takes the files is open.

**What may still go wrong at the start:** that the setup asks something although the
answer file has it, since the machine has no network; and that a pack has to be chosen by
hand in the sound settings, of which the machine then takes pictures.

### How an effect gets onto an output with another vendor's driver

| way | what it touches | on Windows 11 | removal |
|---|---|---|---|
| **Effect pack**: an extension INF on the computer itself (`COMPUTER\Generic`) adds a software component of class AudioProcessingObject, whose `EffectPackRegistration` key names the effect and the kinds of output it is for | its own keys only | Microsoft ships Voice Clarity so. Its keys are in a header of the SDK, its installation is not documented; whether others may, and whether a pack may hold an EFX, has no source (Microsoft's holds a mode effect) | `pnputil /delete-driver oem<N>.inf /uninstall` |
| **Extension INF beside the driver** [1, 2]: Microsoft's documented way. It may come from another company than the driver | the device's own effect keys, through the driver installation | supported. The INF must name the hardware or compatible IDs of the sound card, so a listener with another card needs another INF, and each needs a signed catalogue | the same command; the base driver stays |
| **Writing the output's `FxProperties` key**, as Equalizer APO documents of itself [7] | keys of the vendor's driver, which belong to TrustedInstaller; the program takes them over | works by accident ("not officially supported by Microsoft" [8]): every reinstallation of the driver, and some Windows updates, undo it. Needs a restart of the audio service | the old values, the old owner and the old rights of each key must have been saved, and may be out of date |
| **A virtual sound card** in front of the real one | a kernel driver, and the default output | works, but it is another device, with its own delay, and a kernel driver's signature | the driver's |

The third way is what a removal without a trace argues against: what it has to restore
was changed by others meanwhile.

**The vendor's own effects** may be switched off by choosing ours. A driver's key can hold
a list of effects since Windows 10 1803 (`PKEY_CompositeFX_EndpointEffectClsid` [5]), so
the second and third way can keep them. For a pack it is general knowledge that it takes
their place (item 17). Step 7 of the experiment shows it.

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
  (InlineEQ, issue 17) has an unsigned one running on 26100. Neither was tested here.
- In a virtual machine: `bcdedit /set testsigning on`, Secure Boot off, restart, and a
  certificate of our own in the machine's Root and TrustedPublisher stores. Microsoft
  describes this for kernel drivers. One public project (TrontEQ) describes it for an APO.
  Whether it satisfies the protected process has no source.
- The engine's account is LOCAL SERVICE, which must be able to read the DLL. It cannot
  read a user's folders [8].

This record recommends against `DisableProtectedAudioDG` on a real PC, also if it works:
it changes the whole machine for one effect.

### What passes an endpoint effect by

| | does an EFX get it | source |
|---|---|---|
| ordinary programs, "raw" streams, calls | yes. An EFX is "always applied", to raw streams too, and belongs to no mode, so calls have it as well | [3, 10] |
| exclusive mode, WDM-KS, native ASIO | no: such a program writes to the hardware's buffer | [9], and [8] for the last two |
| hardware offload | no: the stream passes the software engine by. Desktop programs cannot ask for it; store programs' media can | [4] |
| spatial sound (Windows Sonic, Dolby Atmos) | no source for the order. To be measured on the virtual machine, if it has such an output | |
| Bluetooth headphones | yes, but reportedly **not where one device is headphones and hands-free at once** on Windows 11; Equalizer APO uses SFX and MFX there | [7] |
| what a program records from the output (loopback) | no source; the question is open on Microsoft's forum | |

**EFX against MFX.** An MFX works on the mix of one mode. For a listener:

| | EFX | MFX |
|---|---|---|
| covers | everything that is mixed | the streams of the modes that the INF names, raw ones too since Windows 10; one instance for each mode, each with a state of its own |
| combined Bluetooth headsets | reportedly not | yes |
| Microsoft's advice | "used with care"; "when in doubt", the mode's place [3] | the usual place |
| in an effect pack | no source | Microsoft's own pack |

An EFX serves this product better: one instance, everything heard the same. Microsoft's
advice is about effects that a raw stream must not have, such as echo cancellation.
Contour on a raw stream is what "everything this output plays" asks for. An MFX would
serve better in one case, the combined headset, and it is the way back if the first probe
shows that a pack takes no EFX. The object is the same for both: only the installation
says which it is.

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
- **10. No limiter of ours at first; a recording decides.** Contour with its default
  knobs lifts a full-scale 60 Hz tone to +5.0 dB, and full-scale noise to +6.6 dB. Floats
  carry that. By public notes [8], Windows' volume and then its own limiter follow an EFX.
  So a listener whose volume is down has nothing limited, while a limiter of ours would
  limit always, before the volume.
  - Ours costs 1.8 ms of delay, 38,064 bytes in place of 3,424, and about six times the
    time for a block.
  - **Not known:** how Windows' limiter sounds with 5 dB too much at full volume. It could
    not be tried in our process: it wants a parameter that is not documented. The
    recording of step 8 shows it. If it distorts, `limiter` ends the chain, which is one
    line in `effects()`.

### Settings

- **11. Where they are.** In the store that Windows 11 keeps for each effect on each
  output, in its "User" part, which survives a restart and an update of Windows. The key
  is the effect's own UUID with a number. What is missing, of another type or not a number
  is the default; what is beyond a stop is put at the stop.

  | number | what | type | default |
  |---|---|---|---|
  | 2 | on or off | `VT_BOOL` | on |
  | 3 | strength, 0.0 to 1.0 | `VT_R8` | 1.0 |
  | 4 and up | the knobs, in the order of the struct | `VT_R8`, and `VT_BOOL` for a switch | the struct's |

  - So **knobs are only added at the end**, which the header says.
  - The defaults are in the struct alone, not also in the INF.
  - **Who may write.** Microsoft's guide says services, store programs, "non-admin desktop
    applications, and APOs" [2]. The same page and the interface's reference want the
    restricted capability `audioDeviceConfiguration` in the program's package manifest. A
    plain .exe has no such manifest, so we read it as: a plain desktop program may, and a
    packaged one needs the capability. The virtual machine shows it. If it may not, the
    program needs an administrator for each turn of a knob, and that would come back to
    the lead.
- **12. To the audio thread without a lock.** Windows tells the APO of a change on a
  serial queue, where it reads all values and puts them into one of three slots. The
  audio call takes the newest with one atomic exchange, or sees with one load that there
  is none. Neither waits for the other, and the audio call never sees half of a change.
  The chain then glides (20 ms), or settles a filter first (decision 0247 item 13).
  Turning both knobs costs the audio thread 7.6 µs (`contour`'s README), once a block at
  most.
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

  This makes night.dll, and its INF files once the experiment has shown their form. The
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
- **16. What needs the virtual machine:** that Windows takes the pack and the signature;
  that EFX and the output come together; the store's rights; spatial sound; what a
  removal leaves. Removal is written and tested first.

### Installing and removing

- **17. `contour install`** asks for an administrator, adds the driver package through
  Windows' own installation, and names what it did. The listener then picks Contour for
  an output where Windows lists audio enhancements. That a pack appears there, by its
  name, and that it is then in place of the vendor's effects, is general knowledge about
  the Settings page; no source.
- **18. `contour remove`** first empties the effect's own store on each output, then has
  Windows remove the package. Nothing else was changed, so nothing is restored. The test
  compares the registry's audio and driver keys and the driver store before and after.
- **19. If a pack is refused**, the way back is the extension INF for one sound card, made
  by the program for that card's compatible ID. It serves the owner's machine and
  whoever signs their own, and not a listener with an unknown card. The DLL and the
  settings stay as they are. Writing to the vendor's `FxProperties` is ruled out.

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

**What works.** Contour runs as a Windows sound effect inside a test program of ours,
which calls it as Windows would. **Windows itself has never loaded it**, and nobody has
heard it on an output.

**What we need from you:** the free 90-day test version of Windows 11 Enterprise, for
which you register at Microsoft, with a Microsoft account, and which you download (8.2
GB). You have said yes to the virtual machine in which we find out whether Windows takes
Contour. It is prepared, and starts when the file is there. It takes up to 80 GB of disk
until the test is over.

No sound setting of your PC changes, and nothing plays aloud.

**What that test may tell us:**

- **It may not run on your own normal Windows without Microsoft's signature**, and not on
  anybody else's either. The signature costs a company's certificate and an account at
  Microsoft, and perhaps their lab tests. You decide on that, after the test.
- For your own PC there are two ways without the signature. We advise against both on a PC
  in daily use, and it is your machine:
  - Windows' test mode. Secure Boot has to be off, "Test Mode" stands on the desktop, and
    Windows then loads drivers that nobody checked. Some games may refuse to start.
  - A switch that takes the protection off Windows' audio. Protected films and music may
    then not play, and it may no longer work at all.
- A certificate of our own, which test mode needs, is trusted by the whole computer and
  not only for Contour.
- Windows may take the effect only at another place in its audio path than you asked for,
  or only for one model of sound card. Then we ask you before we build that.

**What it will be like, if it works:**

- After installing, you still choose Contour for your output in Windows' sound settings.
- Choosing it may switch off the effects that came with your sound card.
- It is heard on everything, calls included. Programs that take the sound card for
  themselves (some music players and studio programs) pass it by.
- On Bluetooth headphones with a microphone it reportedly does nothing on Windows 11.
- With more than 8 channels, or over 192 kHz, the sound plays unchanged, and
  `contour status` says so.
- Loud bass at full volume is left to Windows' own protection against overload, which
  nobody has listened to yet.
- The first version has a command line and no window.

### The cut

- First the object and the test host (items 1 to 10 and 15), however long the wait for the
  virtual machine is. With them come strength and the knobs, the settings against a store
  of the test host's own (11 to 13), the DLL (14), and Contour's.
- The experiment above, once the owner has answered. It answers items 10, 11, 16, 17 and
  19.
- Then `install.hpp`, the INF files that the CMake call makes, and the program (17, 18):
  their form is what the experiment finds.

## Consequences

If Windows takes the effect, Contour gets its first use outside of files, and a second
effect costs its struct.

Costs: one effect is one DLL of about 230 KB; two libraries; two INF files whose form
Microsoft may change, since nobody promised it.

An effect that crashes in the engine's process stops the sound of the whole machine until
that process runs again (general knowledge). That is why the audio call has no failure
path beyond passing through, and why no effect is installed on a real PC before the
virtual machine has had it for hours.

We revisit: the pack, if the probe or a later Windows refuses it; EFX, if the probe shows
that a pack takes none; item 10, if Windows' limiter turns out not to be there on some
output.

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

**Only designed:** opening the store of a real output, for which the effect must be
installed, the INF files, and everything about installing. The times above are the
prototype's: the benchmarks have not run on a quiet machine yet.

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
