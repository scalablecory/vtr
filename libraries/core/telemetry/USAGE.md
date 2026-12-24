# telemetry: the numbers of a running program

How many tickets were sold, how many seats are free, how long did the queue get? Your
program knows, and `vtr::telemetry` lets you see it: a line for each number, for a screen,
a web page or a script. Counting costs you `++sold` and nothing else, because the counters
are your own integers. They are read when somebody asks.

## A first program

<!-- example: examples/telemetry_example.cpp -->
```cpp
// A cinema's ticket office counts what it does, and prints it.
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

// Where the lines go. The first argument is whatever you gave to dump, here nothing.
void to_screen(void*, std::string_view line) noexcept {
  std::fwrite(line.data(), 1, line.size(), stdout);
}

int main() {
  std::uint64_t sold = 0;
  std::uint64_t refused = 0;
  std::uint64_t free_seats = 80;
  for (int visitor = 1; visitor <= 100; ++visitor) {
    if (free_seats == 0) {
      ++refused;
      continue;
    }
    ++sold;
    --free_seats;
  }

  const telemetry::metric office[] = {
      {"sold", sold}, {"refused", refused}, telemetry::gauge("free_seats", free_seats)};
  telemetry::dump("tickets", office, to_screen, nullptr);
}
```

<!-- output: examples/telemetry_example.out -->
```text
tickets.sold 80
tickets.refused 20
tickets.free_seats 0 gauge
```

`dump` calls your function once for each number, with a whole line that ends in a newline.
There are three kinds of number, and the line says which it is, so a reader knows what to
do with it:

| Kind | Made with | It is | Example |
|---|---|---|---|
| counter | `{"sold", sold}` | what happened since the start; it only grows | tickets sold |
| gauge | `telemetry::gauge(...)` | how things are now; it rises and falls | seats free |
| peak | `telemetry::peak(...)` | the most there ever was | longest queue |

To count per minute, read twice and subtract; the library keeps no history. Values are
whole numbers from 0 up. Link `vtr::telemetry`; there is one header, and it needs no
operating system.

## Report many parts at once

Each part of a program knows its own numbers. Give it a function that hands them to
whoever asks:

<!-- example: examples/cinema.hpp#parts -->
```cpp
struct ticket_office {
  std::uint64_t free_seats = 80;
  std::uint64_t sold = 0;
  std::uint64_t refused = 0;

  void sell(std::uint64_t tickets) {
    if (tickets > free_seats) {
      ++refused;
      return;
    }
    sold += tickets;
    free_seats -= tickets;
  }
  void report(auto& emit) const {
    const vtr::telemetry::metric numbers[] = {
        {"sold", sold}, {"refused", refused}, vtr::telemetry::gauge("free_seats", free_seats)};
    emit("tickets", numbers);
  }
};

struct popcorn_stand {
  std::uint64_t queue = 0;
  std::uint64_t longest_queue = 0;

  void arrive() { longest_queue = std::max(longest_queue, ++queue); }
  void serve() { queue -= queue > 0 ? 1 : 0; }
  void report(auto& emit) const {
    const vtr::telemetry::metric numbers[] = {vtr::telemetry::gauge("queue", queue),
                                              vtr::telemetry::peak("longest_queue", longest_queue)};
    emit("popcorn", numbers);
  }
};
```

Then name the parts in one place, and here is a page for a web server:

<!-- example: examples/telemetry_cinema.cpp#page -->
```cpp
void add_to_page(void* page, std::string_view line) noexcept {
  static_cast<std::string*>(page)->append(line);
}

std::string status_page(const ticket_office& office, const popcorn_stand& stand) {
  std::string page;
  telemetry::report(
      telemetry::text_emitter{add_to_page, &page}, // how to write a number
      [&](auto& emit) { office.report(emit); },    // and who has some
      [&](auto& emit) { stand.report(emit); });
  return page;
}
```

<!-- output: examples/telemetry_cinema.out -->
```text
tickets.sold 11
tickets.refused 1
tickets.free_seats 69 gauge
popcorn.queue 3 gauge
popcorn.longest_queue 4 peak
```

