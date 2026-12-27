# 0264: How much room an effect leaves is a part of its own

- Status: proposed
- Date: 2026-12-26
- Phase: 13d (section 6)
- Governs: `libraries/media/audio/`, `libraries/media/contour/`,
  `libraries/media/audio-effect/`, `hal/windows/audio-effect-windows/`,
  `examples/contour-windows/`; item 8 is not built

## Context

An effect that makes something louder needs room below full scale. Contour takes that for
the worst case, so the voices are 8.6 to 19.5 dB softer. The lead asked for a level that
learns, and three ways to learn were put on a page to listen to. The owner has named none
as the best yet. They said: "in vtr this can hopefully be done by composing some libraries
together. in a UI it can be configurable probably." (2026-12-26)

Claude's reading: no one way is baked into Contour's effect. How much room to leave is a
part that any effect in a chain can use, made from what is there, and which way it works
is a setting that a UI shows.

**What there is to win**, at `orange` for 37 songs with much bass, whole songs; room and
need in dB. "Streamed" is turned down to -14 LUFS, as streaming services do. A need of an
hour of mixed music is that of its highest song.

| | room today | record: middle, highest | streamed: middle, highest |
|---|---|---|---|
| still | 12.0 | 10.1, 11.7 | 2.8, 7.9 |
| deeper as it rings | 18.5 | 13.6, 15.2 | 6.3, 11.9 |
| deeper as it hits | 19.5 | 14.6, 16.3 | 7.2, 12.0 |

At `yellow`, where the effect stands after it is installed, still: a room of 8.6 dB, 7.7
and 8.9 for the records, and 0.4 and 5.8 streamed. So one record in 37 goes over even the
full room there, by 0.3 dB. At `red` it is 14.9, 11.8 and 13.8, and 4.5 and 9.7 streamed.

With 1 dB to spare, a room learned over mixed music makes Contour at still no louder for
records and about 3 dB louder for streamed music. With a movement it is about 2 dB and
about 6 dB. A single song can gain more: 8.2 dB for the middle one, streamed and still.

## The programs

Contour with a room that it learns, for what a callback plays:

```cpp
#include <span>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/contour/moving.hpp>
using namespace vtr::audio;

constexpr vtr::contour::moving deep{.bass = 0.8};
chain sound{stereo(48000), with_room(deep, remembers{}), limiter{}};

void play(std::span<float> block) { sound.process(block); }
```

Another way is another word: `with_room(deep)` is the full room, as today, and needs no
`limiter`; `with_room(deep, sinks{})` and `with_room(deep, gives_way{})` are B and C. A
turned knob is `sound.set(with_room(shallow, remembers{}))`. To go on tomorrow where it
stopped, the program keeps one number: `sound.running<0>().needed()`, asked by the thread
that plays or after it has ended, and `remembers{.needed = kept}` at the next start.

In `contour-windows` the listener chooses, and the effect is this:

```cpp
namespace audio = vtr::audio;
struct contour_effect {
  static constexpr vtr::audio_effect::about about{
      .id = "3f1c7a52-9f0e-4b63-8a51-6d0c217e94b8", .name = "Contour", .maker = "vtr"};
  double bass = 0.6;
  double treble = 0;
  double movement = 0;
  audio::way room = audio::way::full;
  static constexpr auto knobs = vtr::audio_effect::knobs(
      &contour_effect::bass, "bass", 0, 1, &contour_effect::treble, "treble", 0, 1,
      &contour_effect::movement, "movement", -1, 1,
      vtr::audio_effect::choice<&contour_effect::room>("room", audio::way_names));
  static constexpr unsigned retired_knobs = 3;

  vtr::contour::moving sound() const { return {bass, treble, movement}; }
  auto effects() const {
    return std::tuple{
        audio::with_room(sound(), audio::chosen{room}, audio::limited_behind{})};
  }
};
```

- **Memory:** all is inside the chain. `process` and `set` allocate nothing.
- **Size:** 1304 bytes for the first line of effects in stereo, against 1208 for a gain
  and Contour today. The `limiter` is 9.7 KB more, mostly the sound that waits in it.
