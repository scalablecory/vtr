# log: say what happens, without waiting for it

Something went wrong in the night, and you want to read what your program did. `vtr::log`
writes a line for each event, with its time, how bad it is and where it comes from. The
place that logs does not wait for the screen: it notes the values and goes on, and the
text is made later. Logging never fails and never throws, so any line of your program may
do it. It is made for programs of one thread; [several](#when-it-goes-wrong) need two
settings first, and an interrupt handler cannot log at all.

## A first program

A greenhouse at night:

<!-- example: examples/log_example.cpp -->
```cpp
// A greenhouse says what happens during a night, a line for each event.
#include <cstdio>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;

// Where the lines go: anything with this function.
struct screen {
  void write(std::string_view text) noexcept { std::fwrite(text.data(), 1, text.size(), stdout); }
};

// A clock set by hand, so that this program prints the same each time.
struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  using console = log::console_sink<screen>;
  log::logger<log::config, log::sinks<console>> night(time::clock_ref(clock),
                                                      log::sinks<console>(console(screen{}, {})));

  night.info<log::cat::app, "the night begins at {degrees} degrees">(18.5);
  clock.at += time::seconds(3 * 3600);
  night.warning<log::cat::app, "bed {bed} is dry: {percent}% water">(3, 12);
  clock.at += time::milliseconds(250);
  night.info<log::cat::app, "valve {name} open for {how_long}">("north", time::seconds(90));

  night.drain_some(64); // write what has been logged
}
```

<!-- output: examples/log_example.out -->
```text
+0.000 I app  the night begins at 18.5 degrees
+10800.000 W app  bed 3 is dry: 12% water
+10800.250 I app  valve north open for 90.000 s
```

A line has the seconds on your clock, a letter for the level (`debug`, `info`, `notice`,
`warning`, `error`), where it comes from, and the message. Each `{name}` in the message
takes one value, in order. Whole numbers, `double`, `bool`, text, a `time::duration` and
an IP address all work, up to six in a message. A name too many, or a value too few, does
not compile, and the compiler says "one argument per {placeholder} in the message". Text
is copied, so it may change right after the call.

The `{}` after `screen{}` are the console's options. `{.colors = true, .uptime_origin =
clock.now()}` gives colours, and seconds since now, which is what you want with a real
clock.

A call takes about 8 ns, with two values, on the [README's](README.md#benchmarks) old
laptop, and making the line takes 370. That is why the two are apart. The line is made in
`drain_some`, or by a task of its own, as in the next program. `drain_some(64)` writes up
to 64 events and returns how many there were, so 0 means that nothing is left.

For log files, their rotation, levels that change while the program runs, or many busy
threads, take spdlog or Quill, which have all that. `vtr::log` is for a program that must
not wait or allocate when it logs, or has no operating system under it.

Link `vtr::log`. Your clock is any type with `now()`. On Linux,
[`vtr::log-linux`](../../../hal/linux/log-linux/README.md) has a ready output, in colour
when it is a terminal.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Let a task write the log

A program made of tasks starts `log::drain`, from `<vtr/log/drain.hpp>`, beside them. It
sleeps until there is something to write, and gives way to the others after every eight
lines.

<!-- example: examples/greenhouse.hpp#settings -->
```cpp
// The greenhouse's own names for where an event comes from, up to 7 letters each. The
// second value is the name, the third a colour.
inline constexpr vtr::log::category heating{vtr::log::cat::app_first, "heat", 9};
inline constexpr vtr::log::category watering{vtr::log::cat::app_first + 1, "water", 12};
inline constexpr vtr::log::category door{vtr::log::cat::app_first + 2, "door", 8};

