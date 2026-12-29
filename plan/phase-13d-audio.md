# Phase 13d: Contour audio, from the ad-hoc branch to a measured product

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

From the ad-hoc branch `research/smartvektor-patents` (merged 2026-12-12, f7be1444;
plan document [`plan/adhoc/smartvektor-patents.md`](adhoc/smartvektor-patents.md), its
close-out and self-review beside it). Placed by Claude under the delegation, 2026-12-12.
The branch's 29 open items are carried here, none left only in its document.

What landed: eleven experimental portable components in `libraries/media/`
(`signal-filter`, `audio-sample`, `wav`, `filter-design`, `audio-process`, `contour`,
`signal-envelope`, `gain-curve`, `audio-dynamics`, `audio-meter`, `audio-transition`), the
hosted `examples/contour-wav` application, decisions 0082 to 0085 (proposed), and the
artifact tooling in `tools/audio-artifacts/`. None is called implemented: quiet-machine
performance baselines, the extreme-modulation alias gap, and listening validation are
open (rows below).

This phase is part of M18 (the rest of the libraries; `plan/milestones.md`, "The
milestones after M4"). Nothing in it needs a board; items that need a DigiZoid ZO unit or
calibrated captures say so, and obtaining hardware is not a prerequisite for the software
work. Items that need the owner's listening say so: listening selects a sound,
measurements bound the artifacts, and neither stands in for the other. The owner's
listening and sound choices are in "The owner's part" at the end (moved back from phase
15 on 2026-12-17): each item here is done when its measurements and a candidate are
ready for that listening.

The order is the close-out's ("Limitations and recommended order of further work"):

## 1. Measure the practical bass use first

- [ ] Compare the supplied bass preset (120 Hz band, 20 ms detection, 5 ms relief rise,
      at most 3 dB) and faster punch settings against matched, converged references,
      with kick-over-bass and broadband music-like material at common music rates. Gap:
      significant aliasing is established only in a stress corner (4.9 kHz band at
      10 kHz, microsecond controls, 24 dB); for the ordinary preset an audible problem is
      not established, and the low-bass product-bin measurements do not bound aliasing.
- [ ] Prepare the comparative listening of the feedforward dynamic band and onset relief
      against static cuts and sustain reduction without onset relief: matched-level
      renders and the comparison set (the listening is phase 15's). Objective sweeps cover
      732 primary and 594 supplemental cases; positive attack boost and lookahead stay
      separate experiments. Keep the defaults and exact bypass.
- [ ] Bass dynamics (decision 0085) to implemented: the software landed (envelope,
      gain-curve, linked dynamic band, binary64 wet frames, WAV integration; evidence
      `research/projects/contour/bass-dynamics-implementation.md`). Partial: the quiet
      baselines and the alias gap below.

## 2. Extreme-modulation alias control, with a measured budget

- [ ] Resolve the confirmed near-Nyquist/microsecond modulation aliasing without
      quietly shrinking the accepted parameter surface. First set alias, passband,
      peak, ringing and timing limits. Then review an optional oversampled or
      modulation-band-limited path. It needs reusable FIR/polyphase interpolation,
      decimation and delay as separate components, and must oversample the detector,
      the gain calculation and the wet correction. Its latency, startup and drain, and
      storage are queried. Dry and wet paths, and transitioning banks, stay aligned.
      Choose the factor from measurements. Not an approved deferral. The filter
      component's first users are the loops of `audio-meter` (`loudness.hpp`,
      `true_peak.hpp`) and `signal-resample`, with their reference tests; what the three
      share and where they differ is in the self-review
      `plan/self-reviews/2026-12-24-12m-audio.md`, at its end.
- [ ] Specify support across 10 to 192 kHz: coefficient generation and behaviour near
      Nyquist. Float32 I/O, binary64 internals, invalid samples and fractional rates are
      tested for the current components; rate-changing composition and the alias gap
      are open.

## 3. Quiet-machine CPU baselines

- [ ] First benchmark numbers on a quiet machine (CLAUDE.md "Measure on a quiet
      machine"; three attempts refused at load 10 to 13). Cover active, tracking and
      frozen bypass, one- and two-bank transitions, and metering at the rate, channel
      and stage extremes. Then optimize the measured bottlenecks. Until then no
      throughput claim is made. This closes the code-goal verification (evidence:
      `research/projects/smartvektor/code-refactor.md`; everything else there passed).
  - [x] The existing benchmarks' first numbers, under the lock at load 0.99 to 1.14
        (2026-12-16), in the six READMEs: `audio_meter_bench` 46.2 ns a stereo frame,
        `audio_process_bench` 61.5, `audio_transition_bench` 102.7 (idle),
        `gain_curve_bench` 2.2, `envelope_bench` 8.6, `dynamics_bench` 281.6.
  - [ ] The cases the item asks for are not written: tracking and frozen bypass, one-
        and two-bank transitions, metering at the rate, channel and stage extremes (each
        bench has one representative case); then the optimization.
- [ ] The WAV library and `contour_wav` (the owner's extension) to implemented. Gates,
      fuzzing, review and 22 mutations passed
      (`research/projects/smartvektor/wav-example.md`). Partial: the quiet baselines; no
      production-ZO calibration is claimed.
- [ ] Audio checks everything again for each frame (WR-A10, M; from the whole-repository
      review, placed by the lead 2026-12-23; read in part: the frame-at-a-time interface
      is there). No CPU budget is written, so the first step is the budget: write one per
      target from the baselines above, then hoist the per-frame checks to the block only
      if a stage misses it.

## 4. The general streaming design, apart from the shipped subset

- [ ] Follow through on the 2026-12-12 self-review, with an API review before the code:
      - named workspaces and immutable geometry;
      - independent control evaluation and onset-relief timing;
      - smooth amount and punch updates;
      - reusable two-stage composition;
      - structured faults;
      - thinner WAV orchestration.

      Caller contract: [API review](adhoc/smartvektor-patents-api-review.md). Evidence:
      `research/projects/contour/api-follow-through.md`. Partial: the alias gap and
      the baselines.
- [ ] The generic streaming contract and bounded serial runner (decision 0082,
      `design/streaming-filters.md`). The 1:1 processors and homogeneous serial stages
      are shipped and tested. The general graph runner and count-changing runner are
      not. Add them through a reviewed caller, not as speculative machinery. The resampler
      (decision 0247 item 21) needed none: its `process` takes and gives as much as fits in
      two blocks, and `end` gives the tail. Tests: storage, partial progress, backpressure, EOF and
      tail, count-changing and nonconforming stages.
- [ ] Prove the revised SF-01 to SF-04 contracts against the code. Put the review's
      counterexamples in the shared conformance suite.
- [ ] The moving-window query and advance contract. Tests: partition equivalence,
      minimal-window progress, startup, EOF and tail, and bounded memory over long
      streams at the rate endpoints and nonstandard rates. The current processors have
      the partition and progress tests; general graph and window conformance is open.
- [ ] Caller-provided storage: sizing, alignment, binding and lifetime, including
      reconfiguration. Tests: allocation traps over every lifecycle operation, exact,
      undersized and misaligned buffers, checked sizing overflow, canaries, and
      repeated advancement without growth. The typed-span APIs have these; raw arenas
      and general graph binding are open.
- [ ] Stage composition contracts: channel layout, in-place buffers, state, rate changes
      and real-time updates. Arbitrary configured counts at a bounded processing cost.
- [ ] Parameter contracts: physical or normalized values, numeric types, finite and
      range validation, rate limits, units and control scaling.
- [ ] The control model: global or per-stage strength, extensible parameters or bands,
      and the strength endpoints, settled on example configurations with the owner.
      Global strength, extensible EQ sections and amount and punch ramps exist;
      per-graph control semantics are design work.
- [ ] Headroom and output limits: optional protection or loudness adaptation, and
      graph-wide peak guarantees, each justified separately. Float headroom, explicit
      integer clipping and optional metering are tested.
- [ ] Before any further library is called implemented: its decision records, an agreed
      API scope, examples and validation, then `plan/rules.md`, the library gates and an
      independent review. That applies to all eleven components.
- [ ] Maintenance from the rebase:
      - Split the artifact exporter's 237-line `run` (`tools/audio-artifacts/run.py`)
        into preparation, rendering and serialization; the size rule flags it.
      - Rerun the native references on the current `fmath::log`. Twelve
        representative re-renders match; the 1,326 artifact records were not rerun.
      - Give each freestanding QEMU smoke test its image as a `build-target:`
        prerequisite.

## 5. Sound and physical targets, chosen explicitly

- [x] No texture in Contour. The owner, after two rounds of listening to trial effects
      (2026-12-26): "lets drop Texture from vtr." Nobody proposes added overtones or noise
      for Contour again unless the owner asks.
- [ ] A cooler bass boost, without texture (the owner, the same day: "how to make an even
      cooller bass boost?"): Contour's own knob moved by each blow of the bass. The owner
      heard three trials beside the same amount of bass held still: "deeper as it rings and
      deeper as it hits are both interesting", then "it gets less exciting when held still.
      build the knob". One knob: plain Contour in the middle, deeper as it hits to the left,
      deeper as it rings to the right.
  - [x] In `libraries/media/contour`, `contour_wav` and the website's Contour page
        (decision 0263); 0 is Contour bit for bit, and a program without it pays nothing.
  - [ ] Find a visitor's level as fast as before: a 60 s file takes 0.43 s, against 0.22 s
        without the movement. Not tried: the song cut into pieces for more workers.
  - [x] `moving` is measured (`contour_bench`; the README's Benchmarks, 2026-12-26).
  - [x] In `contour-windows`: `contour movement hits`, `rings`, `still` or a number, with
        the room that the setting needs, and no turn of a knob brings a tone over full
        scale. In the test machine it is heard as computed, kept over restarts, turned
        without a click and gone with the removal (decision 0254, "Evidence").
        - [x] `contour_effect_bench` in a quiet window (2026-12-26, load 0.7), for 10 ms
              of stereo at 48 kHz: 9.3 µs without the third knob, 10.6 still, 27.6 moving.
              The README has the rest.
        - [ ] Still costs 1.3 µs (14 %) at 48 kHz over the effect without the knob, and
              5.1 µs (13 %) at 192 kHz.
- [ ] Evaluate profile-level strength mapping, digital response fitting and live
      transitions against the acceptance experiments of
      `research/projects/smartvektor/beyond-patents.md`. Playback-specific
      virtual bass stays distinct from original-ZO fidelity.
- [ ] Characterize noise and artifacts per primitive and per complete configuration:
      input versus added, operating ranges, unknowns
      ([artifact plan](adhoc/smartvektor-patents-artifact-plan.md)). The 732 and 594
      case sweeps pass; full-surface alias control and perceptual acceptance are open.
- [ ] Design the listening and measurement comparisons: matched levels, representative
      loads, frequency and phase response, noise, harmonics against level, bass bursts
      and overload recovery. Hardware measurements wait for access, which the software
      design doesn't need.
- [ ] A reproducible contour baseline with stated evidence limits, separating
      patent-inspired behaviour from measured emulation of a product.
- [ ] The built-in bass and treble default: curves, initial values, the
      continuous-strength mapping and rate adaptation. The two-control default and
      caller-added sections are tested. Calibrated curves and a perceptual mapping are
      open.
  - [x] `controls` go from no change to the most, `treble` too, and 1 kHz stays as loud as
        it was, in `prepare` as in `enhancer` (decision 0260).
  - [x] `hold` is out of the enhancer and of both programs (decision 0260). The owner on
        it (2026-12-25): "hold isn't what i was looking for".
  - [ ] Contour is as strong as the ZO in the library, `contour_wav` and `contour-windows`
        (decision 0260). The owner (2026-12-25), on two songs with the bass at 5 dB: "i
        can't tell much difference from simple boost and contour -- it is very subtle",
        and "hold isn't what i was looking for -- i was looking for what made smartvektor
        sound so great to me." Their own measurements of a ZO2 2.3, "the one i adore",
        peak at 8.5, 11.9 and 14.8 dB (`research/projects/smartvektor-hardware.md`,
        "Measurement evidence inspected"). The owner on filters of those three curves, on
        the same songs: "the zo options sound great", and on step 16 against a boost as
        strong at 60 Hz: "yes orange sounds better than simple".
    - [x] The circuit fitted to the six curves, 0.2 dB apart at most from 15 Hz to 20 kHz,
          and one knob through them, whose top slides as measured (`contour_test`,
          `contour_enhancer_test`).
    - [x] Room for the bass: `room`, `room = on` in `contour_wav`, and always in
          `contour-windows`.
    - [ ] The web page's text, knobs and charts (`examples/contour-wav/page/`,
          `examples/website/`) still call what is gone.
    - [x] `contour-windows` with these knobs in the virtual machine: installed, turned,
          upgraded and removed, with the levels of its curves (decisions 0254 and 0260,
          "Evidence"). A removal forgets the settings now.
          - [x] The hour of sound with these knobs and the movement, and a removal while
                the output is unplugged, after which no setting stays (decision 0254,
                "Evidence").
          - [ ] In that hour 11 of 330 pieces of ten seconds were up to 3.6 dB off. A busy
                host can do that; an hour on a quiet one would show it.
    - [ ] The phase and a gain that follows the level were never measured on the unit; the
          next item has it.
  - [ ] Measure the owner's own ZOs. The owner (2026-12-25): "i still have my ZO devices
        and could attach them on a local loopback (line out -> zo -> line in) on the PC
        for comparison. not immediately, but down the road." It waits for them to connect
        one. The first list of what to have ready (Claude's; the kit below has replaced
        it): one WAV of test signals and a program that reads the recording of it, both
        tried on a simulated device first. The signals: sweeps at several levels for
        magnitude and phase; steady tones at 30, 60 and 1000 Hz at several levels, for
        harmonics and for a gain that depends on the level; two tones at once; bursts of
        bass; silence, for noise; a passage of music. The order: the loopback without a
        device first, then the ZO2 2.3 at steps 1, 4, 8, 16 and 32, then the ZO3 at like
        settings, each with headphones on a splitter as the load and without. The owner
        starts each playback, or allows it for that session.
    - [x] The kit is written and tried on simulated devices
          (`research/projects/smartvektor/measuring_kit/README.md`; the design is
          `plan/adhoc/scratch-measuring-kit.md`). Claude's design: one program for the
          evening, whose end is the owner's song through the unit, through Contour and
          plain, to change while it plays.
    - [ ] The evening itself: the owner starts `measure.exe`. The WASAPI part
          (`windows_card.hpp`) was compiled and linked and has never run, so its first run
          is theirs.
    - [ ] The unit under the headphones' load. The kit measures into a line input alone: a
          splitter would have put headphones into the unit while the test plays, and the
          kit never plays with headphones on. A resistor of the headphones' impedance in
          their place would tell most of it (Claude's idea).
    - [x] Three blind trials by another author. In the last one, of 18 devices with new
          numbers 15 were told right, 2 wrong and 1 in a way that misleads; 14 plain ones
          were all called plain; of six kinds that the kit had never met none was fully
          right. They are known now, the kit was mended with them, and its tests
          try them all. What it cannot tell stands on its page.
    - [ ] A gain that rises a little after a long silence is told as "changes slowly",
          with a used battery and a cold start as other reasons: the signal has only one
          long silence. A second one near its end would tell them apart.
    - [ ] Noise that comes with loud sounds alone is not told from the trace of a gain
          that moves, when a device has both; the kit says so.
    - [ ] An echo is called a plain filter, which is true and misleads; clicks and short
          breaks from a worn plug may get any name; a narrow peak in the bass may be 2 dB
          higher than drawn. The page says all three.
    - [ ] After the evening, the kit's `fourier.hpp`, `sweep.hpp` and `between.hpp` become
          libraries (Claude's names: `signal-spectrum`, `signal-response`; `between` may
          be a way into `signal-resample`), with an example for anybody who has a sound
          device. Learned here: a response in the bass needs seconds of window, and the
          treble a short one, or noise covers it; the clock of two devices must be taken
          out before anything is subtracted, but a clock fitted through marks takes a
          device's own changes for a clock; a verdict needs what is left over, not only
          signs.
  - [ ] The treble knob's reference is the owner's ZO FS (2026-12-26: "that review is for
        the ZO2. i also have a ZO FS."). By its guide it has separate bass and treble
        settings; the ZO2 2.3 has no treble control. Until it is measured, the shape of
        Contour's treble is our own (decision 0260 item 4). Measure the unit's treble
        steps with the bass off, then with the bass up, at 44.1 kHz or more, and fit the
        treble as the bass was fitted. Not known: whether the "ZO3" that the owner called
        sterile is this unit.
    - [x] As high as the bass: a treble of 1 has its top at 14.9 dB, near 17 kHz, and
          leaves the bass on its curve (`contour_test`). The owner (2026-12-26): "set the
          same peak limit for treble as bass."
    - [ ] The README's worst cases (13.8, 16.8, 19.4, 17.2 and 23.4 dB) came from scratch
          programs: a small one in `research/projects/smartvektor/` computes them again.
- [ ] Validate the first EQ profile and EQ-01 to EQ-04 in the code (decision 0083).
      Open: hardware curve calibration, measured precision costs and the owner's sound
      choice. General profile and graph acceptance stay open.
- [ ] ZD-01 and ZD-02 (digitization review). Compare execution forms and precision with
      the coefficients actually stored, choose error budgets and a mapping at equal
      frequency, and test transients and control movement. The probes so far prove
      research counterexamples, not a kernel.
- [ ] F2 and F4: reference comparisons and owner listening before the two-control
      default is frozen (SF-06, HZ-02, HZ-03). The ideal topology is neither a recovered
      production unit nor an established source of the character.
- [ ] F0 and F3: the target's identity and calibration (SF-05, HZ-01, HZ-04, HZ-05).
      Needs a ZO unit's behaviour or bill of materials, or calibrated captures. Exact
      hardware fidelity is unproven.

## 6. Contour in Windows' own audio path

The owner (2026-12-25): "add to the plan: the contour library as an EFX CAPX APO". What
follows is Claude's reading and plan for it.

An audio processing object (APO) is a COM object in a DLL that Windows' audio engine loads
and calls for each block. An EFX, an endpoint effect, works on the finished mix of one
output, so a listener hears `contour` on all that the machine plays there. CAPX is the
Windows 11 set of APO interfaces (build 22000 and later): settings, notifications,
threading and logging. Facts below without a mark are from Microsoft's pages, read
2026-12-25: [architecture](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture),
[implementing](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects),
[Windows 11 APIs](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/windows-11-apis-for-audio-processing-objects).

Two parts, so that the second effect costs a page of code: a library in `hal/windows/`
that makes an APO of any chain of `audio`, and the product, a DLL with `contour::enhancer`
in it. It belongs to the Windows PC's lead. The software needs no driver, and is worked on
since 2026-12-25, ahead of M18 (the owner: "it can likely be worked on independently. lets
start a background task working on it right now."); what installs into Windows waits for
the owner.

- [ ] A decision record first, with the questions that the pages leave open:
      - How it gets onto an output that has another vendor's driver. Microsoft describes
        one way, an extension INF beside the driver, and says that an APO is registered for
        each driver and not globally. Equalizer APO works on other vendors' outputs (from
        general knowledge, not looked up); how, and what breaks on Windows 11, is to be
        read up. `PKEY_CompositeFX_EndpointEffectClsid` holds several EFX on one output
        (since Windows 10 1803); a pack of ours may still take the place of the vendor's.
      - What the audio engine's process accepts: which signature a DLL needs, and what
        stops working (protected content) without one.
      - What passes an EFX by. It is applied to raw streams too; exclusive mode and
        hardware offload are not in the pages that were read.
      - Which headers and import libraries the `windows-clang` toolchain has. The
        interfaces are implemented here, not taken from Microsoft's sample base class.
      - [x] Written as a proposal: decision 0254, with the lead's changes of 2026-12-25.
      - [ ] What reading could not settle, and the virtual machine must: whether Windows
            takes an effect pack that is not Microsoft's, whether a pack may hold an EFX,
            and which signature the engine asks for. The record has the experiment as a
            list of steps, and what we do in each outcome.
            - [x] Asked on 2026-12-25: "May I install `swtpm` in WSL and set up a temporary
                  Windows 11 test machine with a local account from that ISO, using test
                  mode inside it if needed?" The owner: "yes you may create a windows test
                  image".
            - [x] The machine and the steps as one command, `tools/winvm/`, shown as far as
                  that goes without a Windows.
            - [x] The run, on 2026-12-25 with Windows 11 Enterprise 26300.9457, whose ISO
                  the owner downloaded. An extension INF for the sound card works, as an
                  EFX, with a certificate of our own, Secure Boot on and no test mode, also
                  beside another effect. The engine does not ask for a signature of the DLL.
                  A pack of ours is installed and not loaded, as an EFX or as an MFX. The
                  record has the numbers under Evidence.
            - [ ] Why Windows does not take a pack of ours. Six ways to write it were tried,
                  on two cards. Without a pack, each card needs its own installation.
            - [ ] Spatial sound (step 8), which a person has to switch on in the machine.
            - [ ] Sound of 5.1 and 7.1 through the effect in Windows: QEMU records two
                  channels at most, so only that the effect is loaded there was seen.
            - [ ] What was not tried in Windows: hours of sound, sleep, a change of the
                  format or of the output, protected films and music, a vendor's effect that
                  is named without a list, and a card that leaves the volume to Windows.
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
      - [ ] An effect that began with a setting that it cannot have stays off until the
            output starts anew, also when the knob is turned back.
- [ ] The knobs: bass, treble and `hold` in decibels, kept in the CAPX property store, so
      that they last over a restart, and turned while music plays without a click, by the
      chain's own ramps. On and off through `IAudioSystemEffects3`, by which Windows can
      show the effect. A boost can go over full scale: decide with a measurement whether
      `audio`'s limiter ends the chain by default. A window with the knobs is a later item;
      a command-line program that sets them comes first.
      - [x] The knobs, the strength, on and off, from the store's interface to the audio
            thread, and `settings<Effect>` for a program, against a store of the test's.
      - [x] `default_output()`, `outputs()` and `installed()`: the outputs of a computer,
            read only, for `settings`.
      - [x] The store of a real output: a program without administrator rights turned the
            bass, heard while a tone played and after a restart. The installation has to
            declare the store (decision 0254 item 11).
      - [x] The command-line program, `contour.exe`: `status`, the knobs, strength, on and
            off, for an output by its name. It installs nothing.
      - [ ] `contour install` and `contour remove` (decision 0254 items 17 to 19), for the
            card of one output: built, and tried in the virtual machine (0254, "The
            installer in Windows"). Partial: the gaps below.
            - [x] A maker's effect that its driver names alone, without a list: a stream or a
                  mode effect is heard beside ours; an endpoint effect hides ours, and one
                  named only in the way of Windows Vista falls silent, so both are refused.
            - [x] The files are signed on a listener's computer without the Windows SDK, by
                  PowerShell's calls. The key cannot be exported and is deleted after the
                  signing, and the computer trusts the certificate only while Windows takes
                  the packages; it plays without either, also after a restart. Decided by the
                  lead: the signed driver package stays, and no entries written past it. That
                  would need no certificate, but Microsoft documents no such way, and an
                  update of the card's driver would drop it.
            - [x] The removal works after an installation that stopped at any step, after
                  the card's driver was installed again, and with the card unplugged.
            - [x] No program without rights decides what runs with an administrator's: a
                  DLL beside `contour.exe` did at first. It installs while a sound plays,
                  too.
            - [x] `contour status` says before an installation which outputs can have it,
                  and if not, why. The question names the second card of the same model,
                  what the certificate is trusted for, and what a power cut then leaves.
            - [ ] The two empty keys of the effect that stay under the output.
            - [ ] `audio_service.cpp`, the pause of Windows' audio service, has no test
                  but those in the virtual machine, and no mutation.
            - [ ] No test sees whether `vtr_carries_effect` still keeps the compiler cache
                  away: with an old DLL in the cache `contour_program_test` fails, without
                  one it passes either way.
            - [ ] A second card of the same model gets the effect too, and its volume is
                  not set back.
            - [ ] Not tried: a real card, sleep (the virtual machine has none), an HDMI
                  output whose screen sleeps, a power cut while the certificate is
                  trusted.
      - [x] The limiter: none of ours. Windows takes away what is over full scale, and a
            steady tone stays clean (decision 0254 item 10).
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
      - [ ] The same for Contour's block, with section 3's numbers.
- [ ] The installed test on a Windows 11 virtual machine with a sound device, before any
      real one: install, hear or record the difference, turn it off, remove it, and find
      the output as it was. The removal is written and tested before the installation.
      - [x] By the scripts of `tools/winvm/`: installed, recorded, removed, and the sound and
            Windows' own effects as before. The output is another one to Windows afterwards,
            and two empty keys and an empty list of certificates stay.
      - [x] Turned off while it plays there, all of it by the program that installs, and
            an hour of sound: the level stayed the same, and so did the engine's memory.
- [ ] A usage guide: a listener's program in one page, and "your own effect" in another.
      - [x] "Your own effect": the guides of `audio-effect` and `audio-effect-windows`.
      - [x] The listener's as a draft, in the README of `examples/contour-windows`.
      - [x] The listener's, true: with the program that installs, and tried in the virtual
            machine.

- [ ] What is left before the owner could install it on their own PC, in this order
      (Claude's list, 2026-12-26). A "round" is one run of the test machine, 75 minutes
      without the hour of sound.
      - [ ] **2. A look at their PC that changes nothing:** `contour status` there, which
            only reads. It says whether their card can have it, and beside which effects
            of its maker. A minute, and their word, since no program of ours has run
            there.
      - [ ] **3. A new version over an old one.** Today it is a removal and an
            installation: the sound stops twice, all that was set is forgotten, and the
            output has to be chosen again. The first weeks will have several versions. One
            batch: the program and the DLL change places while the audio service rests,
            the driver package stays; and a round.
      - [ ] **4. The way back when there is no sound,** for somebody who cannot ask us:
            `contour remove` is tried after every fault that we could make, but it is
            `contour.exe` itself. Add the few lines of Windows' own tools that do the same
            without it, on the page and in the program's folder, tried in the machine with
            `contour.exe` deleted. Half a batch and a round.
      - [ ] **5. `contour` from any folder.** After the installation one types it in
            `C:\Program Files\Contour`, or by its whole path. The installation puts it on
            the path, and the removal takes it off. A few lines and one part of a round.
      - [ ] **6. How soft it gets.** The voices are 8.6 dB softer at the start and up to
            19.5 dB with everything turned up. Whoever installs it hears that first. See
            the next item.
      - [ ] Not needed for that: a window with knobs (a program of its own), a signature
            by Microsoft (only for giving it to others), protected films, which are tried
            there in a minute.
- [ ] That the effect learns how much room the music really needs. The room of today is
      for a tone at the pitch that goes up the most. At full level the website's two songs
      need nearly all of it at `orange`, still: 10.7 and 11.7 dB of 12.0 (this item said
      "about 3 dB" until 2026-12-26, which was wrong). Of 37 songs with much bass the
      middle one needs 10.1 dB and the highest 11.7. With "Deeper as it rings" it is 13.6
      and 15.2 of 18.5, with "Deeper as it hits" 14.6 and 16.3 of 19.5; a tone of full
      scale at 20 Hz that is held reaches 18.4 of the 18.5. So a learned level gives about
      1 dB at still for a loud record, 4 dB with a movement, and 4 to 8 dB for the two
      songs where a service turns them down to -14 LUFS.
      - The owner's words: "in vtr this can hopefully be done by composing some libraries
        together. in a UI it can be configurable probably." And after listening to four
        ways: "Contour should have Z as a mode optionally. this seems like something
        handled via another library though - Contour flows floating point into that, and
        that thing applies the -3dB + smooth reduction if more is needed. no need to
        "remember"." (2026-12-26) Z begins 3 dB down, and sinks by about 1 dB a second
        when a peak goes over full scale. A design with four ways and a memory was built
        and taken out (decision 0264, "Alternatives").
      - [x] The design: decision 0264, `headroom` in `audio`, an effect that goes behind
        any effect that boosts.
      - [x] `headroom` with its tests, a fuzz target, a shelf as its second user and a
        benchmark.
      - [x] The mode in `contour-windows`, `contour level loud`, beside today's, which
        stays the default. The first loud beats into Windows' own limiter are recorded in
        the machine: it comes back more slowly than the page's stand-in did (decision
        0264, "Evidence").
      - [x] The mode on the website's page of Contour (phase 12q, "Contour's page can play
        at a loud level").
      - [x] Benchmark numbers of `headroom` and of the effect at a loud level in the two
        READMEs (2026-12-27, a quiet window). The third stage stays in the chain at the
        steady level too. Against the gain and the enhancer alone, which have no such
        stage, the effect took 1.3 µs more before it and 1.3 with it at 48 kHz, and 5.1
        and 5.5 of 40 at 192 kHz (two windows, a day apart).
      - [ ] The tighter room for the movement, 16.2 and 17.3 dB at `orange` (decision 0264
        item 8): waits for the owner. The other places of the knobs are to be measured.

**The owner's:** a try on their own PC (it changes how that PC plays sound, needs
administrator rights and a certificate of ours that the whole PC then trusts, and is only for
after the installer and the virtual machine); Microsoft's signature, which their own PC does
not need, but which handing Contour out to others does (decision 0254, risk 1); and how it
sounds.

## The owner's part (from phase 15)

Moved back from phase 15's "The owner's items" on 2026-12-17, when the phases were
aligned with the milestones: the owner's listening and sound choices, each stopped above
at a candidate with its measurements ready. They are M18's, like the rest of this phase.

- From phase 15, The owner's items:
  - [ ] Listening (phase 13d): the owner's listening and sound choices, each item stopped
        in 13d at a candidate with its measurements ready:
        - comparative listening of the feedforward dynamic band and onset relief against
          static cuts and sustain reduction without onset relief;
        - the control model's strength endpoints, settled on example configurations;
        - the cause of the desired "more analogy" character, and the selected character's
          perceptual thresholds;
        - default changes, made on the artifacts and the owner's preference;
        - the first EQ profile's sound choice;
        - F2 and F4: the owner's listening before the two-control default is frozen.
- From phase 13d, A cooler bass boost, without texture (the owner, the same day: "how to make an even cooller bass boost?"):
  - [ ] The owner hears the library's own version on the website's page.
- From phase 13d, In contour-windows:
  - [ ] Nobody has heard it through Windows.
- From phase 13d, Contour is as strong as the ZO in the library, contour_wav and contour-windows (decision 0260):
  - [ ] The owner has not heard the library's own yellow, orange and red.
- From phase 13d, The knobs: bass, treble and hold in decibels, kept in the CAPX property store, so that they last over a restart, and turned while music plays without a click, by the chain's own ramps:
  - [ ] How Windows' limiter treats music with loud bass, by listening.
- From phase 13d, What is left before the owner could install it on their own PC, in this order (Claude's list, 2026-12-26):
  - [ ] **1. What they listen on.** One question. Bluetooth is refused today, and an
        HDMI output is not tried. Everything below is for a sound card or a USB
        device.
  - [ ] **7. The first installation on a real card,** with the owner beside it:
        install, listen, restart, remove, look. All sound stops for some seconds,
        twice. Half an hour of theirs. A real card, sleep, and a screen that takes its
        sound along cannot be tried anywhere else.
- From phase 13d, That the effect learns how much room the music really needs:
  - [ ] The owner listens to the loud level through Windows' own limiter, or its words
    `steady` and `loud` change.