- **Errors:** none of its own. The constructor of `chain` throws for a rate or a knob that
  cannot be, as it does today, and `set` returns that.

## Alternatives

- **Inside Contour's effect.** The next effect that boosts would write it again.
- **A gain in front and a listener at the end of the chain**, as two effects. They would
  have to know of each other, and `chain` has no way for that. An effect that holds
  another one needs nothing new.
- **In `audio-dynamics`.** That is a band and its controller. It knows no chain and no
  effect, and `audio` is built on it. Its bands only reduce, and never look at what an
  effect behind them makes.
- **A component of its own.** It would be one header on top of `audio`, for an effect in
  `audio`'s chain. `limiter` is such a header, too.
- **The page's own level** (`examples/contour-wav/page/live.hpp`). It listens 10 ms ahead
  and is down before a peak, with a delay, and is tied to three sounds side by side. Its
  rule that the level never comes up while something plays is taken over.
- **`limiter`, `compressor` or `hold_back` alone.** They answer each peak, which is the
  pumping that the lead ruled out.
- **`audio-meter`'s true peak for the listening.** It runs a filter of 32 taps, several
  times for each sample. The limiter does that already, and takes about five times as long
  as Contour. The highest sample is enough where 1 dB is to spare and a limiter follows.

## Decision

- **1. The part** is `with_room(effect, way)` in a new header of `audio`,
  vtr/audio/room.hpp. It is an effect that holds another one: it turns the sound down,
  runs the effect, and hears what comes out. Every 64 frames it decides. So the need is
  known after it was there, not before: only the full room can promise that nothing goes
  over.
- **2. What it asks of an effect.** Two functions beside the effect, found by its
  namespace, and each asked for only by the way that uses it:
  - `room(effect)`, the most it can need, in decibels. Contour has it. `full` and
    `remembers` use it. `audio` gets it for its shelves and `peak`: what they add.
  - `with_less(effect, 2_dB)`, the same effect with a room that is so much less. Only
    `gives_way` uses it. For Contour that is less movement, then less bass: another
    bass stops the movement for 0.3 s each time, another movement is heard at once. For a
    shelf it is a smaller boost.
  - An effect without the function that a way needs does not compile, and the error names
    the function. A shelf is the second user, in a test and in the guide.
- **3. The ways.** Each is a type, so a program links only the one that it names.

  | in the program | in the plan | begins at | when more is needed, 1 dB a second |
  |---|---|---|---|
  | `full` (nothing named) | as today | `room(effect)` | nothing: no song of the 37 went over, a tone that begins at once by 0.7 dB |
  | `remembers{}` | A | the highest need of the last hour and 1 dB, at most the full room | all of the sound sinks |
  | `sinks{}` | B | two thirds of the full room | all of the sound sinks |
  | `gives_way{}` | C | two thirds of the full room | half is taken from all of the sound, half from the effect |
  | `chosen{way}` | | as the one chosen | as the one chosen |

  Nothing comes up while something plays. After a pause, two seconds below -60 dB, each
  goes to where it begins. `full` is the default, and the same as before to the bit. So
  the part and the setting change no sound, and wait for nobody. A new default waits for
  the owner's word.
  - **Why two thirds.** The page's B and C began at 3 dB, whatever the knobs. A record of
    the middle was then 4.7 dB over at `yellow`, 7.1 at `orange` and 8.8 at `red`. A part
    of the full room follows the knobs: from two thirds it is 2.0, 2.1 and 1.9 dB, and the
    highest of the 37 songs 3.2, 3.7 and 3.9. Streamed, one song of them goes over at
    `yellow`, by 0.1 dB, and none at the other two. From one half a record is twice as far
    over, and from three quarters there is little left to win. A number that the listener
    sets would be one more knob to understand; a program that wants one brings a way.
  - **Why `gives_way` takes from both.** The table is what is left of the added bass,
    still, in dB: for the middle record and for the worst. The effect alone gave it all
    away from 3 dB on, which leaves a strength that the owner called "very subtle". Half
    and half from two thirds of the room keeps nine tenths of it.

    | | full | bass alone, from 3 dB | bass alone, from two thirds | both, from two thirds | the voices then |
    |---|---|---|---|---|---|
    | `yellow` | 8.6 | 2.1, 1.7 | 5.9, 4.7 | 7.4, 6.9 | 6.8 softer, not 8.6 |
    | `orange` | 12.0 | 2.2, 1.7 | 9.0, 7.6 | 10.8, 9.9 | 9.2, not 12.0 |
    | `red` | 14.9 | 2.2, 1.7 | 11.8, 9.8 | 13.7, 12.6 | 11.1, not 14.9 |

    Streamed, all of the bass stays, at worst 0.1 dB less, and the voices are 5.7, 8.0 and
    9.9 dB softer. With a movement at `orange` 17.8 of 18.5 dB are left as it rings and
    18.7 of 19.5 as it hits, at worst 1.7 and 1.8 dB less.
  - **A fifth way is a program's own.** A way is a small public part, by a concept with
    one function, or two if it listens. The four above are written with it, and the
    programs at the top stay as they are. What every way promises is the part's own and
    not theirs: nothing comes up while something plays, and the room stays from 0 to the
    full one. So a way cannot pump. This one is as `sinks`, for somebody who wants the
    voices nearer:

    ```cpp
    struct nearer {
      friend constexpr bool operator==(const nearer&, const nearer&) = default;
      static constexpr decibels begins(decibels full, std::optional<decibels>) noexcept {
        return decibels(full.value / 2);
      }
      static constexpr giving when_over() noexcept { return {.sinks = 2}; } // dB a second
    };
    ```

