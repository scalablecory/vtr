# parse: one parser for input that arrives in pieces

What you parse rarely arrives whole. A read ends where the packet ended, in the middle of
a word or between two bytes that belong together. Most programs copy the pieces into one
buffer first, or remember by hand at each byte what they were waiting for.

With this library you write your parser once, as if the text were whole, and it runs over
the pieces where they lie. vtr's web server reads its requests this way. It is a tool for
the authors of parsers: no format comes with it.

It is worth its rules when several bytes decide together and what lies between them is
long: line ends, escapes, boundaries. When your text is in memory already, take a plain
function over a `std::string_view`. When each byte decides alone, take a loop over the
bytes. When a length comes first and then that many bytes, count them down yourself; this
library does not help with that part.

## A first program

A mail travels as lines that end with CR LF. A line with only a dot ends it, so a dot
that begins any other line is sent twice. This one was cut in two bad places:

<!-- example: examples/parse_first.cpp -->
```cpp
// A mail as it came from the network, in three pieces. One cut is between CR and LF, the other
// inside the five bytes that end the mail.
#include "mail_text.hpp"
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/parse/seam.hpp>

int main() {
  constexpr std::string_view first = "Hello,\r", second = "\n..bashrc is back.\r\n.",
                             third = "\r\n";
  const std::span<const char> pieces[] = {first, second, third};

  mail_text kernel;
  auto print = [](std::span<const char> text) { std::fwrite(text.data(), 1, text.size(), stdout); };
  vtr::parse::position at;
  if (vtr::parse::run_segments(kernel, pieces, print, at) != vtr::parse::status::done) {
    std::puts("(the rest of the mail is missing)");
    return 1;
  }
}
```

<!-- output: examples/parse_first.out -->
```text
Hello,
.bashrc is back.
```

`run_segments` calls `print` with one part of the text after another. The parts of the
mail's lines are views into the pieces; nothing was copied. Afterwards `at` is the place,
as a piece and a byte in it, where the parser stopped. Link `vtr::parse`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a parser

This is `mail_text.hpp`, all of it but its first lines:

<!-- example: examples/mail_text.hpp#kernel -->
```cpp
struct line_end { // where text ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte == '\r' || byte == '\n'; }
};

class mail_text {
public:
  template <class It, class End, class Sink>
  vtr::parse::status run(It& pos, End end, Sink& sink) {
    using namespace vtr::parse;
    while (!yield_now(pos)) {
      if (at_line_start_) {
        if (pos == end)
          return status::need_more;
        if (*pos == '.') {
          if (!available(pos, end, 3)) // the end of the mail, or only of a dot?
            return status::need_more;
          const bool last = peek(pos, 1) == '\r' && peek(pos, 2) == '\n';
          ++pos; // this dot is not part of the text
          if (last) {
            ++pos, ++pos;
            return status::done;
          }
        }
        at_line_start_ = false;
        continue;
      }
      const It text = pos;
      pos = find<line_end>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 2))
        return status::need_more;
      if (peek(pos, 0) != '\r' || peek(pos, 1) != '\n')
        return status::failed; // a CR or an LF alone
      ++pos, ++pos;
      sink(std::string_view("\n"));
      at_line_start_ = true;
    }
    return status::yielded;
  }

private:
  bool at_line_start_ = true;
};
```

`run` is compiled twice. Over one piece, `It` is a plain `const char*`. Only where a
decision needs bytes of two pieces does the same code run with an iterator that steps from
one to the next. So it is about as fast as a loop with a state for each byte, which this
format needs five of: 0.8 to 1.2 times its time for a mail of 4 KB, with Clang and with
GCC. The rules:

- **Ask before you look ahead.** `available(pos, end, 2)` says whether two bytes are
  there. If not, return `need_more` and leave `pos` at the first byte that you could not
  decide.
- **Never ask for more than must still come.** After a dot at the start of a line, two
  more bytes always follow. A parser that waited for a fourth would wait for ever: the
  sender has sent everything, and waits for your answer.
- **Do not wait for the end of something long.** Hand out the part that you have before
  you return `need_more`, and remember where you are in a member, as `at_line_start_`
  does. The next piece goes on from there.
- **Ask `yield_now(pos)` before every decision**, so at the start of each round of your
  loop, and return `yielded` when it is true. It becomes true as soon as the slow iterator
  has moved, and returning is the way back to the fast pointer.
- **Return `done` behind the last byte** of a message, with your members as they were at
  first, and `failed` when it is wrong. Here a CR or an LF alone is wrong: servers that
  took such a line end for a real one have let strangers smuggle in a second mail.

