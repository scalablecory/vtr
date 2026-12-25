# signal-filter: five numbers that take the hum out

A sensor reads what you want and what you do not: mains hum, jitter, a slow drift. A
filter takes the one from the other, and the usual small one is five numbers, from a
tool, a data sheet or [`filter-design`](../filter-design/USAGE.md). This library runs
them, a sample at a time, for anything that comes as a row of numbers.

![A heartbeat buried in mains hum, and the same heartbeat after one
section](examples/filter_picture.svg)

## A first program

That heartbeat, hum and all, through one filter.

<!-- example: examples/filter_first.cpp -->
```cpp
// Takes the mains hum out of a heartbeat.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/signal_filter/section.hpp>

using namespace vtr::signal_filter;

// A heart at 75 beats a minute, in millivolts, as an electrode on the skin finds it.
double heart(double t) {
  const auto wave = [t = std::fmod(t, 0.8)](double height, double at, double width) {
    return height * std::exp(-std::pow((t - at) / width, 2));
  };
  return wave(0.12, 0.15, 0.03) + wave(1, 0.32, 0.012) - wave(0.2, 0.35, 0.012) +
         wave(0.25, 0.55, 0.05);
}

int main() {
  // Takes out 50 Hz, at 500 samples a second: SciPy's iirnotch(50, 5, fs=500).
  const section_coefficients notch{0.940809, -1.522261, 0.940809, -1.522261, 0.881619};
  section_state state; // at rest

  double before = 0, after = 0; // how far the signal is from the heart, at worst
  for (int i = 0; i < 2000; ++i) {
    const double t = i / 500.0, hum = 0.5 * std::sin(2 * std::numbers::pi * 50 * t);
    const auto clean = advance(notch, state, heart(t) + hum);
    if (!clean)
      return 1;
    if (t > 0.5) { // the filter has settled
      before = std::max(before, std::fabs(hum));
      after = std::max(after, std::fabs(*clean - heart(t)));
    }
  }
  std::printf("off by up to %.2f mV before, %.2f mV after\n", before, after);
}
```

<!-- output: examples/filter_first.out -->
```text
off by up to 0.48 mV before, 0.08 mV after
```

The hum is gone. The 0.08 mV are the price: the filter bends the beat a little too, right
after its tip. The five numbers are `b0`, `b1`, `b2`, `a1` and `a2` of a second-order
section, or biquad. SciPy prints them in this order, with an `a0` of 1 in the middle that
you leave out. They belong to one number of samples a second: for another, ask the tool
again. `state` is what the filter remembers, so each signal has its own. `advance` returns
a `std::expected`: the sample, or a `section_error`. Link `vtr::signal-filter`.