- **4. `turned_down` moves in.** What it does at a turn of a knob, 10 ms down with 1.6 dB
  to spare and up again half a second later, is the same for each way. The file in
  `examples/contour-windows` goes. For `full` the sound stays what it is, bit for bit.
- **5. What A remembers** is one number to the outside, `needed()`. Inside are the highest
  needs of the last six times ten minutes of sound, so that one loud song is forgotten
  after an hour. A song by itself is not known again.
  - **A knob turned up** adds what the full room grows by, which was more than the need
    grew for every step that was measured. **A knob turned down** leaves the need as it
    is, at most the new full room. To subtract would be wrong: from "rings" to still the
    room shrinks by 6.5 dB and the need of a loud song by 4. Each need is kept with the
    knobs that it was measured at, so to turn up and back again changes nothing.
  - **Music without a pause** never gets louder. That is the price of not pumping.
- **6. Who takes the first loud beat.** A way that learns goes over full scale at times, A
  too, when a song needs more than the last hour did. `chain` refuses at compile time a
  way that learns without a `limiter` behind it. A program behind which something else
  limits says so: `with_room(deep, sinks{}, limited_behind{})`. Contour on Windows does.
  - **A file** needs none of the ways, since all of it can be heard first:
    `needed_by(song, deep)` beside `loudness_of`, then
    `apply(song, gain(-needed_by(song, deep)), deep)`.
  - **Windows' limiter** was measured with a steady tone only (decision 0254 item 10). B
    leans on it for up to 4 seconds at still, by up to 4 dB, and nobody has heard that.
