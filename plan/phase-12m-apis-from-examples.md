# Phase 12m: APIs from their examples (M5c)

Added on 2026-12-23 with phase 12l, at the owner's request (quoted in full in
`plan/phase-12l-usage.md`): "for the ones where that isn't the case, we should put them
into a new phase for improving the APIs itself from the perspetive of a shippable highly
concise and understandable example."

Claude's reading: this phase takes each component that 12l graded "informed demo" and
reshapes its API until the example 12l wanted to write is the example it can write. The
example comes first, as a specification, as the collector's source does in 12i. Placement
is milestone M5c, decided by the lead (12l says why).

**Reached when** every component 12l graded "informed demo" has met the rubric of 12l
(regraded shippable, with its guide and examples rewritten to the new API), or has an
open item here that the lead closed with the reason, recorded in its guide's "Where it
stands".

## How each item runs

1. **The target example.** Written in the component's `examples/`, as its author would
   want to write it: 12l's first program and the real-world tasks, with no friction from
   12l's list. It is compiled and run in a test only once the API supports it.
2. **The API change, measured.** Each friction is closed in the library, with the
   project's invariants kept: pay-for-use (`footprint.py diff` on the programs that use
   the component and on one that links it without the changed part), no buffer waits
   (decision 0124), errors by decision 0096, three implementations of an I/O
   abstraction. A change to a public API's shape that other components share (an I/O
   concept, the executor, the error kinds) gets a decision record first.
3. **Callers converted** in the same batch: other components, the platforms, hello-web,
   the collector, the twins. The component's CHANGELOG names each breaking change.
4. **Regraded** by 12l's rubric. The guide and examples are rewritten to the new API, and
   the grade in 12l's index (libraries/USAGE.md) changes.

Work is batched by area, as in 12l. A batch starts once 12l's batch for that area has
graded its components. Batches whose components share an API (the web stack, the network
stack) go together.

## Items

- [ ] One item per component 12l grades "informed demo", added by 12l's batch, holding
      its friction list (each friction the example line that shows it and the rubric
      point it breaks) and the target example's path.
- [ ] Shared: the errors of a small library say what happened. Several components give an
      `enum class error` and no text, so each program writes the same `switch`. Components
      whose guides show it cite this item instead of asking for it alone: `wav`
      ([guide](../libraries/media/wav/USAGE.md)) and `serial-bus`'s `device_error`, by way
      of `ti` ([guide](../hal/ti/USAGE.md)). Wanted: `describe(error)` beside each
      `enum class error`, the function that a decision 0096 domain has already
      (`.claude/rules/errors.md`, "Throwing"), linked only when it is called.
      - `return "a damaged WAV file";` breaks 2: wanted `describe(used.error())`.
      - `return "nothing at this address: check the wiring and the address pin";` breaks
        2: wanted `describe(reading.error())`.
- [ ] Shared: register models where a user can include them. A model in a driver's
      `tests/` cannot be included by a program outside the repository, so nobody can test
      a program without the part. It is so for `ti` ([guide](../hal/ti/USAGE.md)),
      `sciosense`, `skyworks`, `bcm2835` and `rp2350`, whose examples include `../tests/`.
      Recommended: move each model to include/vtr/NAME/testing/ as it is. It is the tree's
      rule for a model that a second component uses (`.claude/rules/drivers.md`), and the
      GPSDO HAT's twin is that second user for some
      (`platforms/rp2350-gpsdo-hat/CMakeLists.txt`, held in
      `tools/check-deps/foreign-includes.json`).
      - `#include "../tests/tmp117_model.hpp"` breaks 5: wanted
        `#include <vtr/ti/testing/tmp117_model.hpp>`.

Each batch of 12l appends its components' items under its own heading below.

### Batch 1, core

### Batch 2, I/O and the runtime's corners

### Batch 3, the web stack

### Batch 4, the network stack, lower layers

### Batch 5, the network services

### Batch 6, security

### Batch 7, storage

### Batch 8, time

