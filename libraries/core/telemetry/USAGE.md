# telemetry: count what a running program does, and show it

How many tickets were sold, how many seats are free, how long did the queue get? Your
program knows, and `vtr::telemetry` lets you see it: a line for each number, for a screen,
a web page or a script. Counting costs you `++sold` and nothing else, because the counters
are your own integers.

## A first program

<!-- example: examples/telemetry_example.cpp -->
```cpp
// A cinema's ticket office counts what it does, and prints it.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/telemetry/counters.hpp>

using namespace vtr::telemetry;

int main() {
  std::uint64_t sold = 0, refused = 0, free_seats = 80;
  for (int visitor = 1; visitor <= 100; ++visitor)
    if (free_seats == 0) {
      ++refused;
    } else {
      ++sold;
      --free_seats;
    }

  std::string page;
  text(page)("tickets", counter("sold", sold), counter("refused", refused),
             gauge("free_seats", free_seats));
  std::fputs(page.c_str(), stdout);
}
```

<!-- output: examples/telemetry_example.out -->
```text
tickets.sold 80
tickets.refused 20
tickets.free_seats 0 gauge
```

`text(page)` appends to the string, a line for each number, after the name of the group
they belong to. There are three kinds of number, and the line says which it is, so a
reader knows what to do with it:

| Kind | It is | Example | Line ends in |
|---|---|---|---|
| `counter` | what happened since the start; it only grows | tickets sold | the number |
| `gauge` | how things are now; it rises and falls, below zero too | seats free, degrees | `gauge` |
| `peak` | the most there ever was | longest queue | `peak` |

The page has the numbers of the moment in which you made it. To count per minute, make two
and subtract; the library keeps no history. Link `vtr::telemetry`; its headers need no
operating system.

**Counters are unsigned, and all numbers are whole.** `counter("sold", sold)` with an `int
sold` does not compile, since an `int` can be negative and a count cannot: declare it
`std::uint64_t`, or `unsigned`. Nor does a fraction. Take a smaller unit and say so in the
name: `gauge("freezer_millicelsius", -17'900)`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Report many parts at once

Each part of a program knows its own numbers. Give it a function `report` that hands them
to whoever asks. One number cannot say how long the visitors waited, so the popcorn stand
has a `histogram`, from `<vtr/telemetry/histogram.hpp>`, which counts how many waited up
to 30 seconds, up to 60, and up to 300:

<!-- example: examples/cinema.hpp#parts -->
```cpp
namespace telemetry = vtr::telemetry;
using telemetry::counter, telemetry::gauge, telemetry::peak;

struct ticket_office {
  std::uint64_t free_seats = 80, sold = 0, refused = 0;

  void sell(std::uint64_t tickets) {
    if (tickets > free_seats) {
      ++refused;
      return;
    }
    sold += tickets;
    free_seats -= tickets;
  }
  void report(auto& emit) const {
    emit("tickets", counter("sold", sold), counter("refused", refused),
         gauge("free_seats", free_seats));
  }
};

struct popcorn_stand {
  std::uint64_t queue = 0, longest_queue = 0;
  telemetry::histogram<3> waited{30, 60, 300}; // seconds
  int freezer = -18;                           // degrees Celsius

  void arrive() { longest_queue = std::max(longest_queue, ++queue); }
  void serve(std::uint64_t seconds) {
    --queue;
    waited.add(seconds);
  }
  void report(auto& emit) const {
    emit("popcorn", gauge("queue", queue), peak("longest_queue", longest_queue),
         gauge("freezer_celsius", freezer));
    waited.report(emit, "popcorn.waited_seconds");
  }
};
```

Then name the parts in one place, and here is a page for a web server:

