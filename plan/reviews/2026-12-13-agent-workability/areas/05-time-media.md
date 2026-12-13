# libraries/time and libraries/media: agent-workability notes

Checkout: `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Paths below are relative to it.
Read-only; nothing was built or run.

## Coverage

**Read in full**
- gpsdo: `README.md`, `discipline.hpp`, `monitor.hpp`
- estimation: `clock_model.hpp`
- servo: `README.md`, `actuator.hpp`, `pi.hpp`
- stability: `streaming.hpp`
- contour: `README.md`, `model.hpp`, `dynamics.hpp`
- audio-process: `README.md`, `cascade.hpp`, `serial.hpp`
- audio-dynamics: `README.md`, `processor.hpp`, `control.hpp`
- filter-design `design.hpp`, `bands.hpp`; signal-filter `section.hpp`; gain-curve `compression.hpp`; signal-envelope `envelope.hpp`
- `plan/phase-13d-audio.md`

**Read in part**
- gpsdo `compensation.hpp` (1-260), `pps.hpp` (1-60), `tests/gpsdo_test.cpp` (1-95 and all case names)
- servo `two_dac.hpp` (1-300)
- stability `README.md` (1-130), `confidence.hpp` (1-230), `tests/edf_reference.inc` (head)
- estimation `kalman.hpp` (1-60), `regression.hpp` (the `rls` class)
- color `README.md` (1-140), `space.hpp` (1-260), `hdr.hpp` (1-90), `difference.hpp` (1-60), test case names
- hatproto `README.md` (1-60), `frame.hpp` (1-80), `error.hpp`, `text.hpp` (1-160)
- nmea `README.md` (1-50); clocksim `clocksim.hpp` (1-75); timebase `instant.hpp` (1-70); robust `README.md` (1-50); oscillator `model.hpp` (1-40)
- audio-process `tests/test.cpp` (1-60) and `CHANGELOG.md`; every media test's case names
- every README's section headings and status line; every `CMakeLists.txt` target line

**Not opened** (the depth asked for on gpsdo, stability and color was not fully reached)
- gpsdo `clock_ensemble.hpp`, `capture.hpp`, `characterize.hpp`, `ensemble.hpp`
- stability `total`, `theo`, `windowed`, `mtie`, `gcodev`, `davar`, `holdover`, `history`, `ratio`, `telemetry`
- color `convert`, `gamut`, `format`, `interpolate`, `signal`
- hatproto `payloads`, `config`, `crc32c`; nmea headers; robust headers; timebase `clock_map`, `fixed`, `timescale`
- audio-transition, audio-meter, audio-sample and wav headers (only their comment lines were listed with `rg`)
- READMEs of clocksim, estimation, oscillator, timebase and the seven small audio libraries beyond their headings and grepped lines
- all benchmarks, examples, fuzz targets and most test bodies

## Summary

The slice holds two different code bases. The time libraries and `color` put the theory at the code: file headers give the model, the formulas, the units and the paper (`clock_model.hpp:1-18`, `streaming.hpp:1-20`, `two_dac.hpp:1-59`, `hdr.hpp:1-14`). Their weakness is the READMEs: `gpsdo/README.md` is 426 lines, of which about 170 are one run-on "Verification" narrative full of measured numbers and review ids.

The eleven audio libraries are the reverse. Their headers are almost comment-free (1 to 3% comment lines against 16 to 26% in time), with no file header, private members first and no `[[nodiscard]]`. All contracts live in dense README prose that also narrates history. The worst single spot for an agent is `contour/model.hpp:22-37`: a circuit transfer function written as bare component values and letters `a` to `e`, with no schematic reference, units or derivation.

The second structural problem is the audio stage protocol: about 13 duck-typed member names probed with `requires`, described by a four-name comment. The twelve-library granularity gives small contexts (six files, about 600 lines, for the whole bass-dynamics path), but the boundaries are written nowhere near the code.

Best in slice: `two_dac.hpp`, `color/README.md`, `hatproto/error.hpp`. Worst: `contour/model.hpp`, `audio_process/cascade.hpp`, the gpsdo README's Verification section.

## Findings

### 1. Audio headers carry no contracts; the README is the only documentation (high)

Comment-line share of public headers, counted with `rg -c '^\s*//|\s//\s'` over each component's `include/`:

| Area | Components | Share |
|---|---|---|
| time | clocksim 25%, gpsdo 25%, servo 26%, timebase 22%, oscillator 21%, stability 19%, estimation 17%, nmea 16%, robust 16%, hatproto 12% | 12 to 26% |
| media, non-audio | color 18% | 18% |
| media, audio | audio-dynamics 1%, audio-transition 1%, audio-meter 2%, audio-process 2%, audio-sample 2%, signal-envelope 3%, wav 3%, gain-curve 6%, contour 7%, filter-design 8%, signal-filter 14% | 1 to 14% |

- `audio_process/cascade.hpp` is 367 lines with three comments (`:90`, `:98-99`, `:122-123`).
- `audio_dynamics/processor.hpp` is 233 lines with four.
- What `strength`, `gain` and `budget` mean, what `progress::consumed` means on failure, and that `fault_` holds `error::unbound` as its no-fault value are only in `audio-process/README.md:10-67`. That is one block of prose with no per-symbol anchor.

Recommendation: each audio header gets a file header (what it is, units, the stage contract) and one line per public function. The README keeps the overview and stops being the API reference.

### 2. `contour::prepare` is an undocumented circuit (high)

`libraries/media/contour/include/vtr/contour/model.hpp:22-37`:

- `r1 = 10000, r3 = 1000, r4 = 100000, r6 = 10000, r7 = 100`, `c1 = 1e-6 ... c6 = 100e-12`, with no units and no schematic.
- `load = 32 * c2` is a time constant (presumably a 32 ohm load times C2) named `load`.
- `a, b, c, d, e` are RC products. The cubic passed to `factor_cubic` has no derivation.
- `bilinear(..., rate, true)` ends in an unnamed boolean (`first_order`, `filter_design/design.hpp:12`).
- The file comment says "Figure-3 values" without naming the patent or the research document.
- `rb = 200 + 99900 * knobs.bass` matches the README's "100..100000 ohms plus the hypothetical 100-ohm series resistors" only after working out 100 + 100.
- The `[0, 1]` range of `controls` is enforced at `:19-20` but stated nowhere.

An agent asked to change a component value or add a pole cannot check its work against anything here.

Recommendation: a header comment with the topology (which element is where), the four section transfer functions in s, units, and the path of the research file that derives them. Name the constants (`load_ohms * c2`). Replace the boolean with two functions or an enum.

### 3. The wet-stage protocol is duck-typed, wider than documented, and fails closed silently (high)

`cascade.hpp:98-99` says a stage implements `valid`, `aliases`, `reset`, `process`. The code also probes or requires:

- `fault_detail`, `validate`, `alias_fault`, `last_fault` (`:54`, `:152`, `:158`, `:340`)
- `ready` (`:195`), `conflicts` (`:222`), `same_configuration` (`:235`), `conflicts_region` (`:247`)
- in `serial.hpp`: `conflict_with` or `conflicts` plus `conflict_fault` (`:23-26`)

That is about 13 names and no C++ concept. A stage written to the four-name comment compiles, but `ready()` returns false forever (`:197-198`), `conflicts` returns true (`:225`) and `same_configuration` false (`:238`). The README spreads the rest over lines 28-63.

Three implementers exist: `contour::dynamics_stage` (`contour/dynamics.hpp:7-55`), `serial_stage`, and the test's `test_stage`. They are kept in step by hand.

Recommendation: two concepts, `wet_stage` and `detailed_wet_stage`, in `cascade.hpp` with every member listed, and a `static_assert` in each implementer.

### 4. Historical-compatibility scaffolding in a 0.1.0 library (medium)

- `cascade.hpp:84-96` specializes `basic_progress<no_stage_detail>` to "Preserve the original four aggregate elements".
- `audio-process/tests/test.cpp:7-23` asserts `sizeof(cascade) == sizeof(pre_detail_cascade_layout)` and positional initialization.
- The README says "the earlier positional bind overload remains supported" and "retains its non-template process signature, layout" (`README.md:43-54`).
- `serial.hpp:23-26` keeps an "earlier `conflicts`/`conflict_fault` protocol".

Nothing has shipped. An agent adding a field to `cascade` hits a static assertion about a layout from two days earlier, with no stated consumer.

Recommendation: delete the compatibility layer, or state who depends on it. If the real invariant is "the unselected path has no stage fields", assert that with the footprint tool, not a shadow struct.

### 5. dB conversions are unnamed 19-digit literals in three places, power and amplitude mixed (medium)

- `gain_curve/compression.hpp:61`: `0.1151292546497022842` (ln 10 / 20, amplitude)
- `audio_dynamics/control.hpp:98`: `0.2302585092994045684` (ln 10 / 10, power)
- `audio_dynamics/control.hpp:166-167`: `4.3429448190325182765` (10 / ln 10, power)

None has a comment. Whether a `_db` value is a power or an amplitude ratio is only in `audio-dynamics/README.md:98-99`. Time code names or annotates its equivalents (`total.hpp:232` `// 1 / (3 ln 2)`, `hdr.hpp:25-29` named `pq_m1..c3`).