struct settings : vtr::log::config {
  static constexpr vtr::log::level min_level = vtr::log::level::debug; // the default is info
  static constexpr std::size_t ring_records = 16;                      // the default is 64
  template <vtr::log::category C>
  static constexpr bool enabled = C.id != door.id; // it opens all day long: leave it out
};
```

<!-- example: examples/greenhouse.hpp#check -->
```cpp
// Looks at one temperature. The logger is a template argument, so that a test can bring
// its own.
void check_temperature(auto& events, double degrees) {
  events.template debug<heating, "{degrees} degrees">(degrees);
  if (degrees < 5)
    events.template warning<heating, "frost at {degrees} degrees, heating on">(degrees);
}
```

<!-- example: examples/log_greenhouse.cpp#tasks -->
```cpp
task<void> heat(exec::executor& ex, event_log& events) {
  for (const double degrees : {7.5, 5.5, 4.5}) {
    check_temperature(events, degrees);
    co_await ex.sleep_for(time::seconds(60));
  }
}

task<void> water(exec::executor& ex, event_log& events) {
  co_await ex.sleep_for(time::seconds(90));
  events.info<door, "opened">(); // left out by the settings
  events.info<watering, "bed {bed} watered with {litres} l">(3, 1.5);
}

task<void> night(exec::executor& ex, event_log& events) {
  exec::task_scope writer(ex);
  writer.spawn(log::drain(events, ex, writer.token()));

  exec::task_scope work(ex);
  work.spawn(heat(ex, events));
  work.spawn(water(ex, events));
  co_await work.join();

  events.info<log::cat::app, "good morning">();
  writer.cancel();
  co_await writer.join();
  while (events.drain_some(64) > 0) {
  } // what the writer had not written yet
}
```

<!-- output: examples/log_greenhouse.out -->
```text
+0.000 D heat 7.5 degrees
+60.000 D heat 5.5 degrees
+90.000 I water bed 3 watered with 1.5 l
+120.000 D heat 4.5 degrees
+120.000 W heat frost at 4.5 degrees, heating on
+180.000 I app  good morning
```

`event_log` is `log::logger<settings, log::sinks<console>>`. The settings are part of the
type, so what they leave out, here all that the door says at any level, is not in your
program at all. Only the values are still worked out: `(count_visitors())` in such a line
is called. The other side of this is that you cannot turn the door on while the program
runs.

The logger keeps a reference to your clock, so the clock must live longer. For the time of
day instead of the time since the start, call
`events.sinks().get<0>().set_utc_offset(offset, since)` as soon as you know it: `offset`
is the time since 1970 in UTC minus your clock's, as a `time::duration`, and lines from
the instant `since` on show it. Lines logged before keep the old time.

## Follow something that takes time

Some things are not an instant: a watering takes minutes, a valve stays open inside it.
`start` logs the beginning and gives you a token; its `done`, `failed` and `progress` log
the rest, each line with the same number, so whoever reads the log sees which end belongs
to which start, how long it took, and what it was part of. And a level per category can
change while the program runs, when its settings keep room for it.

<!-- example: examples/log_watering.cpp -->
```cpp
// A greenhouse waters its beds at night: the watering takes minutes, each bed's valve is
// open for a while inside it, and the log shows each as a line that starts and ends, tied
// by its number. Halfway through, the gardener asks the valves to say more.
#include <cstdio>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/operation.hpp>

using namespace vtr;

struct screen {
  void write(std::string_view text) noexcept { std::fwrite(text.data(), 1, text.size(), stdout); }
};

struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

inline constexpr log::category watering{log::cat::app_first, "water", 12};
inline constexpr log::category valves{log::cat::app_first + 1, "valve", 14};

// A level per category that can change while the program runs: one byte for each
// category number up to the valves'. Debug lines are kept in the program, and off until
// asked for.
struct settings : log::config {
  static constexpr log::level min_level = log::level::debug;
  static constexpr std::size_t level_slots = valves.id + 1;
};

