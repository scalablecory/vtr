# parse: one parser for input that arrives in pieces

What you parse rarely arrives whole. A read ends where the packet ended, in the middle of
a word or between two bytes that belong together. Most programs copy the pieces into one
buffer first, or remember by hand at each byte what they were waiting for.

With this library you write your parser once, as if the text were whole, and it runs over
the pieces where they lie. vtr's web server reads its requests this way. It is a tool for
the authors of parsers: no format comes with it.

It is worth its rules when a parser hands out views of long parts, or when a copy costs
too much. When your text is in memory already, take a plain function over a
`std::string_view`; when one byte and a small state always decide, take a loop over the
bytes.

## A first program

A program colored its output, and both color codes were cut in two on the way:

<!-- example: examples/parse_first.cpp -->
```cpp
// A program's colored output, without the colors. It came in three pieces, and both codes
// are cut in two.
#include "uncolor.hpp"
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/parse/seam.hpp>

int main() {
  constexpr std::string_view first = "test 1 \x1b[3", second = "2mpassed\x1b", third = "[0m\n";
  const std::span<const char> pieces[] = {first, second, third};

  uncolor kernel;
  auto print = [](std::span<const char> text) { std::fwrite(text.data(), 1, text.size(), stdout); };
  vtr::parse::position at;
  vtr::parse::run_segments(kernel, pieces, print, at);
}
```

<!-- output: examples/parse_first.out -->
```text
test 1 passed
```

`run_segments` calls `print` with one part of the text after another. Each part is a view
into one of the pieces; nothing was copied. Afterwards `at` is the place, as a piece and a
byte in it, where the parser stopped. Link `vtr::parse`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a parser

This is `uncolor.hpp`, all of it but its first lines:

<!-- example: examples/uncolor.hpp#kernel -->
```cpp
struct escape { // where text ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte == 0x1b; }
};
struct last_of_code { // where a code ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte >= '@' && byte <= '~'; }
};

class uncolor {
public:
  template <class It, class End, class Sink>
  vtr::parse::status run(It& pos, End end, Sink& sink) {
    using namespace vtr::parse;
    while (!yield_now(pos)) {
      if (in_code_) {
        pos = find<last_of_code>(pos, end);
        if (pos == end)
          return status::need_more;
        ++pos;
        in_code_ = false;
      }
      const It text = pos;
      pos = find<escape>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 2)) // is it ESC and '['? One byte alone does not tell.
        return status::need_more;
      in_code_ = peek(pos, 1) == '[';
      ++pos; // another ESC than a code's is dropped
      if (in_code_)
        ++pos;
    }
    return status::yielded;
  }

private:
  bool in_code_ = false; // the code's end is still to come
};
```

`run` is compiled twice. Over one piece, `It` is a plain `const char*`, and that is as
fast as a loop you write by hand. Only where a decision needs bytes of two pieces does the
same code run with an iterator that steps from one to the next. The rules:

- **Ask before you look ahead.** `available(pos, end, 2)` says whether two bytes are
  there. If not, return `need_more` and leave `pos` at the first byte that you could not
  decide.
- **Do not wait for the end of something long.** Hand out the part that you have, and
  remember where you are in a member, as `in_code_` does. The next piece goes on from
  there.
- **Ask `yield_now(pos)` at the start of each round** of your loop, and return `yielded`
  when it is true. It becomes true when the iterator has stepped into the next piece, and
  returning is the way back to the fast pointer.
- **Look no further ahead than two bytes.** Remember a longer word as a state, one byte
  after another. With `available(pos, end, 4)` the slow iterator starts up to three bytes
  before the end of a piece, a `find` from there runs into the next one, and `span_of`
  over both ends the program.
- Return `done` when a message is complete, and `failed` when it is wrong.

`find` looks for the first byte of a kind. `vector = false` has it look at one byte after
another; for `true` your test must also work on 16 bytes at once
([the header](include/vtr/parse/kernel.hpp) says how). Write `using namespace vtr::parse`
in the function: a pointer does not lead the compiler to `available` and the others.

## Read into the same buffer again and again