Recommendation: `power_db_to_linear`, `linear_to_power_db` and `amplitude_db_to_linear` in one place (gain-curve), each with the convention in a comment.

### 6. A corrected claim was propagated to one of four comments (medium, verified)

`estimation::rls` with per-parameter priors only caps the diagonal of P (`regression.hpp:199-206`). Nothing pulls theta toward `theta0`.

- `gpsdo/compensation.hpp:48-50` says so: "They are not a zero-mean prior: nothing pulls the coefficients back (review M3T-16)".
- Three other comments still state the old belief:
  - `regression.hpp:180-183`: "stays near its prior"
  - `servo/actuator.hpp:202-204`: "stay near zero instead of absorbing the constant"
  - `oscillator/model.hpp:11-12`: "stay at their prior (zero-mean, `tempco_sigma`)"
- The config fields are still called `tempco_prior` and `tempco2_prior` (`compensation.hpp:51-52`).

An agent reading `actuator.hpp` alone designs on a restoring force that is not there.

Recommendation: fix the three comments and rename the fields `tempco_cap`. More generally, when a review changes what a primitive is understood to do, grep its callers' comments.

### 7. gpsdo's loop silently assumes one update per second (medium, verified)

`discipline_config::tau` is configurable (`discipline.hpp:39`), but the code counts updates and calls them seconds:

