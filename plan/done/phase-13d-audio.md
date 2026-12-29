# Phase 13d: Contour audio, from the ad-hoc branch to a measured product: what is done

Moved word for word from [the open file](../phase-13d-audio.md).

## 3. Quiet-machine CPU baselines

- Under "First benchmark numbers on a quiet machine (CLAUDE.md "Measure on a quiet machine"; three attempts refused at load 10 to 13)":
  - [x] The existing benchmarks' first numbers, under the lock at load 0.99 to 1.14
        (2026-12-16), in the six READMEs: `audio_meter_bench` 46.2 ns a stereo frame,
        `audio_process_bench` 61.5, `audio_transition_bench` 102.7 (idle),
        `gain_curve_bench` 2.2, `envelope_bench` 8.6, `dynamics_bench` 281.6.

## 5. Sound and physical targets, chosen explicitly

- [x] No texture in Contour. The owner, after two rounds of listening to trial effects
      (2026-12-26): "lets drop Texture from vtr." Nobody proposes added overtones or noise
      for Contour again unless the owner asks.
- Under "A cooler bass boost, without texture (the owner, the same day: "how to make an even cooller bass boost?")":
  - [x] In `contour-windows`: `contour movement hits`, `rings`, `still` or a number, with
        the room that the setting needs, and no turn of a knob brings a tone over full
        scale. In the test machine it is heard as computed, kept over restarts, turned
        without a click and gone with the removal (decision 0254, "Evidence").
        - [x] `contour_effect_bench` in a quiet window (2026-12-26, load 0.7), for 10 ms
              of stereo at 48 kHz: 9.3 µs without the third knob, 10.6 still, 27.6 moving.
              The README has the rest.
- Under "Contour is as strong as the ZO in the library, contour_wav and contour-windows (decision 0260)":
  - [x] `contour-windows` with these knobs in the virtual machine: installed, turned,
        upgraded and removed, with the levels of its curves (decisions 0254 and 0260,
        "Evidence"). A removal forgets the settings now.
        - [x] The hour of sound with these knobs and the movement, and a removal while
              the output is unplugged, after which no setting stays (decision 0254,
              "Evidence").
- Under "Measure the owner's own ZOs":
  - [x] The kit is written and tried on simulated devices
        (`research/projects/smartvektor/measuring_kit/README.md`; the design is
        `plan/adhoc/scratch-measuring-kit.md`). Claude's design: one program for the
        evening, whose end is the owner's song through the unit, through Contour and
        plain, to change while it plays.
  - [x] Three blind trials by another author. In the last one, of 18 devices with new
        numbers 15 were told right, 2 wrong and 1 in a way that misleads; 14 plain ones
        were all called plain; of six kinds that the kit had never met none was fully
        right. They are known now, the kit was mended with them, and its tests
        try them all. What it cannot tell stands on its page.

## 6. Contour in Windows' own audio path

- Under "What reading could not settle, and the virtual machine must":
  - [x] Asked on 2026-12-25: "May I install `swtpm` in WSL and set up a temporary
        Windows 11 test machine with a local account from that ISO, using test
        mode inside it if needed?" The owner: "yes you may create a windows test
        image".
  - [x] The run, on 2026-12-25 with Windows 11 Enterprise 26300.9457, whose ISO
        the owner downloaded. An extension INF for the sound card works, as an
        EFX, with a certificate of our own, Secure Boot on and no test mode, also
        beside another effect. The engine does not ask for a signature of the DLL.
        A pack of ours is installed and not loaded, as an EFX or as an MFX. The
        record has the numbers under Evidence.
- [x] The adapter, in our own process: `audio-effect` (an effect with knobs, without an
      operating system) and `audio-effect-windows` (the object, the DLL's CMake call),
      with Contour's DLL in `examples/contour-windows`. `IAudioProcessingObject`,
      `IAudioProcessingObjectConfiguration`, `IAudioProcessingObjectRT`,
      `IAudioSystemEffects3` and `IAudioProcessingObjectNotifications`, with the class
      factory. What holds:
      - The real-time call takes no lock, allocates nothing, waits for nothing and touches
        no pageable memory: the chain, the object and the DLL are locked while a format is,
        and where Windows refuses that, the log says so. The chain's storage is taken when
        the format is locked. `contour` allocates nothing already.
      - No exception leaves a COM method: a failure is an `HRESULT`, and an audio thread
        that cannot go on passes the sound through unchanged. Windows turns effects off for
        an output after ten failures, so a refusal is told apart from a fault.
      - Float32 at the engine's rate, with the channel counts and rates that the chain
        takes. Another rate or more channels pass through unchanged, and the effect shows
        as off and says why: a refusal would count towards the ten failures, which turn
        the vendor's effects off too (decision 0254 item 7).
      - Silent buffers, the delay that the chain adds (none for `contour` alone), and the
        end of a tail are reported as the engine expects.
      - [x] What the adversarial review of 2026-12-25 found
            (`plan/reviews/2026-12-25-audio-effect-windows.md`): AEW-01 to AEW-09 and AEW-13
            to AEW-15 fixed, each with a test. AEW-12 (`Reset` keeps the tail) stays, with
            its reason under the README's hazards. Of AEW-16, off needs no memory for a
            chain any more, and the rest are hazards there too.
      - [x] Windows' own engine calls it (the run above). That found one defect: the effect
            looked for its settings at a part of the sound card and not at the output, so no
            knob was heard. Mended, with the engine for tests, which had the same mistake.
- Under "contour install and contour remove (decision 0254 items 17 to 19), for the card of one output":
  - [x] The files are signed on a listener's computer without the Windows SDK, by
        PowerShell's calls. The key cannot be exported and is deleted after the
        signing, and the computer trusts the certificate only while Windows takes
        the packages; it plays without either, also after a restart. Decided by the
        lead: the signed driver package stays, and no entries written past it. That
        would need no certificate, but Microsoft documents no such way, and an
        update of the card's driver would drop it.
- [x] Tests that need no installed driver: `testing::engine`, which loads the DLL
      and calls it as the audio engine does (formats asked and refused, lock, blocks of
      every size, silence, settings changed between blocks, unlock, release in any order),
      with a trap for calls to Windows on the audio call, and its output equal to the bit to
      the same chain run by `audio`. The cost of a 10 ms block as a benchmark.
      - [x] The trap sees the calls that the DLL imports and those through an object of the
            engine's, for two buffers, invalid blocks and time stamps too (`AEW-10`,
            `AEW-11`). What it cannot see is in the README.
      - [x] `audio_effect_bench` and `audio_effect_windows_bench` on a quiet machine:
            their numbers in the READMEs (2026-12-25, load 0.98): the object adds 0.3 µs
            to a chain's block of 10 ms.
- Under "That the effect learns how much room the music really needs":
  - [x] The mode in `contour-windows`, `contour level loud`, beside today's, which
    stays the default. The first loud beats into Windows' own limiter are recorded in
    the machine: it comes back more slowly than the page's stand-in did (decision
    0264, "Evidence").
  - [x] Benchmark numbers of `headroom` and of the effect at a loud level in the two
    READMEs (2026-12-27, a quiet window). The third stage stays in the chain at the
    steady level too. Against the gain and the enhancer alone, which have no such
    stage, the effect took 1.3 µs more before it and 1.3 with it at 48 kHz, and 5.1
    and 5.5 of 40 at 192 kHz (two windows, a day apart).