<!-- example: examples/telemetry_cinema.cpp#page -->
```cpp
std::string write_page(const ticket_office& office, const popcorn_stand& stand) {
  std::string page;
  telemetry::report(telemetry::text(page), office, stand);
  return page;
}

int main() {
  ticket_office office;
  popcorn_stand stand;
  for (const auto family : {2u, 5u, 4u, 70u}) {
    office.sell(family);
    stand.arrive();
  }
  for (const auto seconds : {20u, 45u, 400u})
    stand.serve(seconds);

  std::fputs(write_page(office, stand).c_str(), stdout);
}
```

<!-- output: examples/telemetry_cinema.out -->
```text
tickets.sold 11
tickets.refused 1
tickets.free_seats 69 gauge
popcorn.queue 1 gauge
popcorn.longest_queue 4 peak
popcorn.freezer_celsius -18 gauge
popcorn.waited_seconds.up_to_30 1
popcorn.waited_seconds.up_to_60 2
popcorn.waited_seconds.up_to_300 2
popcorn.waited_seconds.count 3
popcorn.waited_seconds.sum 465
```

Each `up_to` includes the smaller ones: two of the three visitors waited 60 seconds or
less, and one longer than 300. The average is `sum` divided by `count`, once there is one.
The steps are yours, in any unit, but each has to be larger than the one before: if not,
the program ends when it makes the histogram. One with three steps is 64 bytes, and `add`
compares and adds, no more.