- `seconds_ % 60`, and `60.0 * (size - 1)` in the warm-up drift estimate (`:265`, `:273`)
- `lock_dwell`, `warmup_min`, `warmup_max`, `holdover_after` are documented "seconds" (`:55-60`)
- `feedforward_config::learn_after`, `use_after`, `block` likewise (`compensation.hpp:46-47`, `:61`)
- `monitor_config::recover` is in samples, and silently clamped to the 128-entry window (`monitor.hpp:129-131`); the config comment gives no maximum

The README says "`tau` = 1 s by default" (`:181`) as if other values worked.

Recommendation: state "one update per second; tau is the model's interval and must be 1" at the config, or convert the counts.

### 8. Filter covariance resets are magic numbers (medium)

- `discipline.hpp:91`: `diagonal({1e-6, 1e-12, 1e-18})`
- `discipline.hpp:152`: `{4R, 1e-18, 1e-26}`
- `discipline.hpp:168`: `{4R, 1e-14, 1e-20}`
- `monitor.hpp:60`: `nis_(1, 1e-3)`
- `monitor.hpp:151`: `1.4826` (the MAD-to-sigma factor, unlabelled)

`warmup_noise{0.0, 1e-22, 1e-24, 1e-23}` (`discipline.hpp:43`) and the test's `c.ocxo = {0.0, 1e-24, 1e-27, 1e-36}` are positional initializers of `clock_noise {r, q1, q2, q3}`. The reader must open `clock_model.hpp:29-34` to know which is which.

Units are otherwise good in this file; these are the exceptions. Recommendation: named constants with the standard deviation they stand for ("1 ms, 1e-6, 1e-9/s"), and designated initializers for `clock_noise`.

### 9. Review ids in code and READMEs, some unresolvable from the review folder (medium)