A view is good for as long as the piece that it lies in. When the next read goes into the
same buffer, keep the few bytes that could not be decided, and put them in front:

<!-- example: examples/parse_stream.cpp#feed -->
```cpp
class color_remover {
public:
  // Calls `print` with each part of the text; the parts lie in `piece`.
  template <class Print>
  void feed(std::span<const char> piece, Print print) {
    const std::span<const char> buffers[] = {left_, piece};
    vtr::parse::position at;
    vtr::parse::run_segments(kernel_, buffers, print, at);
    std::string left; // what cannot be decided yet: an ESC at the very end
    for (; at.buffer < 2; at = {at.buffer + 1, 0}) {
      const auto rest = buffers[at.buffer].subspan(at.offset);
      left.append(rest.data(), rest.size());
    }
    left_ = std::move(left);
  }

private:
  uncolor kernel_;
  std::string left_;
};
```

With this, `make 2>&1 | parse_stream` prints a build without colors. `left_` never holds
more than one byte here, because `run` never asks for more than two. When the input ends,
what is still in `left_` is a token that was cut off: here it is an ESC, and it is
dropped. If your parser joins the parts of a name, limit how long that may become.

## When it goes wrong

The library does not fail and throws nothing. `run_segments` returns the status of your
parser: `done`, `failed` with the reason in a member of yours, or `need_more`, and that
is also the answer when the text simply ended. What your function `print` throws goes
through to the caller.

One mistake ends the program: `span_of` over bytes from two pieces, because a view cannot
lie in both. It means that your `run` went on after `yield_now` was true, looked more than
two bytes ahead, or used a position from an earlier round of its loop.

## Testing your program

A parser that is wrong only when the cut falls after the third byte passes every ordinary
test. `check_splits` cuts a text at every place, into two pieces and into three, and
compares the results. It gives your function the pieces and compares what that returns. It
is in `<vtr/parse/testing/check_splits.hpp>`:

<!-- example: examples/parse_check.cpp#check -->
```cpp
std::string without_colors(vtr::parse::testing::buffers pieces) {
  std::string text;
  auto append = [&](std::span<const char> part) { text.append(part.data(), part.size()); };
  uncolor kernel;
  vtr::parse::position at;
  vtr::parse::run_segments(kernel, pieces, append, at);
  return text;
}
```

<!-- example: examples/parse_check.cpp#call -->
```cpp
const auto bad = vtr::parse::testing::check_splits(text, run, 64); // three pieces too
if (bad)
  std::printf("%s: wrong when cut after %zu bytes\n", name, bad->first);
else
  std::printf("%s: right however it is cut\n", name);
```

The second parser here starts anew with each piece:

<!-- output: examples/parse_check.out -->
```text
uncolor: right however it is cut
forgetful: wrong when cut after 3 bytes
```

It finds a result that depends on the cuts, not one that is always wrong: compare the
whole text's result with the one that you expect too.

Each piece is a heap block of exactly its size, so AddressSanitizer reports a read past
the end. The three pieces are tried for texts shorter than the last argument, 64 bytes
here: their number grows with the square of the length. For input from strangers, fuzz
your parser as well; `libraries/net/http/fuzz/request_parser_fuzz.cpp` does it with random
cuts.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It carries the request parser of a web server, and does what it says. The rules for `run`
are more than anyone gets right the first time, and only a test finds the mistake.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `while (!yield_now(pos)) {` breaks 1: the library's own bookkeeping is in every parser.
  Wanted: `run` returns after each decision, and `run_segments` calls it again.
- `using namespace vtr::parse;` breaks 2: without it the compiler says that `available`
  was not declared, and nothing says why. Wanted: `pos.available(2)`.
- "a span across a seam is broken, and panics" breaks 2: a parser that looks further ahead
  than two bytes compiles, and ends the program on some cuts. Wanted: a `find` that stops
  at the end of its piece.
- `std::string left; // what cannot be decided yet: an ESC at the very end` breaks 4:
  every program that reads into one buffer needs these lines. Wanted:
  `vtr::parse::feeder<uncolor>` with `feed(piece, print)`.
