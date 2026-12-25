# parse: one parser for input that arrives in pieces

What you parse rarely arrives whole. A read ends where the packet ended, in the middle of
a word or between two bytes that belong together. Most programs copy the pieces into one
buffer first, or remember by hand at each byte what they were waiting for.

With this library you write your parser once, as if the text were whole, and it runs over
the pieces where they lie. It is a tool for the authors of parsers: no format comes with
it.

It is worth it when several bytes decide together and what lies between them is long: line
ends, escapes, boundaries, bodies with their length in front. When your text is in memory
already, a plain function over a `std::string_view` is simpler. When each byte decides
alone, so is a loop over the bytes.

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

int main() {
  constexpr std::string_view first = "Hello,\r", second = "\n..bashrc is back.\r\n.",
                             third = "\r\n";
  const std::span<const char> pieces[] = {first, second, third};

  auto print = [](std::span<const char> text) { std::fwrite(text.data(), 1, text.size(), stdout); };
  if (vtr::parse::run(mail_text{}, pieces, print) != vtr::parse::status::done) {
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

`run` calls `print` with one part of the text after another. The parts of the mail's lines
are views into the pieces; nothing was copied. The pieces may also be one
`std::string_view`. Link `vtr::parse`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a parser

This is `mail_text.hpp`, all of it but its first lines:

<!-- example: examples/mail_text.hpp#parser -->
```cpp
using vtr::parse::any_of;
using vtr::parse::decision;

class mail_text {
public:
  static constexpr std::size_t lookahead = 3; // the most bytes that one decision looks at

  decision step(vtr::parse::cursor& text, auto& print) {
    if (at_line_start_ && text[0] == '.') {
      if (!text.has(3)) // the end of the mail, or only of a dot?
        return decision::need_more;
      const bool last = text[1] == '\r' && text[2] == '\n';
      text.skip(last ? 3 : 1);
      at_line_start_ = last;
      return last ? decision::done : decision::next;
    }
    at_line_start_ = false;
    if (const auto words = text.until(any_of<'\r', '\n'>); !words.empty()) {
      print(words);
      return decision::next;
    }
    if (!text.has(2))
      return decision::need_more;
    if (text[0] != '\r' || text[1] != '\n')
      return decision::failed; // a CR or an LF alone
    text.skip(2);
    print(std::string_view("\n"));
    at_line_start_ = true;
    return decision::next;
  }

  // The input ended here, inside a mail. May it?
  bool finish(auto&) { return false; } // no: only the dot ends a mail

private:
  bool at_line_start_ = true;
};
```

`step` decides one thing: it looks at the next bytes, takes some of them, says what
follows, and the library calls it again. What it must remember until then, it keeps in
members, as `at_line_start_`.

| Look | |
|---|---|
| `text[0]` | the next byte; there is always one |
| `text.has(3)` | whether three are there. If not, return `need_more` |
| `text[2]` | the third, after `has(3)` said yes |

| Take, once in each `step` | |
|---|---|
| `text.skip(2)` | two bytes that you have looked at |
| `text.until(any_of<'\r', '\n'>)` | the bytes before the next CR or LF; `not_digit` stops at what is no digit |
| `text.up_to(n)` | the next bytes, at least one, at most `n`: for a body whose length you know. Count down what is still missing |

`until` and `up_to` give you a part of the text. **A cut ends a part**, so a word can come
in two. Hand the parts on as they come, as `mail_text` does, or put a short word together
in a `vtr::parse::word<24>`: its `add(part)` says no when the word gets longer than 24.

`step` returns

- `next`: decided, go on;
- `need_more`: `has` said no. The library calls again with more bytes, and the same ones
  first, so do not hand out or count anything before you ask;
- `done`: the message ends behind the bytes just taken. Leave your members as they were at
  first: another message may follow;
- `failed`: the text is wrong. Here a CR or an LF alone is: servers that took such a line
  end for a real one have let strangers smuggle in a second mail.

`lookahead` is the largest number that you give to `has`. The library puts that many bytes
side by side where a cut goes through them, which is why your `step` never sees one.

`finish` answers the question that is easy to forget: the input ended here, may it?
Without it your parser does not compile. It may also hand out what it still has, such as a
last line without a line end.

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
    while ((s = feeder_.feed(piece, append_)) == status::done) {
      if (append_.too_long)
        return false;
      std::printf("250 got it, %zu bytes\n", append_.text.size()); // text is a whole mail
      append_.text.clear();
    }
    return s == status::need_more && !append_.too_long; // or it was `failed`
  }

  // The other end has closed. False: in the middle of a mail.
  bool closed() { return feeder_.finish(append_) == vtr::parse::status::done; }

private:
  struct {
    std::string text;
    bool too_long = false;

    void operator()(std::span<const char> part) {
      if (text.size() + part.size() > 10'000'000)
        too_long = true;
      else
        text.append(part.data(), part.size());
    }
  } append_;
  vtr::parse::feeder<mail_text> feeder_;
};
```

Three writes, with two mails in the first, one in the second and a wrong one in the third,
are answered at once. The last line is from another connection, which closed too early:

<!-- output: examples/parse_stream.out -->
```text
250 got it, 14 bytes
250 got it, 15 bytes
250 got it, 7 bytes
554 refused
closed in the middle of a mail
```

**Say when the input ends.** `finish` tells the parser, and you, whether the last message
was whole. If you never call it, nobody notices a message that was cut off. It takes the
same function as `feed`, because the last message may be handed out there.

The loop matters too. A read can hold the end of one message and all of the next, and
`done` says only that one has ended; `feed` takes what it used off the front of `piece`.
Whoever feeds once for each read leaves the second mail unanswered until more bytes come,
and none may.

After `failed` the feeder reads and keeps nothing more. Hang up. It never holds as many
bytes as your `lookahead`, whatever a stranger sends. What you collect yourself needs a
limit of yours, as `text` has here.

What your function gets lies in the buffer or in the feeder. Copy what you need after it
returns.

## When it goes wrong

`run`, `feed` and `finish` return a status:

| | |
|---|---|
| `done` | a message has ended, or the whole input where it may |
| `need_more` | from `feed`: the message goes on. From `run` and `finish`: the input ended in the middle of something |
| `failed` | your parser refused. The reason is a member of yours: `feeder.parser()` leads to it |

The library throws nothing. What your function throws goes through to the caller, and the
feeder counts as failed from then on, since nobody knows which parts were taken.

A mistake in a `step` ends the program with a text that names the rule: `text[2]` or
`skip(3)` without `has(3)`, a second `skip`, `until` or `up_to`, a look after one of them,
`need_more` when `has` did not say no, `has` beyond your `lookahead`, or 64 steps in a row
that take nothing. No input can cause one if the parser keeps the rules, and most show in
the first text that you try.

## Testing your program

One mistake shows only where a cut goes through the wrong place:

<!-- example: examples/parse_check.cpp#wrong -->
```cpp
class word_counter {
public:
  static constexpr std::size_t lookahead = 1;