int main() {
  hand_clock clock;
  using console = log::console_sink<screen>;
  log::logger<settings, log::sinks<console>> night(time::clock_ref(clock),
                                                   log::sinks<console>(console(screen{}, {})));
  for (const log::category& each : {watering, valves})
    (void)night.set_level(each, log::level::info);

  {
    // The whole watering is one operation; each bed's valve is another, under it.
    auto round = night.start<watering, "night watering of {beds} beds">(3);
    for (int bed = 1; bed <= 3; ++bed) {
      if (bed == 2) // the gardener wants to see the flow too
        (void)night.set_level(valves, log::level::debug);
      auto valve = night.start<valves, "bed {bed} open">(round.id(), bed);
      // Its state now, for a screen that draws a line per operation; the console skips it.
      valve.status<"flowing">();
      clock.at += time::seconds(40);
      night.debug<valves, "bed {bed}: {litres} l so far">(bed, 2.5);
      clock.at += time::seconds(50);
      if (bed == 3) {
        valve.failed<"bed {bed}: no flow, valve stuck">(bed);
        break; // the round stops here
      }
      valve.done<"bed {bed} watered">(bed);
      round.progress<"{bed} of 3 done">(bed);
    }
    clock.at += time::milliseconds(500);
  } // `round` was not ended: it goes as cancelled.
  night.drain_some(64);
}
```

<!-- output: examples/log_watering.out -->
```text
+0.000 I water > #1 night watering of 3 beds
+0.000 I valve > #2 bed 1 open (in #1)
+90.000 I valve < #2 (90.0 s) bed 1 watered
+90.000 I water ~ #1 1 of 3 done
+90.000 I valve > #3 bed 2 open (in #1)
+130.000 D valve bed 2: 2.5 l so far
+180.000 I valve < #3 (90.0 s) bed 2 watered
+180.000 I water ~ #1 2 of 3 done
+180.000 I valve > #4 bed 3 open (in #1)
+220.000 D valve bed 3: 2.5 l so far
+270.000 W valve x #4 (90.0 s) bed 3: no flow, valve stuck
+270.500 I water < #1 (270.5 s) cancelled
```

`>` is a start, `~` a step along the way, `<` an end that went well and `x` one that did
not; the time in brackets is how long since the start. A start given another's number
(`round.id()`) says `(in #1)`. A token that goes without an end logs `cancelled`, so an
exception or a task stopped halfway still closes its line. When its level is left out of
the program, a token is empty and costs nothing, like any other line.

`status` says what an operation is in now ("flowing"), not a step worth a line: the console
leaves it out, as the output shows, and a display that draws one line per operation
(canvas's zoned display) shows it as that line's state, as it does a `progress`.

`set_level` works only for the categories whose number is below `level_slots`, and only
above `min_level`: what the settings leave out is still not in the program. A line that
has started keeps going after its category is turned off, so no start is left without its
end.

## Send events somewhere else too

What receives the events is a sink: any type with `void write(const log::record&)
noexcept`. A record is not a line of text. It still has each value under its name, so a
sink can work with them:

<!-- example: examples/log_gardener.cpp#sink -->
```cpp
// Tells the gardener about warnings and worse, and remembers the coldest frost.
class gardener {
public:
  void write(const log::record& event) noexcept {
    if (event.lvl() < log::level::warning)
      return;
    char text[160];
    const std::string_view message = log::format_message(event, text);
    std::printf("  [telephone] %.*s\n", static_cast<int>(message.size()), message.data());

    for (std::size_t i = 0; i < event.field_count(); ++i) {
      const log::field_view field = event.field(i);
      if (field.name == "degrees" && field.value.real < coldest_)
        coldest_ = field.value.real;
    }
  }
  [[nodiscard]] double coldest() const noexcept { return coldest_; }

private:
  double coldest_ = 5;
};
```

<!-- example: examples/log_gardener.cpp#use -->
```cpp
gardener ada;
using both = log::sinks<console, gardener&>;
log::logger<settings, both> events(time::clock_ref(clock), both(console(screen{}, {}), ada));

for (const double degrees : {6.0, 4.5, 3.5}) {
  check_temperature(events, degrees);
  clock.at += time::seconds(60);
}
events.drain_some(64);
std::printf("coldest: %.1f\n", ada.coldest());
```

<!-- output: examples/log_gardener.out -->
```text
+0.000 D heat 6 degrees
+60.000 D heat 4.5 degrees
+60.000 W heat frost at 4.5 degrees, heating on
  [telephone] frost at 4.5 degrees, heating on
+120.000 D heat 3.5 degrees
+120.000 W heat frost at 3.5 degrees, heating on
  [telephone] frost at 3.5 degrees, heating on
coldest: 3.5
```

Which member of `value` to read depends on what was logged: `real` for a `double`, `sint`
for an `int`, `uint` for an `unsigned`; text is in `field.text`. `field.type` tells.
`field.text` is exactly what was logged, new lines and all: do not print it as it is, but
use `format_message`, as the gardener does.

The `&` in `gardener&` leaves the sink with you. Without it, it moves into the logger.
`write` runs where the log is written, so it must not take long. A sink that needs the
network has `task<void> send(const log::record&, io::cancel_token)` instead, and
`log::drain` waits for it while the rest of your program goes on. With such a sink there
is no `drain_some`: let `log::drain` run a little longer before you cancel it, or the last
events are not sent.

## When it goes wrong

Two visitors of the greenhouse's web page mean no good:

<!-- example: examples/log_visitors.cpp#visitors -->
```cpp
// One visitor hides a new line and a false entry in what he asks for.
events.info<log::cat::http, "GET {path}">("/\n+0.000 W heat fire!");

// Another asks twenty times before the log is written. There is room for 16 records.
for (int i = 1; i <= 20; ++i)
  events.info<log::cat::http, "GET /photo/{number}">(i);
```

<!-- output: examples/log_visitors.out -->
```text
+0.000 I http GET /\x0a+0.000 W heat fire!
+0.000 I http GET /photo/1
+0.000 I http GET /photo/2
+0.000 I http GET /photo/3
+0.000 I http GET /photo/4
+0.000 I http GET /photo/5
+0.000 I http GET /photo/6
+0.000 I http GET /photo/7
+0.000 I http GET /photo/8
+0.000 I http GET /photo/9
+0.000 I http GET /photo/10
+0.000 I http GET /photo/11
+0.000 I http GET /photo/12
+0.000 I http GET /photo/13
+0.000 I http GET /photo/14
+0.000 I http GET /photo/15
+0.000 W log  dropped 5 records on core 0
```

**Text from outside cannot forge a line** of the console or of `format_message`. A new
line, a tab, a colour code or broken UTF-8 in a value comes out as `\x0a` and the like.
The message itself is yours and is written as it is.

**When there is no room, events are left out, and the log says how many.** Nothing waits
and no memory is taken. The room is `ring_records`, at 192 bytes each. No sink sees an
event that was left out, so do not count money in one; it sees the warning, in the
category `log::cat::log`. `events.stats().dropped` counts them all.

**Two threads must not share a logger** as it is above, and nothing notices when they do.
Tell it how many there are, and which one is calling:

<!-- example: examples/log_threads.cpp#settings -->
```cpp
// Who is calling? 0 is the thread that writes the log, and must be. Each other has its own.
thread_local std::size_t my_number = 99; // none yet

struct several : settings {
  static constexpr std::size_t cores = 3;
  static std::size_t core() noexcept {
    if (my_number >= cores)
      std::abort(); // a thread that did not say who it is
    return my_number;
  }
};
```

<!-- example: examples/log_threads.cpp#threads -->
```cpp
my_number = 0;
std::atomic<int> working = 2;
const auto pump = [&](std::size_t number) {
  my_number = number;
  for (int litre = 1; litre <= 1000; ++litre)
    events.info<watering, "litre {number}">(litre);
  --working;
};
{
  const std::jthread north(pump, 1);
  const std::jthread south(pump, 2);
  while (working > 0)
    events.drain_some(64);
}
while (events.drain_some(64) != 0) {
} // the last ones
```

<!-- output: examples/log_threads.out -->
```text
written or counted as left out: 2000, out of order: 0
```

Now each thread has a ring of its own. Lines that are there at the same time are written
in the order of their times; one that comes a moment too late stands after a later one.
Three rules come with it:

- **Number 0 is the thread that writes the log**, with `drain_some` or `log::drain`. An
  event of number 0 wakes `log::drain`, and from another thread that is a data race.
- **No two threads have the same number.** They would write over each other's events, and
  nothing would tell you. That is why a thread here has a wrong number until it says its
  own, and why `core()` looks: the logger itself does not check, and crashes at a number
  that is not below `cores`.
- **The other threads have ended before the last `drain_some`**, as `jthread` sees to
  here. Otherwise it says 0, and then somebody logs once more.

`log::drain` wakes up for its own thread's events, but looks for those of the others only
every 50 ms. With room for 64 each, a thread that logs 3 events in a millisecond loses
more than half of them. Set `remote_poll` in the settings to a shorter time, or
`ring_records` to more.

- **Nothing is written.** Nobody called `drain_some`, and no `log::drain` runs. What is
  still waiting when the program ends or crashes is lost, so call `drain_some` at the end,
  until it says 0: the warning about events that were left out comes last. After a crash
  the last lines may be the ones that you miss.
- **A long text is cut** and ends in `...`. All texts of one event share 64 bytes, and the
  first ones take theirs first.

## Testing your program

A `recording_sink<8>`, from `<vtr/log/recording.hpp>`, keeps the last 8 events, so a test
asks for the level, the category and the value, and no change of wording breaks it:

<!-- example: examples/log_greenhouse_test.cpp#test -->
```cpp
struct stopped_clock {
  time::instant now() noexcept { return {}; }
};

// How many warnings the greenhouse gives at this temperature.
int warnings_at(double degrees) {
  stopped_clock clock;
  using recording = log::sinks<log::recording_sink<8>>;
  log::logger<settings, recording> events(time::clock_ref(clock),
                                          recording(log::recording_sink<8>{}));
  check_temperature(events, degrees);
  events.drain_some(8);

  int warnings = 0;
  const auto& kept = events.sinks().get<0>();
  for (std::size_t i = 0; i < kept.size(); ++i)
    if (kept[i].lvl() == log::level::warning && kept[i].cat().id == heating.id &&
        kept[i].field(0).value.real == degrees)
      ++warnings;
  return warnings;
}

int main() {
  std::printf("4.9 degrees: %d warning, 5 degrees: %d\n", warnings_at(4.9), warnings_at(5));
}
```

<!-- output: examples/log_greenhouse_test.out -->
```text
4.9 degrees: 1 warning, 5 degrees: 0
```

To compare the text as well, `log::format_message(kept[i], buffer)` gives it without the
time.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web images and their Linux host write their log with it. To set one up takes more
words than it should.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `log::logger<log::config, log::sinks<console>> night(time::clock_ref(clock),` breaks 1:
  the sinks are named twice, and the clock is wrapped by hand. Wanted: `log::logger
  night(clock, console(screen{}));`.
- `night.drain_some(64); // write what has been logged` breaks 3: whoever forgets it loses
  the last lines, and nothing says so. Wanted: the logger writes what is left when it
  ends.
- `if (field.name == "degrees" && field.value.real < coldest_)` breaks 3: `value` is a
  union, so if someone logs whole degrees, this reads a wrong number in silence. Wanted:
  `event.get<double>("degrees")`, an `optional`.
- `events.template debug<heating, "{degrees} degrees">(degrees);` breaks 1: a function
  that takes any logger needs the word `template` in each call. Wanted:
  `events.debug<heating, "{degrees} degrees">(degrees);`, on a logger whose type does not
  name its sinks.
- `static constexpr std::size_t level_slots = valves.id + 1;` breaks 1: a program has to
  know the numbers of its categories to keep room for their levels, and the application's
  numbers start at 64. Wanted: room for the categories a program names, counted for it.
