# throw-trace-linux: where an exception was thrown, on Linux

A log says `vector::_M_range_check`, and nothing else. Which of the hundred vectors was
it? With [`throw-trace`](../../../libraries/core/throw-trace/USAGE.md) each exception
remembers the functions that led to it, also when it comes from inside the C++ library.
This component is the part of `throw-trace` that does the remembering on Linux, and comes
with it. Read that page first; this one is for a program whose names stay at home.

**Look at the debugger first.** If you can run the failing case, `catch throw` in `gdb`
stops there and shows every variable. For a program that ends, `coredumpctl gdb` opens
what it left. `std::stacktrace` of C++23 knows only the place where you ask for it, which
in a `catch` is too late. Take this for a program that catches the exception and goes on,
where nobody watches.

## What you get

In CMake, `vtr_throw_trace(bakery)` writes the names of the functions, and the files and
lines, into the program. Where they should not be in it, because it is to be small or goes
to strangers, link `vtr::throw-trace-capture` instead. `vtr::throw_trace::print(e)` then
prints addresses, and says which build of the program they belong to.

You need a program at home that still has its debug information: compile with `-g`, keep
that file, and install one that you have treated with `strip`.

A throw that is caught took 2.3 µs with the capture on a Ryzen 9 5950X
([README](README.md#benchmarks)). Any thread may throw.

**The C++ library must be a shared one,** as it is unless you ask for
`-static-libstdc++`. With that the program does not link, or ends at its first throw.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/interpose_example.cpp#bakery -->
```cpp
static double price_of(const std::vector<double>& prices, std::size_t cake) {
  return prices.at(cake);
}

static double add_up(const std::vector<double>& prices) {
  return price_of(prices, 0) + price_of(prices, 7);
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({3.20, 2.80}));
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
```

Its trace starts with a line such as `image: build 8c1f... at 0x55e4750cf000`, and each
function of the program is a line such as `#3 0x55e4750d1357`. At home,
[`tools/symbolize/symbolize.py`](../../../tools/symbolize/symbolize.py) names them:
`symbolize.py bakery trace.txt`. It refuses a program of another build. These are the
program's own functions in what it prints:

<!-- output: examples/interpose_example.out -->
```text
std::out_of_range: vector::_M_range_check: __n (which is 7) >= this->size() (which is 2)
  price_of at interpose_example.cpp:10
  add_up at interpose_example.cpp:14
  main at interpose_example.cpp:19
```

What has no trace is in [throw-trace's
guide](../../../libraries/core/throw-trace/USAGE.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the place, and takes no time until something is thrown.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A statically linked C++ runtime (`-static-libstdc++`, `-static`)" breaks 3: programs
  that are to run on many versions of Linux are often built like that. Wanted: a capture
  for it.