`find` looks for the first byte of a kind. `vector = false` has it look at one byte after
another; for `true` your test must also work on 16 bytes at once
([the header](include/vtr/parse/kernel.hpp) says how). Write `using namespace vtr::parse`
in the function: a pointer does not lead the compiler to `available` and the others.

## Read into the same buffer again and again

A connection gives you bytes in one buffer, which the next read overwrites. A `feeder`
runs your parser over each read. It keeps the one or two bytes that could not be decided
yet, in itself, and puts them before the next read:

<!-- example: examples/parse_stream.cpp#feed -->
```cpp
class mail_receiver {
public:
  // Bytes have come. False: hang up.
  bool take(std::span<const char> piece) {
    using vtr::parse::status;
    status s;
    while ((s = feeder_.feed(piece, [&](auto part) { append(part); })) == status::done) {
      if (too_long_)
        return false;
      std::printf("250 got it, %zu bytes\n", text_.size()); // text_ is a whole mail
      text_.clear();
    }
    return s == status::need_more && !too_long_; // or it was `failed`
  }

private:
  void append(std::span<const char> part) {
    if (text_.size() + part.size() > 10'000'000)
      too_long_ = true;
    else
      text_.append(part.data(), part.size());
  }

  vtr::parse::feeder<mail_text, 3> feeder_; // 3: the most that mail_text asks for
  std::string text_;
  bool too_long_ = false;
};
```

Three writes, with two mails in the first, one in the second and a wrong one in the third,
are answered at once:

<!-- output: examples/parse_stream.out -->
```text
250 got it, 14 bytes
250 got it, 15 bytes
250 got it, 7 bytes
554 refused
```

The loop matters. A read can hold the end of one message and all of the next, and `done`
says only that one has ended; `feed` takes what it used off the front of `piece`. Whoever
feeds once for each read leaves the second mail unanswered until more bytes come, and none
may.

After `failed` the feeder reads and keeps nothing more. Hang up. It never holds more bytes
than your parser asks for at once, whatever a stranger sends. What you collect yourself
needs a limit of yours, as `text_` has here.

What your function gets lies in the buffer or in the feeder. Copy what you need after it
returns.

## When it goes wrong

The library itself throws nothing. `run_segments` and `feed` return the status of your
parser: `done`, `failed` with the reason in a member of yours (`feeder.kernel()` leads to
it), or `need_more`, and that is also the answer when the text simply ended. So when the
connection closes inside a message, you must know it: here `text_` is not empty, or
`undecided()` is not 0.

What your function throws goes through to the caller, and the feeder counts as failed from
then on, since nobody knows which parts were taken.

Two mistakes end the program:

- `span_of` over bytes from two pieces, because a view cannot lie in both. Your `run` went
  on after `yield_now` was true, waited for the end of something long, or used a position
  from an earlier round of its loop.
- A `feeder<your_parser, 3>` whose parser leaves three bytes or more undecided. The number
  is the largest one that you give to `available`.

## Testing your program

A parser that is wrong only when the cut falls after the third byte passes every ordinary
test. `check_splits` cuts a text at every place, into two pieces and into three. It gives
your function the pieces and compares what that returns. It is in
`<vtr/parse/testing/check_splits.hpp>`:

<!-- example: examples/parse_check.cpp#check -->
```cpp
std::string text_of(vtr::parse::testing::buffers pieces) {
  std::string text;
  auto append = [&](std::span<const char> part) { text.append(part.data(), part.size()); };
  mail_text kernel;
  vtr::parse::position at;
  const auto status = vtr::parse::run_segments(kernel, pieces, append, at);
  return text + (status == vtr::parse::status::done ? "(end)" : "(more)");
}
```

<!-- example: examples/parse_check.cpp#call -->
```cpp
const auto bad = vtr::parse::testing::check_splits(mail, run, 64); // three pieces too
if (bad)
  std::printf("%s: wrong when cut at byte %zu\n", name, bad->first);
else
  std::printf("%s: right however it is cut\n", name);
```

The second parser here starts anew with each piece:

<!-- output: examples/parse_check.out -->
```text
text_of: right however it is cut
forgetful: wrong when cut at byte 1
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
- "a span across a seam is broken, and panics" breaks 2: a parser that breaks one of the
  rules compiles, and ends the program on some cuts. Wanted: rules that the compiler or
  the library keeps.
- `vtr::parse::feeder<mail_text, 3> feeder_; // 3: the most that mail_text asks for`
  breaks 2: a number that must match another file. Wanted: the parser says it, or the
  library finds it.