Counted with `rg -c '\b(NM|M3T|P13T|...)-[0-9]+\b'`:

- code and tests: gpsdo 23, stability 15, servo 5, color 4, oscillator 3, robust 2, estimation 1; the audio libraries 0
- gpsdo README: 11
- most frequent: `M3T-1` (11), `NM-17` (10), `NM-9` (7), `NM-1` (7)

`NM-17` appears in no file under `plan/reviews/`. `rg -l 'NM-17' plan design` finds only `plan/done/phase-08-second-arch-m3.md`, `plan/phase-13-precision-time.md` and decision 0055. Color test names carry ids too (`color_test.cpp:821-931`, "(R-C3, R-H1)").

Most of these comments also say the thing, so the id is redundant, not harmful (`actuator.hpp:83`, `pi.hpp:40`). The harm is in the README narrative, finding 10.

Recommendation: keep the sentence and drop the id in code. Ids belong in commit messages and plan files.

### 10. Time READMEs: "Verification" is a lab notebook, and `## Files` is missing or stale (medium)

- `gpsdo/README.md:257-394` is about 140 lines of semicolon-joined results ("0.657 of the best clock alone (filter's own 0.635, theory sqrt(1/2.5) = 0.632; 250 runs ...)"). The whole README costs about 12k tokens to load. The orientation part is lines 1-130.
- `gpsdo/README.md:131-141` `## Files` omits `capture.hpp` (538 lines) and `pps.hpp` is listed but `capture.hpp` is not: seven of eight headers. Verified against `ls include/vtr/gpsdo`.
- No `## Files` at all in clocksim, estimation, oscillator, servo or stability (12 headers), nor in ten of the eleven audio libraries. Checked with `rg '^## ' */README.md`.
- `confidence.hpp:1-23` indexes its functions but omits `n_cornered_hat` (`:617`).

