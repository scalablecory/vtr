# log: say what happens, without waiting for it

Something went wrong in the night, and you want to read what your program did. `vtr::log`
writes a line for each event, with its time, how bad it is and where it comes from. The
place that logs does not wait for the screen: it notes the values and goes on, and the
text is made later. Logging never fails and never throws, so you can put it anywhere but
in an interrupt handler.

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

Link `vtr::log`. Your clock is any type with `now()`. On Linux,
[`vtr::log-linux`](../../../hal/linux/log-linux/README.md) has a ready output, in colour
when it is a terminal.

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
  events.drain_some(64); // what the writer had not written yet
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
program at all and costs no time. The other side of this is that you cannot turn it on
while the program runs.

A clock time instead of the time since the start comes with one call, as soon as you know
it: `events.sinks().get<0>().set_utc_offset(...)`. Lines logged before keep the old time.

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

The `&` in `gardener&` leaves the sink with you. Without it, it moves into the logger.
`write` runs where the log is written, so it must not take long. A sink that needs the
network has `task<void> send(const log::record&, io::cancel_token)` instead, and
`log::drain` waits for it while the rest of your program goes on.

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

**Text from outside cannot forge a line.** A new line, a tab, a colour code or broken
UTF-8 in a value comes out as `\x0a` and the like. The message itself is yours and is
written as it is.

**When there is no room, events are left out, and the log says how many.** Nothing waits
and no memory is taken. The room is `ring_records`, at 192 bytes each. No sink sees an
event that was left out, so do not count money in one; it sees the warning, in the
category `log::cat::log`. `events.stats().dropped` counts them all.

- **Nothing is written.** Nobody called `drain_some`, and no `log::drain` runs. What is
  still waiting when the program ends or crashes is lost, so call `drain_some` at the end,
  as the program above does. After a crash the last lines may be the ones that you miss.
- **A long text is cut** and ends in `...`. All texts of one event share 64 bytes, and the
  first ones take theirs first.
- **Two threads must not share a logger** as it is here, and nothing notices. Set `cores`
  to their number and give the settings a `static std::size_t core() noexcept` that says
  which one is calling; then each gets a ring of its own.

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
- "Changing the level or categories at run time" breaks 2: a program in use cannot be
  asked to say more. Wanted: a level per category that can change, for those who choose
  it.