- **7. For a UI.** Contour keeps the numbers, the UI the words:

  | `way` | stored | typed | what a listener reads |
  |---|---|---|---|
  | `full` | 0 | `contour room full` | always room for the loudest bass: the voices are softest |
  | `remembers` | 1 | `contour room remembers` | learns from the last hour, and is louder after the next pause |
  | `sinks` | 2 | `contour room sinks` | begins louder; a loud song gets a little softer while it plays |
  | `gives_way` | 3 | `contour room gives way` | begins louder; a loud song gets a little softer and loses a little bass |

  What the listener sees, at `orange`, first at once and then after some hours of streamed
  music and a pause:

  ```
  > contour room remembers
  Speakers (the default output)
    Contour is on, at strength 1
    bass 0.8, treble 0, movement 0 (still)
    room remembers: it learns from the last hour, and is louder after the next pause
    the rest of the sound is 12.0 dB softer now, to make room for that; "room full" is 12.0

  > contour status
  Speakers (the default output)
    Contour is on, at strength 1
    bass 0.8, treble 0, movement 0 (still)
    room remembers: it learns from the last hour, and is louder after the next pause
    the rest of the sound is 8.9 dB softer now, to make room for that; "room full" is 12.0
    the last hour of sound needed 7.9
  ```

  With `gives_way` a line more says how much weaker the bass is at the moment. With `full`
  the text is that of before, without a line about the room.

  - `audio-effect` gets a third kind of knob, a choice with names, stored as its number
    like the others.
  - `running` tells any thread the room of now, what the effect gave up and the need, each
    one atomic number.
  - **The effect answers when it is asked.** `contour status` writes a question into the
    part of Windows' store that is forgotten at a restart, beside the effect's settings
    for that output. Windows tells the effect of the change, on a thread that is not the
    audio one, and the effect writes its numbers and then the question that they answer.
    So an answer of before is never taken for one of now. `status` waits at most 0.4 s,
    and says so when none comes: nothing plays, or the effect is an older one. Two sounds
    at once on one output have a place each for their answers, and both are shown.
    - The first plan was a thread of the effect that wrote the numbers once a second. It
      would have had to end before Windows unloads the DLL, inside a process that is not
      ours, and would have written into the store for as long as anything plays, for a
      number that hardly anybody asks for. With a question nothing is written until
      somebody asks, and there is no thread to end.
    - With `full` there is nothing to ask, so `status` writes nothing, and neither does it
      where the effect is not installed.
    - Who may not write there is told that the number of now takes more rights, and reads
      the rest. `status` never asks for an administrator's permission.
  - **Kept over a restart:** the choice as every knob is. The need of A is kept for each
    output, since Windows' store and the effect are per output. It is one for all
    programs, whose sounds reach the effect mixed. It is written when a sound ends, by the
    thread of Windows that ends it, once, and only when it has changed by 0.05 dB. When
    that fails, only this number is older. A computer that loses its power while it plays
    knows the need of the sound before.
  - **The website's page** could have the chooser. It knows a song's need before it plays,
    which is better than all four. A chooser there would only show what a PC does, and two
    of the ways break its rule that all sounds are equally loud. About half a batch;
    Claude would leave it out.
- **8. A tighter full room for the movement** is a change by itself, without any of the
  above: 16.2 dB in place of 18.5 as it rings and 17.3 in place of 19.5 as it hits, at
  `orange`. That is 1 dB above the highest of the 37 songs. For music on records it gives
  as much as A. The risk is a deep note at full scale that is held: 17.2 dB at 30 Hz, as
  it rings, so 1 dB over, and 2.2 at 20 Hz; Windows' limiter takes that. It would be a
  number of `contour-windows`, since `contour::room` promises a steady tone. The other
  places of the knobs have to be measured first. It waits for the owner, too.

## Consequences

- **What each way costs**, from a draft outside the tree that compiled the first program,
  but for `running<0>()` and the refusal of item 6. Stereo, a block of 10 ms at 48 kHz; a
  machine with a load of 33, so the times are estimates:

  | | more bytes than today | more time than today |
  |---|---|---|
  | `full` | 100 | none to be seen |
  | `remembers`, `sinks` | 100, and 48 for the hour | up to 4 µs of 17, within the noise |
  | `gives_way` | 100 | the same, and Contour's `with_less`, about 40 µs, 25 times a second while more is needed |
  | `chosen` | about 150 | that of the way that is chosen |
  | `limiter` behind it | 9,700 | about 90 µs, and 1.8 ms of delay |

- With `gives_way` Contour's movement goes back first, and goes on while it does. Only
  when it is used up does the bass get weaker.
- `chain` gets `running<0>()`, by place, as `set` and `turned` have it.
- To build it is a batch: the part and its tests; then the choice, the state and
  `contour-windows`, with a round in the virtual machine.
- To revisit: if the owner finds none of the ways worth it, item 8 alone is left, and
  `turned_down` stays where it is.

## Evidence

- The needs: scratch programs on `contour::moving` as it is, 2026-12-26, over 37 songs by
  few artists at 44.1 and 48 kHz. The songs and programs are not in the tree.
- B's 7 dB and 8 seconds: two songs as on the record, at `orange`, still.
- Sizes and times: one run of the draft, 2026-12-26, g++ 14, -O2.
