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
alone, so is a loop over the bytes. And for lines from a file or a terminal, take
`std::getline` and `find`: that waits for whole lines, of any length, which a server with
many connections cannot do.

## A first program

A mail travels as lines that end with CR LF. A line with only a dot ends it, so a dot
that begins any other line is sent twice. This program prints a mail while it arrives, and
stops where the mail ends. The parser, `mail_text.hpp`, comes [after
it](#write-a-parser):

<!-- example: examples/parse_first.cpp -->
```cpp
// Prints a mail while it comes in on standard input, in whatever pieces it comes.
#include "mail_text.hpp"
#include <cerrno>
#include <cstdio>
#include <span>
#include <unistd.h>
#include <vtr/parse/feeder.hpp>

int main() {
  using vtr::parse::status;
  const auto print = [](std::span<const char> text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout); // so that you see each piece as it comes
  };

  vtr::parse::feeder<mail_text> mail;
  status so_far = status::need_more;
  while (so_far == status::need_more && !std::ferror(stdout)) {
    char buffer[4096];
    const auto got = read(STDIN_FILENO, buffer, sizeof buffer);
    if (got < 0 && errno == EINTR) // a signal came first
      continue;
    if (got < 0)
      return std::perror("the mail cannot be read"), 1;
    if (got == 0)
      return std::fputs("\n(the rest of the mail is missing)\n", stderr), 1;
    std::span<const char> piece(buffer, static_cast<std::size_t>(got));
    so_far = mail.feed(piece, print);
  }
  if (std::ferror(stdout)) // a full disk, behind a > on the command line
    return std::perror("the mail cannot be written"), 1;
  if (so_far == status::failed)
    return std::fputs("\n(a line of it does not end with CR LF)\n", stderr), 1;
}
```

<!-- output: examples/parse_first.out -->
```text
$ (printf 'Hello,\r'; sleep 1; printf '\n..bashrc is back.\r\n.'; sleep 1; printf '\r\n') | ./parse_first
Hello,
.bashrc is back.
$ printf 'Hello,\r\nthe key is' | ./parse_first
Hello,
the key is
(the rest of the mail is missing)
$ printf 'Hello,\n.\r\n' | ./parse_first
Hello,
(a line of it does not end with CR LF)
```

The first mail comes in three pieces, a second apart, and is cut in two bad places: one
between CR and LF, the other inside the five bytes that end the mail. The program has no
line about either.

To type one yourself, start `nc -l 127.0.0.1 2525 | ./parse_first`, and in another
terminal `nc -C 127.0.0.1 2525`: with `-C` it ends your lines as a mail server wants them.
Each line appears on the other side, until you send a dot alone.

`feed` calls `print` with one part of the text after another. The parts of the mail's
lines are views into `buffer`, or into the few bytes that the feeder kept from the read
before. It says `done` when a mail has ended:
[one mail after another](#read-into-the-same-buffer-again-and-again) needs a loop around
it. For a text that is in memory already, in one piece or a list of them, there is
`vtr::parse::run(mail_text{}, text, print)`. Link `vtr::parse`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write a parser

This is `mail_text.hpp`, after its `#include <vtr/parse/step.hpp>`:

<!-- example: examples/mail_text.hpp#parser -->
```cpp
using vtr::parse::any_of;
using vtr::parse::decision;

class mail_text {
public:
  static constexpr std::size_t lookahead = 3; // the most bytes that one decision looks at

  decision step(vtr::parse::cursor& text, auto& print) {
    if (at_line_start_ && text[0] == '.') {
      if (!text.has(2) || (text[1] == '\r' && !text.has(3)))
        return decision::need_more; // the end of the mail, or a line with a dot in front?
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
    if (text[0] == '\n')
      return decision::failed; // an LF alone
    if (!text.has(2))
      return decision::need_more;
    if (text[1] != '\n')
      return decision::failed; // a CR alone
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
members, as `at_line_start_`. What it finds it gives to its second argument: `print` is
whatever you gave to `run`, a function or an object with functions of its own.

| Look | |
|---|---|
| `text[0]` | the next byte; there is always one |
| `text.has(3)` | whether three are there. If not, return `need_more` |
| `text[2]` | the third, after `has(3)` said yes |
| `text.ended()` | after `has` said no: whether the input ends here, so that no more will come |

| Take, once in each `step` | |
|---|---|
| `text.skip(2)` | two bytes that you have looked at |
| `text.until(any_of<'\r', '\n'>)` | the bytes before the next CR or LF; `not_digit` stops at what is no digit. If there are none, nothing was taken, and you may go on |
| `text.up_to(n)` | the next bytes, at most `n`: for a body whose length you know. Count down what is still missing |

`until` and `up_to` give you a part of the text. **A cut ends a part**, so a word can come
in two. Hand the parts on as they come, as `mail_text` does, or put a short word together
in a `word`, as the next section does.

`step` returns

- `next`: decided, go on;
- `need_more`: `has` said no. The library calls again with more bytes, and the same ones
  first, so do not hand out or count anything before you ask. When the input has ended, it
  calls once more with the same bytes, and `ended()` is true: decide with what there is,
  or return `need_more` again, which means that the text was cut off;
- `done`: the message ends behind the bytes just taken. Leave your members as they were at
  first: another message may follow. Say it as soon as you know it: `step` is not called
  before the next byte, so a body of length 0 is `done` where its length ends;
- `failed`: the text is wrong. Here a CR or an LF alone is: servers that took such a line
  end for a real one have let strangers smuggle in a second mail.

`lookahead` is the largest number that you give to `has`. The library puts that many bytes
side by side where a cut goes through them, so `text[1]` is the next byte wherever it came
from.

`finish` answers the question that is easy to forget: every byte is taken and the input
ends, may it? Without it your parser does not compile. It may also hand out what it still
has, such as a last line without a line end.

## Read names and values

Lines like `target: 21.5` are read more often than mails. A name and its value are short
and wanted whole, so each goes into a `word<24>`, from `<vtr/parse/word.hpp>`: `add` says
no when it gets longer than 24, `view()` is what is in it, and `clear()` empties it.

<!-- example: examples/parse_settings.cpp#parser -->
```cpp
class setting_lines {
public:
  static constexpr std::size_t lookahead = 2;

  decision step(vtr::parse::cursor& text, auto& settings) {
    if (!have_name_) {
      if (const auto part = text.until(any_of<':', '\r', '\n'>); !part.empty())
        return name_.add(part) ? decision::next : decision::failed; // longer than 24
      if (text[0] != ':' || name_.empty())
        return decision::failed; // a line without a name
      text.skip(1);
      have_name_ = true;
      return decision::next;
    }
    if (const auto part = text.until(any_of<'\r', '\n'>); !part.empty())
      return value_.add(part) ? decision::next : decision::failed;
    std::size_t line_end = 1;
    if (text[0] == '\r') {
      if (text.has(2))
        line_end = text[1] == '\n' ? 2 : 0;
      else if (!text.ended())
        return decision::need_more; // the LF may still come
    }
    if (line_end == 0)
      return decision::failed; // a CR in the middle of a line
    text.skip(line_end);
    line_ends(settings);
    return decision::next;
  }

  bool finish(auto& settings) {
    if (have_name_)
      line_ends(settings); // the last line came without its end
    return name_.empty();  // or there is half a name
  }

private:
  void line_ends(auto& settings) {
    std::string_view value = value_.view();
    if (value.starts_with(' ')) // the one behind the colon
      value.remove_prefix(1);
    settings.set(name_.view(), value);
    name_.clear();
    value_.clear();
    have_name_ = false;
  }

  vtr::parse::word<24> name_;  // put together here: a cut may go through it
  vtr::parse::word<25> value_; // 24, and the space before it
  bool have_name_ = false;
};
```

Both ways to end a line are right here, LF and CR LF, and the last line may lack its end.
That is what `ended()` is for: a CR as the very last byte ends its line, too.

<!-- output: examples/parse_settings.out -->
```text
target = 21.5
night  = 17
window = open
the same however it is cut
```

[The program](examples/parse_settings.cpp) gives the parser an object whose function `set`
prints these lines, and the text in three pieces, cut twice in the middle of a word. The
last line of the output comes from [a check](#testing-your-program).

## Read into the same buffer again and again

A connection gives you bytes in one buffer, which the next read overwrites. A `feeder`,
from `<vtr/parse/feeder.hpp>`, runs your parser over each read. It keeps the one or two
bytes that could not be decided yet, in itself, and puts them before the next read:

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
same function as `feed`, because the last message may be handed out there. (One `finish`
ends one message. Only a parser that looks at bytes behind its message can have more of
them waiting: call it until `undecided()` is 0.)

The loop matters too. A read can hold the end of one message and all of the next, and
`done` says only that one has ended; `feed` takes what it used off the front of `piece`.
Whoever feeds once for each read leaves the second mail unanswered until more bytes come,
and none may.

After `failed` the feeder reads and keeps nothing more. Hang up. (For a log or a file of
settings, where one bad line is to cost only itself, let your `step` note it, take the
rest of the line and return `next`.) It never holds as many
bytes as your `lookahead`, whatever a stranger sends. What you collect yourself needs a
limit of yours, as `text` has here.

What your function gets lies in the buffer or in the feeder. Copy what you need after it
returns.

## When it goes wrong

`run`, `feed` and `finish` return a status:

| | |
|---|---|
| `done` | a message has ended, or the whole input where it may. From the feeder's `finish` also when nothing came since the last message |
| `need_more` | from `feed`: the message goes on. From `run` and `finish`: the input ended in the middle of something, or for `run` before it began, if your `finish` says no |
| `failed` | your parser refused. The reason is a member of yours: `feeder.parser()` leads to it |

A `switch` needs a fourth case, `yielded`, which a parser with a `step` never gives.

The library throws nothing. What your function throws goes through to the caller, and the
feeder counts as failed from then on, since nobody knows which parts were taken.

A mistake in a `step` ends the program with a text that names the rule: `text[2]` or
`skip(3)` without `has(3)`, a second `skip`, `until` or `up_to`, a look after one of them,
`need_more` when `has` did not say no, `has` beyond your `lookahead`, `done` for a message
in a feeder that had no byte, or 64 steps in a row that take nothing. No input can cause
one if the parser keeps the rules, and most show in the first text that you try.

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
a part of text in each call, or numbers. For any other, such as the one with names and
values, a second argument makes an object that writes down what comes:

<!-- example: examples/parse_settings.cpp#check -->
```cpp
struct notes { // writes down what the parser hands out, for the comparison
  std::string& said;
  void set(std::string_view name, std::string_view value) {
    said.append(name).append("=").append(value).append("\n");
  }
};
const auto wrong = vtr::parse::testing::check_parser<setting_lines>(
    "target: 21.5\r\nnight: 17\nwindow: open", [](std::string& said) { return notes{said}; });
```

Each piece is a heap block of exactly its size, so AddressSanitizer reports a read past
the end. For input from strangers, fuzz your parser as well;
[`seam_fuzz.cpp`](fuzz/seam_fuzz.cpp) does it with random cuts.

## How fast it is

A mail of 4 KB takes less than half of the time that a loop with a state for each byte
needs, because `until` looks at sixteen bytes at once ([numbers](README.md#benchmarks)).
Each decision has a price: a format with many short parts gains less.

Where that price is too high there is a second way to write a parser, a `run` over an
iterator ([its rules](include/vtr/parse/kernel.hpp)). vtr's web server reads its requests
so, with a third fewer instructions than by steps. You then keep the rules above yourself.
Begin with `step`.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Parsers with a `step` are tested and fuzzed at every cut; the older way with a `run` reads
every request of vtr's web server. Not there: a report of a program that never calls
`finish`, and a parser in constants. The first parser of a program costs about 2.5 KB.