(`examples/filter_picture.cpp` draws the picture, with the same five numbers.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Filter more steeply

One section takes away gently. For a steeper filter, a tool gives several sections, and a
sample goes through them in turn. `filter` is short for `vtr::signal_filter`.

<!-- example: examples/filter_steep.cpp#low_pass -->
```cpp
// Keeps what is below 1 kHz, at 8000 samples a second.
class low_pass {
  // The rows of SciPy's butter(4, 1000, fs=8000, output='sos') without their fourth number,
  // which is 1.
  static constexpr std::array<filter::section_coefficients, 2> sections{{
      {0.0102095, 0.0204190, 0.0102095, -0.855398, 0.209715},
      {1, 2, 1, -1.113030, 0.574062},
  }};
  static_assert(filter::validate(sections[0]) && filter::validate(sections[1]));
  std::array<filter::section_state, 2> states{};

public:
  double operator()(double sample) {
    for (int s = 0; s < 2; ++s) {
      const auto result = evaluate(sections[s], states[s], sample);
      states[s] = result.next;
      sample = result.output;
    }
    return sample;
  }
};
```

How much of a tone comes out, at six pitches:

<!-- output: examples/filter_steep.out -->
```text
 125 Hz  100 % ##############################
 250 Hz  100 % ##############################
 500 Hz  100 % ##############################
1000 Hz   71 % #####################
2000 Hz    3 % #
3000 Hz    0 %
```

`advance` checks the five numbers for each sample. Here they are constants, so the
compiler checks them, and `evaluate` does the arithmetic alone. It hands back the output
and the next state, and a sample that is infinite stays in that state for good: where one
can come, ask `finite(result)` before you keep it.

For many channels of sound, [`audio-process`](../audio-process/USAGE.md) has this loop
ready.

## Change the filter while it runs

Someone turns the tone knob, and the five numbers change in the middle of a sound. What
the filter remembers belongs to the old ones, and is heard as a click. So keep the last
two samples in and out as well:

<!-- example: examples/filter_switch.cpp#record -->
```cpp
const double sample = std::sin(0.013 * i);
const double output = advance(now, state, sample).value_or(0);
record(history, sample, output);
```

(`history` is a `section_history`: `x1` and `x2` in, `y1` and `y2` out, 1 the newer.) At
the change, let `project_state` work out what the new filter would remember, had it been
given those samples:

<!-- example: examples/filter_switch.cpp#project -->
```cpp
if (how == change::project)
  state = project_state(now, history).value_or(filter::section_state{});
```

The largest step from one sample to the next, for a tone that rises by 0.013 a sample at
its steepest, when a dark filter is changed for a bright one:

<!-- output: examples/filter_switch.out -->
```text
the state as it was    0.280
a state of zero        0.897
the state projected    0.061
```

Much smaller, and still a bump: the two filters differ in how they pass this tone. When
that is too much, fade from one to the other, as
[`audio-transition`](../audio-transition/USAGE.md) does.

The same call starts a filter that has already settled, without a swing at the beginning:
for a sensor that stands at `level`, give a low-pass the history
`{level, level, level, level}`, and a high-pass `{level, level, 0, 0}`.

## When it goes wrong

`validate` looks at five numbers, and `advance` does so again for each sample. A sample
that is refused leaves the state as it was: leave it out, and the next one goes through.
`describe` has the reason in words:

<!-- example: examples/filter_refused.cpp#refused -->
```cpp
const auto show = [](const char* what, const auto& result) {
  std::printf("%s: %s\n", what, result ? "fine" : describe(result.error()));
};
show("the notch", filter::validate({0.940809, -1.522261, 0.940809, -1.522261, 0.881619}));
show("with other signs", filter::validate({0.940809, -1.522261, 0.940809, 1.522261, -0.881619}));
filter::section_state state;
show("a sample of 1/0", filter::advance({}, state, INFINITY));
show("the sample after it", filter::advance({}, state, 0.5));
```

<!-- output: examples/filter_refused.out -->
```text
the notch: fine
with other signs: the filter would grow louder without end; are the signs of a1 and a2 right?
a sample of 1/0: the sample is infinite, or not a number
the sample after it: fine
```

Some tools write `a1` and `a2` with the other sign. Not each such filter is refused, so
compare a few outputs with the tool's.

## Testing your program

A filter is arithmetic: the same samples give the same output. Two tests find most
mistakes: a constant 1, which a low-pass brings back to 1 and the notch above too, and a
tone at the pitch you meant to take out. The functions are `constexpr`, so the first can
be a `static_assert`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is tested against an independent reference, and it asks nothing of the
machine it runs on. It is a part for building filters more than a filter that you pick up
and use.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const section_coefficients notch{0.940809, -1.522261, 0.940809, -1.522261, 0.881619};`
  breaks 1: five magic numbers from another tool, wrong for each other sample rate.
  Wanted: `notch(500, 50, 5)`, here or in `filter-design`, which has no notch either.
- `states[s] = result.next;` breaks 1: carrying the state is the filter's work, and here
  it is the program's. Wanted: `filter::chain<2> low_pass(sections);`, and
  `low_pass(sample)`.
- `record(history, sample, output);` breaks 1: four more numbers to keep for each sample,
  for a change that may never come. Wanted: `low_pass.change(sections)`.
- Held by the release check: `tests/section_test.cpp`.