There is no hidden list that parts add themselves to: a part that you do not name in
`report` is not on the page. A page of 144 numbers takes 2.6 µs on the
[README's](README.md#benchmarks) old laptop.

## Add up what several threads count

Two threads that count into one integer need an atomic, and wait for each other at it. Let
each have its own numbers, and add them up when somebody asks:

<!-- example: examples/telemetry_doors.cpp#doors -->
```cpp
struct door {
  std::uint64_t visitors = 0;
  std::uint64_t biggest_group = 0;

  void let_in(std::uint64_t group) {
    visitors += group;
    if (group > biggest_group)
      biggest_group = group;
  }
  [[nodiscard]] std::array<telemetry::metric, 2> numbers() const {
    return {telemetry::metric{"visitors", visitors},
            telemetry::peak("biggest_group", biggest_group)};
  }
};

int main() {
  door north;
  door south;
  {
    const std::jthread at_north([&] {
      for (const int group : {2, 3, 12})
        north.let_in(static_cast<std::uint64_t>(group));
    });
    const std::jthread at_south([&] {
      for (const int group : {1, 6})
        south.let_in(static_cast<std::uint64_t>(group));
    });
  } // both threads have ended here

  auto sum = north.numbers();
  if (!telemetry::accumulate(sum, south.numbers()))
    return 1; // the two lists do not have the same names
  telemetry::dump("doors", sum, to_screen, nullptr);
}
```

<!-- output: examples/telemetry_doors.out -->
```text
doors.visitors 24
doors.biggest_group 12 peak
```

Counters and gauges add up, and of two peaks the larger one stays: the biggest group at
any one door, not the most people who came in at once through both. A gauge that is no
amount, such as a temperature, has no useful sum: report it for each thread under a name
of its own.

## When it goes wrong

A line is at most 128 bytes with its newline, in small letters, digits, `_` and `.`,
whatever you give:

<!-- example: examples/telemetry_names.cpp#names -->
```cpp
const std::string film = "The very long " + std::string(120, 'o') + "h";
const telemetry::metric numbers[] = {{"sold", 7}, {"Sold today!", 7}, {film, 7}};
telemetry::dump("screen.1", numbers, to_screen, nullptr);
```

<!-- output: examples/telemetry_names.out -->
```text
screen.1.sold 7
screen.1._old_today_ 7
screen.1._he_very_long_ooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooo 7
```

Other characters become `_`, and group and name are cut after 100 bytes together, but
never the number. So a script can always read the line, and two long names may look the
same.

- **`accumulate` says `false`** when the two lists differ in a name, a kind or their
  order. Then it has changed nothing.
- **Reading while another thread counts** is a data race that nothing reports. The program
  above waits for its threads first. Where they go on, make the integers `std::atomic`.
  Only their own thread writes them, so relaxed loads and stores are enough, for a peak
  too. Give each door `alignas(64)`, so that the threads do not slow each other down.
- **Your buffer is full.** `text_emitter`'s function cannot refuse a line. Keep the lines
  that fit, and note in the buffer's own struct that some did not.
- **A name that is a temporary string** must live until `dump` returns, as `film` does.
  The numbers keep a view of it.

## Testing your program

`report` calls whatever you pass it, so a test can pass a function that looks for one
number:

<!-- example: examples/telemetry_cinema_test.cpp#test -->
```cpp
// The value that `part` reports under this name.
std::uint64_t reported(const auto& part, std::string_view name) {
  std::uint64_t found = 0;
  auto look = [&](std::string_view, std::span<const vtr::telemetry::metric> numbers) {
    for (const auto& number : numbers)
      if (number.name == name)
        found = number.value;
  };
  part.report(look);
  return found;
}

int main() {
  ticket_office office;
  office.sell(79);
  office.sell(2); // one seat is left
  const bool right = reported(office, "sold") == 79 && reported(office, "refused") == 1 &&
                     reported(office, "free_seats") == 1;
  std::printf("the numbers are %s\n", right ? "right" : "wrong");
}
```

<!-- output: examples/telemetry_cinema_test.out -->
```text
the numbers are right
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web servers write their `/stats` page with it, and a script reads those pages over
days. It is small and does that. For Prometheus or OpenTelemetry you write the lines
yourself, from the same `metric`s.

- `emit("tickets", numbers);` breaks 1: each part builds an array and then hands it over.
  Wanted: `emit("tickets", counter("sold", sold), gauge("free_seats", free_seats));`.
- `void add_to_page(void* page, std::string_view line) noexcept {` breaks 1: the most
  common wish, a string, needs a function with a `void*`. Wanted: `telemetry::text(page)`.
- `if (!telemetry::accumulate(sum, south.numbers()))` breaks 3: whoever drops the answer
  gets a sum without the second door. Wanted: a warning from the compiler.
- "Tracing, histograms and rates" breaks 4: how long the visitors waited cannot be told by
  one number. Wanted: a histogram with fixed steps, as lines of the same format.