- [ ] `nmea` ([guide](../libraries/time/nmea/USAGE.md)): from a sentence to a position in
      degrees and a point in time, each in one call.
      Target example: examples/nmea_target.cpp (new): position, speed and time printed
      from a serial port in ten lines, with no arithmetic and no nested optional.
      - `double degrees(const nmea::coordinate& c) { return double(c.nanodegrees()) / 1e9; }`
        breaks 4: wanted `fix->latitude->degrees()`, in a header of its own, since the
        firmware uses no floating point here.
      - `if (!fix || fix->quality == 0 || !fix->time || !fix->latitude || !fix->longitude)`
        breaks 1: wanted `if (const auto at = fix->position())`.
      - `const auto fix = nmea::parse(s).and_then(nmea::decode_gga);` breaks 1: wanted
        `nmea::decode<gga>(s)`.
      - `sys_days day = year(date.year) / date.month / date.day;` breaks 4: wanted
        `fix->utc(released)`, which corrects the week rollover.
      - "standard types (VTG, GLL, GST, TXT and so on" breaks 4: wanted a decoder for each.
      - `if (const auto sent = w.finish())` breaks 2: the shared item on error texts.
      - Holds 3: the port, the length limit, a decoder of one's own and a machine without
        an operating system change a type or a line.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/nmea/framer.hpp framer_config`.
      - Held by the release check: `tests/fields_test.cpp`, `tests/framer_test.cpp`,
        `tests/pstm_writer_test.cpp`, `tests/sentences_test.cpp`.
- [ ] `stability` ([guide](../libraries/time/stability/USAGE.md)): an estimator that owns
      the past it looks back on, and takes its sample interval as a time.
      Target example: examples/stability_target.cpp (new): a day's record with one hole
      and one wild reading in it, printed with an error bar for each span, with no size
      and no unit worked out by hand.
      - `static std::array<stability::history<>::entry, 32768> storage;` breaks 1: wanted
        `stability::record<adev<5>>`, sized by the longest span.
      - `stability::adev<5> steadiness({1, 10, 100, 1000, 10000}, 1'000'000'000);` breaks
        2: wanted `{.sample_every = 1s}`.
      - `using history = stability::history<loss.moments>;` breaks 1: wanted no such line.
      - "gaps in the data (a missing sample must be filled by the caller or the record
        split)" breaks 4: wanted `history.skip()`.
      - "A `holdover` does not say that its history is too small" breaks 3: wanted
        `history_too_small`, as the other estimators answer, and `loss.reset(record)`.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/confidence_test.cpp`,
        `tests/total_edf_test.cpp`, `tests/windowed_test.cpp`.
- [ ] `servo` ([guide](../libraries/time/servo/USAGE.md)): a loop set up by names and
      units, that says when it is at its limit and what it refused.
      Target example: examples/servo_target.cpp (new): the first program with a time
      constant in seconds of `std::chrono`, one limit, and a line of output when the
      steering has been at its limit for a minute.
      - `servo::pi_controller steer(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);`
        breaks 3: made for a clock only, and bare numbers; wanted
        `{.time_constant = 30s, .effect = 1.0, .at_most = 500e-6}`.
      - `knob.learn(code, measured_ppm(code) * 1e-6); // set it, wait, measure, tell`
        breaks 2: at one setting the model forgets the slope (with 0.01 ppm of noise,
        three days of one a second gave the wrong sign in three runs of nine); wanted
        one that keeps what a new measurement says nothing about.
      - `seen.at_most += std::fabs(steering.output()) == 500e-6 ? 1 / 600.0 : 0;` breaks 4:
        wanted `steering.limited()`, and a count of the measurements refused.
      - `servo::sigma_delta<1> led(0, 255, 8);` breaks 1: wanted `led.next(3.1)`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `oscillator` ([guide](../libraries/time/oscillator/USAGE.md)): a model that
      says how sure it is, and whose `phase_noise` can be set alone (today that makes it
      hold on to its first guess for weeks).
      Target example: examples/oscillator_target.cpp (new): the first program with an
      uncertainty in each line, and the lines for temperatures never seen marked as such.
      - `clock.frequency(now, degrees) * 86400` breaks 4: wanted
        `clock.predict(now, degrees)` with an uncertainty.
      - `const std::array<const steadiness*, 2> both{&first, &second};` breaks 1: wanted
        `best.choose(first, second)`.
      - `using steadiness = oscillator::pps_statistics<7, 1024>;` breaks 4: 67,176 bytes
        for each oscillator, with four statistics of which the choice reads one; wanted
        only what `choose` needs.
      - `constexpr std::size_t over_16_s = 4;` breaks 2: wanted the seconds as an argument.
      - Holds 3: with or without a thermometer, with forgetting, another span or window
        and more oscillators are an argument each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/oscillator/model.hpp model_config`.
- [ ] `timebase` ([guide](../libraries/time/timebase/USAGE.md)): a moment that can be
      printed, as a date and a time of day, in UTC or at a fixed offset from it.
      Target example: examples/timebase_target.cpp (new): the first program without a
      division or a modulo, and the clock of the timer printed to the nanosecond with no
      cast.
      - `of_day / 3600, of_day / 60 % 60,` breaks 1: wanted `timebase::civil(*utc)` with
        `hour`, `minute` and `second`, or `timebase::format(*utc)`.
      - `static_cast<unsigned long long>(parts.units));` breaks 4: wanted the same
        `format`, with the number of digits.
      - `if (!utc)` breaks 2: the shared item on error texts.
      - "time zones; a moment as text" breaks 4: wanted a fixed offset at least.
      - Holds 3: another satellite system, counter width, rate or format is a name or a
        template argument.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `robust` ([guide](../libraries/time/robust/USAGE.md)): a window that owns its memory
      and takes a `double`, and an outlier test in standard deviations.
      Target example: examples/robust_target.cpp (new): the first program with readings in
      degrees, one object, and no array.
      - `robust::rolling_window last(by_time, by_size, scratch);` breaks 1: wanted
        `robust::rolling_window<31> last;`.
      - `const robust::hampel odd(15, 1);` breaks 2: wanted
        `robust::hampel odd{.sigmas = 10, .step = 10}`.
      - "A NaN stays" breaks 3: wanted `creep.add` that leaves it out and counts it.
      - "rolling windows over doubles" breaks 4: wanted the window for `double`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `estimation` ([guide](../libraries/time/estimation/USAGE.md)): a filter for a clock
      that takes times and errors, and leaves out what cannot be, with a way back.
      Target example: examples/estimation_target.cpp (new): the clock over a network with
      no matrix and no square, one line for a reading, and a clock that somebody set found
      within ten readings.
      - `clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));`
        breaks 2: wanted `clock.pass(60s)` on an `estimation::clock_filter`.
      - `clock.init({}, vtr::linalg::matrix<2, 2>::diagonal({1, 1e-8}));` breaks 2: squares,
        and a refusal (a variance of 0) is a `bool` that a caller misses, after which the
        filter is certain of 0; wanted `{.offset_within = 1.0, .rate_within = 1e-4}`, and
        a refusal that cannot be missed.
      - `if (seen.residual * seen.residual > 25 * seen.variance) {` breaks 1: wanted
        `clock.update_unless_absurd(reading)`.
      - "Extended and unscented filters" breaks 4: wanted the extended filter.
      - Holds 3: the number of states, the matrices, the noise and the gate are the
        caller's.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `clocksim` ([guide](../libraries/time/clocksim/USAGE.md)): oscillators by the name
      of their kind, a step that says what each number is, and any number of outages.
      Target example: examples/clocksim_target.cpp (new): the first program with no noise
      parameter in it, and a year with an outage each month.
      - `const clocksim::oscillator_params watch{.y0 = 5e-6, .noise = {.q1 = 1e-18, .q2 = 1e-19}};`
        breaks 1: wanted `clocksim::watch_crystal`, `tcxo` and `ocxo`, each with a source
        for its numbers.
      - `clock.step(1, 25, 0, loop.output());` breaks 2: wanted
        `clock.step(1s, {.steered_by = loop.output()})`.
      - `gps.add_outage(hour * 3600, hour * 3600 + 60);` breaks 4: the ninth is dropped
        without a word; wanted `bool`, as `add_jump` has.
      - Holds 3: every noise, fault and receiver property is a field, and the program under
        test is the caller's own.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/hat_loop_test.cpp`, `tests/hat_test.cpp`.
- [ ] `gpsdo` ([guide](../libraries/time/gpsdo/USAGE.md)): a quartz by the name of its
      kind, a loop that keeps its own steering, and errors that are not squared.
      Target example: examples/gpsdo_target.cpp (new): the first program in fifteen lines,
      with no noise parameter and nothing for the caller to report back.
      - `about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared`
        breaks 1: wanted `gpsdo::quartz::ovenized`, and for one receiver what
        `characterizer` does for several.
      - `loop.applied(now.request);` breaks 1: wanted
        `loop.update(seen, [&](double frequency) { set_voltage(frequency); })`.
      - `about.monitor.bias_allowance = 2.1e-9;` breaks 5: `pps_phase` knows its timer's
        steps, and without this the loop left lock 22 to 53 times a simulated day; wanted
        `gpsdo::discipline loop(about, times)`.
      - "A healthy source is refused now and then" breaks 3: one to six times a simulated
        day with the default `cusum_h` and a correct noise model; wanted once a month. Find
        out whether the limit is too low or the model's innovations too wide.
      - `receiver = {.role = gpsdo::member_role::reference, .variance = 2.1e-9 * 2.1e-9};`
        breaks 2: wanted `gpsdo::receiver{.jitter = 2.1e-9}`.
      - "receiver time-jump detection from receiver messages" breaks 4: wanted
        `phase_sample::jumped`.
      - Held by the release check: `vtr/gpsdo/capture.hpp converter_config`,
        `vtr/gpsdo/capture.hpp density_config`, `vtr/gpsdo/capture.hpp frequency_config`,
        `vtr/gpsdo/clock_ensemble.hpp member_config`,
        `vtr/gpsdo/clock_ensemble.hpp group_config`,
        `vtr/gpsdo/clock_ensemble.hpp clock_ensemble_config`,
        `vtr/gpsdo/compensation.hpp feedforward_config`,
        `vtr/gpsdo/compensation.hpp calibration_config`,
        `vtr/gpsdo/compensation.hpp dither_config`,
        `vtr/gpsdo/discipline.hpp discipline_config`,
        `vtr/gpsdo/ensemble.hpp ensemble_config`, `vtr/gpsdo/pps.hpp pps_config`,
        `tests/capture_test.cpp`, `tests/clock_ensemble_test.cpp`.
- [ ] `hatproto` ([guide](../libraries/time/hatproto/USAGE.md)): records that say what
      they are, times in units, and a program for the Pi.
      Target example: examples/hatproto_target.cpp (new): the first program without a type
      check by hand and without a scale factor.
      - `if (frame->type != hatproto::frame_type::epoch || !hatproto::decode(frame->payload, second))`
        breaks 2: wanted `if (const auto second = frame->as<hatproto::epoch>())`.
      - `const double ns = 1.0 / hatproto::scaled_ns_per_ns;` breaks 1: wanted
        `second.time_uncertainty.ns()`.
      - "Parsing the `$PVTRT`, `$PVTRS` and `$PVTRX` sentences" breaks 4: wanted a decoder
        for each, for a Pi with only the serial line.
      - "a terminal user needs a tool to append it" breaks 4: wanted a command-line program
        for the Pi.
      - Holds 3: the link, the buffers and the pieces that bytes come in are the caller's.
      - Holds 5: no example reaches inside the library or works around a defect.

### Batch 9, platform, the machine

### Batch 10, platform, the buses

### Batches 11 and 12, audio, signals and pictures

- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `encode<b8g8r8x8>(flat)` breaks 2: wanted `to_hex(flat)`, and a hex literal or
        parser on the way in.
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `(std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05)` breaks 4: wanted
        `contrast(a, b)`.
      - `shade[0] += step; // lightness` breaks 2: wanted a name for each coordinate.
      - "wants lookup tables for 8- and 10-bit inputs, which the library does not build
        yet" breaks 4: wanted a table that the library builds for a pixel format; a
        `gamut_map` takes about 20 us for a color that does not fit.
      - Holds 3: another space, white, number type or pixel format is another template
        argument or a struct of the user's own, and no call changes.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `wav` ([guide](../libraries/media/wav/USAGE.md)): a sound and a file, instead of a
      header and bytes. Target example: examples/wav_target.cpp (new): the chime written
      in one call, and the meter's file read with one loop over blocks of samples, both
      over a file the caller opened, or memory.
      - `vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header))`
        breaks 1: wanted `wav::write(file, format, sound)`.
      - `std::array<std::byte, 80> header; // the longest there is` breaks 1: wanted no
        header in the program, or a named size.
      - `const auto used = reader.feed(std::span(bytes).first(got));` breaks 1: wanted
        `wav::reader reader(source);`.
      - `const auto block = bytes.size() / sample_bytes * sample_bytes;` breaks 1: wanted
        `for (auto block : reader.samples())`.
      - Texts for its errors: the shared item above.
      - `wav::write_header(format, frames + samples.size() / format.channels, header)`
        breaks 4: wanted a writer whose `finish()` puts the length in.
      - "An odd payload needs a pad byte" breaks 4: wanted a writer that adds it.
      - "a length of 0xFFFFFFFF, which programs that write to a pipe leave" breaks 4:
        wanted a reader that then reads to the end of the file, and one that accepts a
        RIFF length without the last pad byte.
      - Holds 3: files, memory and streams are all fed the same way, and a new encoding or
        channel count is a field of `description`.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/test.cpp`.

### Batches 13a to 13c, the Linux, Windows, firmware and hypervisor backends

### Batch 14, CPUs and SoCs

### Batch 15, device drivers

- [ ] `ti` ([guide](../hal/ti/USAGE.md)): the register models where a user can include
      them, and a DAC that takes volts.
      Target example: examples/ti_target.cpp (new): the thermometer and the voltage, with
      the bench from public headers.
      - Its two models, and texts for its errors: the shared items above.
      - `std::round(volts / reference * 65536)` breaks 4: wanted `dac.write_volts(3.3)`.
      - `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
        breaks 1: wanted `dac8830::dac dac(controller, 0);`.
      - Holds 3: the bus and the delay are types that the caller gives, so the same
        program runs on the model and on a board.