Recommendation: move measured results to `VERIFICATION.md` (or the test file's header) and keep a five-line summary. Let a lint check `## Files` against `include/`.

### 11. Media granularity: small contexts, but boundaries only in a plan file (medium)

Dependency edges, from the `vtr_library` lines:

- signal-filter ← filter-design, audio-process, audio-dynamics
- signal-envelope, gain-curve ← audio-dynamics
- audio-process ← audio-transition, contour
- audio-dynamics, filter-design ← contour
- audio-sample ← wav
- audio-meter stands alone

Help: the whole bass-dynamics path is `compression.hpp` (66 lines), `envelope.hpp` (56), `control.hpp` (189), `prepare.hpp` (43), `processor.hpp` (233) and `contour/dynamics.hpp` (57). That is cheap to load.

Hurt:
- Each library carries seven satellite files. gain-curve is 66 lines of header against a 57-line README plus CMake, changelog, benchmark, example and test.
- The boundary rules ("control has no filter dependency", "contour's default header carries no dynamics") are scattered over READMEs. There is no `libraries/media/README.md`. The only map is one table cell in `libraries/README.md:19` and the 1,439-line `plan/adhoc/smartvektor-patents.md`.
- A cross-cutting change touches several components: dB conventions (finding 5), the error enums (see the table below), and the bind/alias/ready lifecycle, which is reimplemented in `cascade.hpp:125-178`, `processor.hpp:99-147` and audio-transition.
- Four README paragraphs are pasted between components: `rg -c` for four boilerplate sentences finds them in 7 READMEs (4 each in audio-process, contour, filter-design).

Recommendation: keep the split. Add `libraries/media/README.md` with the dependency graph, the one-line responsibility of each and the shared conventions (frames, dB, lifecycle, error naming), and delete the pasted paragraphs in its favour.

### 12. Names that mislead (low to medium)

- `error::unbound` doubles as "no fault" after `reset()` on a bound processor (`processor.hpp:157`, `cascade.hpp:114`). `contour/dynamics.hpp:15-16` has to translate it to `invalid_state`.
- `work_.energy` holds per-group power, then is overwritten with linear gain (`processor.hpp:208`, `:221`).
- `feedforward_config::tempco_prior` is not a prior (finding 6).
- Target `gpsdo_ensemble_test` runs `clock_ensemble_test.cpp`. The class `ensemble` (the older fixed form) is tested in `gpsdo_test`.
- `stability::adev<K>` and its siblings are named for deviations, but the primary accessor is `variance(i)`.
- Media target names drop or keep the prefix at random: `dynamics_test`, `envelope_test`, `sample_test` (but `audio_sample_fuzz`), against `audio_meter_test`, `audio_process_test`.
- Source files are `tests/test.cpp`, `benchmarks/bench.cpp`, `examples/example.cpp` in ten audio libraries, so a file name in a log or a search result does not identify the component.

### 13. Tables generated by a test-directory script live in production headers (low)

`stability/tests/edf_reference.py --fit|--theo1|--bias` generates the fits and the 585-value Theo1 table in `confidence.hpp` and the bias table in `total.hpp`. The headers do say so (`confidence.hpp:286`, `:440`; `total.hpp:244`), which is the right practice. The `.inc` files are marked "Generated by". `color_test.cpp:49-53` likewise embeds `tests/reference.py` output.

No check ties table to script. I did not verify whether the tables are current.

Recommendation: a ctest or lint step that reruns the script and diffs the output.

### 14. Two NMEA sentence writers (low)

`hatproto/text.hpp:75-160` has its own `detail::sentence` (XOR checksum, `hex_digit`, reserved characters, 82-character limit). `nmea/writer.hpp` does the same, and the nmea README's own example writes a `$PVTRS` sentence (`nmea/README.md:33`). hatproto depends on `core` only, so this is probably deliberate independence, but neither file says so.

Recommendation: one sentence in `text.hpp` saying why it does not use `nmea::writer`, or use it.

## Wrong or stale comments and docs

| path:line | says | code does |
|---|---|---|
| `libraries/time/estimation/include/vtr/estimation/regression.hpp:180-183` | an unexcited parameter "stays near its prior" | only caps P's diagonal (`:199-206`); theta is never pulled to theta0 |
| `libraries/time/servo/include/vtr/servo/actuator.hpp:202-204` | unexcited coefficients "stay near zero" | same; contradicted by `gpsdo/compensation.hpp:48-50` |
| `libraries/time/oscillator/include/vtr/oscillator/model.hpp:11-12` | c1, c2 "stay at their prior (zero-mean ...)" | same |
| `libraries/media/audio-process/include/vtr/audio_process/cascade.hpp:98-99` | stage protocol is `valid`, `aliases`, `reset`, `process` | also probes `ready`, `conflicts`, `same_configuration`, `conflicts_region`, and the detailed set; without `ready` the cascade is never ready (`:195-198`) |
| `libraries/time/gpsdo/README.md:131-141` | `## Files` lists seven headers | eight exist; `capture.hpp` is missing |
| `libraries/time/gpsdo/include/vtr/gpsdo/discipline.hpp:55-60` | `lock_dwell`, `warmup_min`, `holdover_after` in "seconds" | counts of `update()` calls; equal to seconds only at `tau = 1` |
| `libraries/time/stability/include/vtr/stability/confidence.hpp:1-23` | header index of the file's functions | omits `n_cornered_hat` (`:617`) |
| `libraries/time/servo/include/vtr/servo/actuator.hpp:76-77` | "prior: frequency c0 at mid-scale and a nominal pull" | there is no c0 argument; the prior c0 is always 0 (`:88`) |
| `libraries/media/audio-process/README.md:96` | "independent review are tracked for the current change" | a statement about a past change in progress, not about the code |

Sampled and found correct: `discipline.hpp:13` steering law against `:188`; `contour/model.hpp:10` knob range against `:22`; `gpsdo/README.md:180` window sizes against `monitor.hpp:174-178`; `pi.hpp:9-11` gains against `:27-28`; `section.hpp:1` denominator sign against `:59`.

## Public-API comment coverage

Estimates by reading the public declarations; not a tool count.

| Component (file) | Has a what-it-does comment | Of those, enough to call without the body | Basis |
|---|---|---|---|
| gpsdo `discipline.hpp` | about 80% | about 85% | 22 of 27 config fields carry units; 5 trivial getters bare; `steering()` has no sign or units |
| gpsdo `monitor.hpp` | about 85% | about 90% | header table of fault kinds; `assess` itself has no comment |
| servo `actuator.hpp`, `pi.hpp`, `two_dac.hpp` | about 90% | about 90% | every config field has unit and valid range (`two_dac.hpp:70-87`) |
| stability `streaming.hpp` | about 85% | about 90% | formulas in the header; kernels' members covered by one comment (`:44-45`) |
| color `space.hpp`, `hdr.hpp`, `difference.hpp` | about 90% | about 90% | standard cited per definition; asymmetry stated (`difference.hpp:19`) |
| contour `model.hpp`, `dynamics.hpp` | about 15% | 0% | one block comment; `prepare`, `error`, `dynamics_stage` members bare |
| audio-process `cascade.hpp`, `serial.hpp` | under 10% | 0% | about 30 public names, 4 comments |
| audio-dynamics `control.hpp`, `processor.hpp` | under 10% | about 50% | names carry units (`_seconds`, `_db`), which rescues the config structs |

## Inconsistencies between components

| Job | Variants | Suggested standard |
|---|---|---|
| Error enum | time: `enum class error : std::uint8_t` with a comment per enumerator and `to_string` (`hatproto/error.hpp:10-41`). audio: bare `enum class error`, no comments, one per library (11 of them) | the hatproto form |
| Same failure, different name | `short_storage` (audio-process) / `storage` (audio-dynamics); `arithmetic_overflow` / `overflow` / `unrepresentable`; `malformed_view` / `malformed_frame` | one vocabulary in a media README |
| Result convention | `std::expected` (stability, hatproto, nmea, timebase, gpsdo capture, all audio); `bool valid` in a sample struct (`pps.hpp` `phase_sample`); status enum inside the value (`two_dac_codes::status`); silent hold plus counters (`pi_controller`, `nco_actuator`) | `std::expected` for refusals; counters only for per-sample hot paths, and say so |
| README sections | "Performance" (7) / "Benchmarks" (3) / none (11 audio); "Ownership, cancellation, allocation" / "Ownership" / "Ownership and lifecycle"; "API" / "API entry points" / none; "Files" in 6 of 22 | color's set: API entry points, Files, Not supported, Ownership, Limits, Known hazards, Verification, Performance |
| README first lines | time: `Status ... Decision NNNN.`; audio: `Target vtr::x, include <...>` and no decision, though decisions 0082 to 0085 exist | both: status, decision, target, include, namespace (nmea's line 3 does this) |
| Footprint gate name | `gpsdo_footprint`; `audio-process_footprint` (hyphen and underscore) | one spelling |
| File names | `tests/<lib>_test.cpp` (time, color, signal-filter); `tests/test.cpp` (10 audio) | `<lib>_test.cpp` |
| Class layout | time: public first, `[[nodiscard]]` (133 in gpsdo, servo and color); audio: private first, no `[[nodiscard]]` (0) | time's |
| File header comment | time and color: every header; audio: only `section.hpp` | required |
| Where benchmarks are recorded | time: a table with date, machine and load; audio: "pending", plus refusal logs in the README (`audio-dynamics/README.md:143-144`) | table or one line "not measured"; refusal logs go to the plan |
| Config validation | `static valid(config)` (two_dac); free `valid(config)` (audio); `sanitized()` silent clamp (`compensation.hpp:140`); none (`discipline_config`) | a `valid()` beside every config struct |

## Duplicated helpers

| Helper | Copies |
|---|---|
| splitmix64 `struct rng` | `time/robust/tests/robust_test.cpp:19`, `time/estimation/tests/estimation_test.cpp:17`, `time/hatproto/tests/hatproto_test.cpp:39`, `time/servo/tests/servo_test.cpp:13`, `time/servo/tests/two_dac_test.cpp:17`, `time/timebase/tests/timebase_test.cpp:14`, `media/color/tests/color_test.cpp:19`, `time/stability/tests/series.hpp:10`; the library one is `clocksim::normal_source` (`clocksim.hpp:36`). `tools/testing` has none |
| Normal deviates (Marsaglia polar) | `stability/tests/total_edf_test.cpp:31`, `stability/tests/confidence_test.cpp:20` (its comment explains why it is local), `clocksim.hpp:46` |
| NMEA sentence writer and checksum | `hatproto/text.hpp:75-160` and `nmea/writer.hpp` plus `nmea/framer.hpp:20` |
| Dry/wet blend and range check | `cascade.hpp:323-330` and `:345-352`, same file |
| Region list for alias checks | `processor.hpp:19-28` and `:123-131`, same file |
| Bind, alias, ready, conflicts lifecycle | `cascade.hpp:125-251`, `audio_dynamics/processor.hpp:40-147`, audio-transition (not read) |
| Least-squares line fit by running sums | `gpsdo/monitor.hpp:136-146`, `gpsdo/compensation.hpp:243-246`, `servo/two_dac.hpp:287-300`; `estimation/regression.hpp` already has a regression class |
| Insertion sort for a MAD | `gpsdo/monitor.hpp:159-169`, although `robust/rolling.hpp` provides median and MAD (for int64; the gap may be the reason, but it is not stated) |

## Good exemplars

- `libraries/time/servo/include/vtr/servo/two_dac.hpp:1-59`: model, recentring rule, the bound as an inequality, calibration and saturation, before any code. `:70-87`: every config field with its unit and valid range on the line.
- `libraries/time/estimation/include/vtr/estimation/clock_model.hpp:1-18`: state, transition, Q(tau) and the Allan-variance identity with the paper cited. An agent can check `clock_process_noise` against the comment line by line.
- `libraries/time/stability/include/vtr/stability/streaming.hpp:10-20`: each estimator's exact formula, its normalization, which results are dimensionless and which are in phase units, and the source.
- `libraries/media/color/README.md:29-78`: "API entry points" by header, then "How conversion works" in ten lines. `space.hpp:118-120` and `:167-171` say which standard's digits are used and why they differ.
- `libraries/time/hatproto/include/vtr/hatproto/error.hpp:10-19`: one error enum, each enumerator with its meaning.
- `libraries/media/audio-dynamics/include/vtr/audio_dynamics/control.hpp:39-42`: units in identifiers (`fast_seconds`, `onset_width_db`). This is the one audio convention the time code should adopt (`discipline_config::tc_lock`, `lock_phase`, `max_slew` rely on trailing comments).
- `libraries/media/signal-filter/include/vtr/signal_filter/section.hpp:41-43`: a comment that tells the next editor what not to "simplify" and why.

## Suggested rules or checks

1. **Header rule (new-library skill and a lint).** Every public header starts with a comment giving what it is, the units and sign conventions, and the source (paper, standard, decision). Every public function and config field has a line. The lint fails a header under about 8% comment lines or without a leading comment. Eleven audio headers would fail today.
2. **Numeric-constant rule.** A literal with more than six significant digits, or a physical value, is a named constant with a unit and a source. Lint: `rg '[0-9]\.[0-9]{12,}'` outside named constants (12 hits in the slice; the three in audio are unnamed).
3. **Template protocols are concepts.** A class template that calls members of a parameter declares a concept listing them; optional members are named in the concept's comment. No `requires { ... }` probe with a silent fallback.
4. **README shape.** Fixed section set (color's). `## Files` is checked against `include/` by `ci.sh release`. Verification holds at most about 15 lines; measured numbers and mutation lists go to a file beside it. No copied boilerplate paragraphs; area-wide statements go in `libraries/<area>/README.md`.
5. **No review or plan ids in code or READMEs.** Lint for `\b[A-Z0-9]{2,4}-[0-9]+\b` in `libraries/`. The sentence stays, the id goes to the commit.
6. **When a review corrects what a primitive does, grep its users' comments.** Add to the adversarial-review skill's close-out. Finding 6 is the example.
7. **No compatibility shims before 1.0** unless the README names the consumer.
8. **Units in config field names** (`_seconds`, `_db`, `_hz`, `_per_k`), and designated initializers for structs of several doubles (`clock_noise`).
9. **Naming.** Target, test file and case prefix derive from the directory name: `audio-dynamics` gives `audio_dynamics_test`, `tests/audio_dynamics_test.cpp`, and the prefix "audio-dynamics:".
10. **Shared test RNG.** Put `splitmix64` and normal deviates in `tools/testing`, and delete the eight copies.
