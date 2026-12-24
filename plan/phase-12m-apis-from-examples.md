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

- [ ] `coro` ([guide](../libraries/core/coro/USAGE.md)): results from things awaited
      together, a callback awaited in one line, and frames in memory the program names.
      Target example: examples/coro_target.cpp (new): the product page with
      `const auto [cents, stock] = co_await vtr::when_all(...)`, its two shops asked
      through `vtr::callback`, and every frame, the start's too, in a
      `vtr::fixed_frames` the program declares.
      - `int cents = 0, stock = 0;` breaks 1: wanted
        `const auto [cents, stock] = co_await vtr::when_all(price(loop), stock(loop));`.
      - `bool await_ready() { return false; }` breaks 1: wanted
        `co_await vtr::callback([&](auto done) { loop.call_after(30, done); });`.
      - `} catch (const vtr::out_of_space& e) { // no room for the frame of the order itself`
        breaks 2: wanted one way in which a start says that it found no memory.
      - `if (!vtr::start_detached(order(std::allocator_arg, frames, loop)))` breaks 3:
        wanted `vtr::start_detached(std::allocator_arg, frames, std::move(task))`, and the
        same for `when_all`.
      - `class frame_slots {` breaks 4: wanted `vtr::fixed_frames<2, 512> frames;`.
      - `static_assert(vtr::alloc::allocator<frame_slots<2, 512>>);` breaks 5: wanted a
        compile error, the defect below.
      - "links the page source besides `vtr::coro`" breaks 1: wanted `vtr::coro` to bring
        what a hosted program needs, or the linker's message to name the target.
  - [ ] Defect: an object passed after `std::allocator_arg` that is not an
        `alloc::allocator` is ignored without a word, and the frame comes from the default
        pool. `alloc::arena` is one (it has no `deallocate`), although `frame.hpp`'s
        comment and the README of `allocators` name an arena as usable. A test that counts
        the default pool's allocations shows it.
- [ ] `gheap` ([guide](../libraries/core/gheap/USAGE.md)): out of memory that a container
      reports, a limit, and a heap over one's own memory in one line. Target example:
      examples/gheap_target.cpp (new): the photo cache with `heap::limit(256 << 20)`, a
      `std::bad_alloc` caught at the picture that does not fit, and its memory in use read
      from one number.
      - `using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;`
        breaks 2: wanted the same line, and `catch (const std::bad_alloc&)`. The panic is
        `allocators`' choice for every heap, so its item decides it.
      - `bytes >> 20, (store.held - store.returned) >> 20);` breaks 2: wanted
        `heap::stats().in_use`.
      - `static provider& memory() noexcept {` breaks 3: wanted
        `using heap = vtr::gheap::heap_over<my_pages, my_entropy>;`.
      - "A ready-made heap anywhere but on Linux" breaks 4: wanted
        `vtr::gheap::general_heap` on Windows, which needs an `alloc::paging_provider`
        there.
      - "A limit on what the heap takes" breaks 4: wanted `heap::limit(512 << 20)`, after
        which `allocate` returns `nullptr`.
      - Holds 1: allocating, freeing and giving back are one call each, with no object to
        make or pass, and Linux's heap needs no setting up.
      - Holds 5: no example reaches inside the library or works around a defect.

### Batch 2, I/O and the runtime's corners

### Batch 3, the web stack

### Batch 4, the network stack, lower layers

### Batch 5, the network services

### Batch 6, security

### Batch 7, storage

### Batch 8, time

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