There is no hidden list that parts add themselves to: a part that you do not name in
`report` is not on the page. A lambda, `[&](auto& emit) { emit("weather", ...); }`, can
stand in place of an object with a `report`. A page of 144 numbers takes 2.6 µs on the
[README's](README.md#benchmarks) old laptop.

`text` writes into anything that has `append(std::string_view)`, and calls it once for
each line, which ends in a newline. Where there is no memory to spare, that can be an
array of your own with a length, whose `append` leaves out a line that does not fit, and
counts it. On a board that prints each line at once, `append` prints.

## Add up what several threads count

Two threads that count into one integer need an atomic, and wait for each other at it. Let
each have its own numbers, and add them up when somebody asks:

<!-- example: examples/telemetry_doors.cpp#doors -->
```cpp
struct door {
  std::uint64_t visitors = 0, biggest_group = 0;

  void let_in(std::uint64_t group) {
    visitors += group;
    biggest_group = std::max(biggest_group, group);
  }
  [[nodiscard]] std::array<telemetry::metric, 2> numbers() const {
    return {telemetry::counter("visitors", visitors),
            telemetry::peak("biggest_group", biggest_group)};
  }
};

int main() {
  door north, south;
  {
    const std::jthread at_north([&] {
      for (const auto group : {2u, 3u, 12u})
        north.let_in(group);
    });
    const std::jthread at_south([&] {
      for (const auto group : {1u, 6u})
        south.let_in(group);
    });
  } // both threads have ended here

  auto sum = north.numbers();
  if (!telemetry::accumulate(sum, south.numbers()))
    return 1; // the two lists do not have the same names
  std::string page;
  telemetry::text(page)("doors", sum);
  std::fputs(page.c_str(), stdout);
}
```

<!-- output: examples/telemetry_doors.out -->
```text
doors.visitors 24
doors.biggest_group 12 peak
```

Counters and gauges add up, and of two peaks the larger one stays: the biggest group at
any one door, not the most people who came in at once through both. A gauge that is no
amount, such as a speed, has no useful sum: report it for each thread under a name of its
own. `accumulate` says `false`, and changes nothing, when the lists differ in a name, a
kind or their order, and the compiler warns when you do not look at the answer. Two
histograms with the same steps add up the same way: `accumulate(sum, south.waited)`.

This program waits for its threads before it reads. To read **while they go on counting**,
plain integers are not enough: that is a data race, and nothing reports it. Make them
atomic. Only one thread writes this door, so it needs no locked instruction, just loads
and stores as before:

<!-- example: examples/telemetry_live.cpp#live -->
```cpp
// On a cache line of its own, so that two doors do not slow each other down.
class alignas(64) door {
public:
  // Only the door's own thread calls this, so loading and storing is enough.
  void let_in(std::uint64_t group) {
    visitors_.store(visitors_.load(relaxed) + group, relaxed);
    if (group > biggest_group_.load(relaxed))
      biggest_group_.store(group, relaxed);
  }
  // Any thread may call this, at any time.
  void report(auto& emit) const {
    emit("door", telemetry::counter("visitors", visitors_.load(relaxed)),
         telemetry::peak("biggest_group", biggest_group_.load(relaxed)));
  }

private:
  static constexpr auto relaxed = std::memory_order_relaxed;
  std::atomic<std::uint64_t> visitors_ = 0;
  std::atomic<std::uint64_t> biggest_group_ = 0;
};
```

<!-- output: examples/telemetry_live.out -->
```text
visitors: 250000, and the number never fell: yes
```

The program reads the door over and over while 100,000 groups come in. Two numbers read
together may be from different moments: the group may be in one and not yet in the other.

## When it goes wrong

A line is at most 128 bytes with its newline, in small letters, digits, `_` and `.`,
whatever you give:

<!-- example: examples/telemetry_names.cpp#names -->
```cpp
const std::string film = "The very long " + std::string(120, 'o') + "h";
text(page)("screen.1", counter("sold", 7), counter("Sold today!", 7), counter(film, 7));
```

<!-- output: examples/telemetry_names.out -->
```text
screen.1.sold 7
screen.1._old_today_ 7
screen.1._he_very_long_oooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooo 7
```

Other characters become `_`, and group, dot and name are cut after 99 bytes together, but
never the number. So a script can always read the line, and two long names may look the
same. A long group leaves no room for the names: keep it short.

- **Memory runs out while the page grows.** The string throws `std::bad_alloc`, and that
  comes out of `report` with nothing lost but the page: the counters are as they were. The
  page keeps the lines before it, so throw it away rather than send it. Do not call
  `report` from a function that is `noexcept`, or the exception ends the program.
- **Two threads write one number.** The live door loads and then stores, so with two
  writers some visitors are lost. Give each thread its own door, or use `fetch_add`. A
  histogram is made of plain integers: one thread owns it.
- **A list of numbers is kept.** A `counter` that you put into an array holds the number
  it had then, and only a view of its name: a name made on the spot, like `film + "!"`, is
  gone when the array is printed.

## Testing your program

In place of `text(page)`, `report` takes any function of a group and its numbers, so a
test can pass one that looks for a number. Compare whole numbers, as here, and not only
their `value`: that has no sign, and the freezer's is 18. Its `kind` says
`gauge_below_zero`, which matters too when you write another format, such as Prometheus'.

<!-- example: examples/telemetry_cinema_test.cpp#test -->
```cpp
// Whether `part` reports this number in this group: its name, its kind and its value.
bool reports(const auto& part, std::string_view group, const telemetry::metric& wanted) {
  bool found = false;
  const auto look = [&](std::string_view in, std::span<const telemetry::metric> numbers) {
    for (const auto& number : numbers)
      found = found || (in == group && number == wanted);
  };
  telemetry::report(look, part);
  return found;
}

int main() {
  ticket_office office;
  office.sell(79);
  office.sell(2); // one seat is left
  const bool right = reports(office, "tickets", counter("sold", 79)) &&
                     reports(office, "tickets", counter("refused", 1)) &&
                     reports(office, "tickets", gauge("free_seats", 1)) &&
                     reports(popcorn_stand{}, "popcorn", gauge("freezer_celsius", -18));
  std::printf("the numbers are %s\n", right ? "right" : "wrong");
}
```

<!-- output: examples/telemetry_cinema_test.out -->
```text
the numbers are right
```

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web app writes its `/stats` page with it, and a script reads those pages over days.
It is small and does that. For Prometheus or OpenTelemetry you write the lines yourself,
in a function that takes the place of `text(page)`. If your whole program speaks one of
those already, their client library has the labels and the push that this one lacks.