  decision step(vtr::parse::cursor& text, auto& count) {
    if (text.until(any_of<' '>).empty())
      text.skip(1);
    else
      count(1); // wrong: the word may go on in the next piece
    return decision::next;
  }
  bool finish(auto&) { return true; }
};
```

`check_parser` cuts a text at every place, and lets it end at every place too. It is in
`<vtr/parse/testing/check_parser.hpp>`:

<!-- example: examples/parse_check.cpp#call -->
```cpp
const auto wrong = vtr::parse::testing::check_parser<Parser>(text);
if (!wrong)
  std::printf("%s: the same however it is cut\n", name);
else if (wrong->cut)
  std::printf("%s: \"%.*s\" is read otherwise when cut at byte %zu\n", name,
              static_cast<int>(wrong->end), text.data(), *wrong->cut);
```

<!-- output: examples/parse_check.out -->
```text
mail_text: the same however it is cut
word_counter: "cu" is read otherwise when cut at byte 1
```

It finds a result that depends on the cuts, not one that is always wrong: compare the
whole text's result with the one that you expect too. It understands parsers that hand out
text and numbers; for others, its second argument writes down what comes.

Each piece is a heap block of exactly its size, so AddressSanitizer reports a read past
the end. For input from strangers, fuzz your parser as well;
[`seam_fuzz.cpp`](fuzz/seam_fuzz.cpp) does it with random cuts.

## How fast it is

A mail of 4 KB takes about a third of the time that a loop with a state for each byte
needs, because `until` looks at sixteen bytes at once ([numbers](README.md#benchmarks)).
Each decision has a price: a format with many short parts gains less.

Where that price is too high there is a second way to write a parser, a `run` over an
iterator ([its rules](include/vtr/parse/kernel.hpp)). vtr's web server reads its requests
so, with a third fewer instructions than by steps. You then keep the rules above yourself.
Begin with `step`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).
