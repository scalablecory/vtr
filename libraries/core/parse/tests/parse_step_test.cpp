// Parsers with a `step` (step.hpp): the way through one piece and over the cuts, the end of
// the input, the rules, and check_parser. The parser of fuzz/code_parser.hpp and the kernel
// of fuzz/code_kernel.hpp read the same format, and so does a plain loop.
#include "../fuzz/code_kernel.hpp"
#include "../fuzz/code_parser.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/step.hpp>
#include <vtr/parse/testing/check_parser.hpp>
#include <vtr/parse/word.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using parse::any_of;
using parse::cursor;
using parse::decision;
using parse::not_digit;
using parse::status;
using parse::testing::code_parser;
using vtr::testing::panics;

namespace {

using pieces = std::vector<std::span<const char>>;

struct collector {
  std::string text;
  void operator()(std::span<const char> part) { text.append(part.data(), part.size()); }
};

// What a parser says of `text` in one piece, with the kinds of its answers.
template <class Parser>
std::string said(std::string_view text) {
  collector out;
  const status s = parse::run(Parser{}, text, out);
  return out.text + (s == status::done ? "|done" : s == status::failed ? "|failed" : "|cut off");
}

// "3:abc": a length, a colon and that many bytes, one message after another.
class counted {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& body) {
    if (left_ != 0) {
      const auto part = text.up_to(left_);
      body(part);
      left_ -= part.size();
      return left_ == 0 ? decision::done : decision::next;
    }
    if (const auto part = text.until(not_digit); !part.empty())
      return length_.add(part) ? decision::next : decision::failed;
    if (text[0] != ':' || length_.empty())
      return decision::failed;
    text.skip(1);
    for (const char digit : length_.view())
      left_ = left_ * 10 + static_cast<std::size_t>(digit - '0');
    length_.clear();
    return left_ == 0 ? decision::done : decision::next;
  }
  bool finish(auto&) { return false; }

private:
  parse::word<3> length_;
  std::size_t left_ = 0; // of the body
};

// '/' alone is a character, "//" ends the message: only the end of the input settles a '/'
// that is the last byte. An 'x' may not come last.
class slashes {
public:
  static constexpr std::size_t lookahead = 2;
  decision step(cursor& text, auto& out) {
    if (text[0] == '/' || text[0] == 'x') {
      if (!text.has(2)) {
        if (text[0] == 'x' || !text.ended())
          return decision::need_more;
        out(std::string_view("[/]"));
        text.skip(1);
        return decision::next;
      }
      if (text[0] == '/' && text[1] == '/') {
        text.skip(2);
        return decision::done;
      }
    }
    out(std::string_view("[")), out(std::string_view(&(letter_ = text[0]), 1));
    out(std::string_view("]"));
    text.skip(1);
    return decision::next;
  }
  bool finish(auto& out) {
    out(std::string_view("[end]"));
    return true;
  }

private:
  char letter_ = 0;
};

// Groups of three bytes; what the end leaves is a smaller one.
struct threes {
  static constexpr std::size_t lookahead = 3;
  decision step(cursor& text, auto& out) {
    std::size_t count = 3;
    if (!text.has(3)) {
      if (!text.ended())
        return decision::need_more;
      count = text.has(2) ? 2 : 1;
    }
    out(std::string_view("<"));
    for (std::size_t i = 0; i < count; ++i) {
      const char c = text[i];
      out(std::string_view(&c, 1));
    }
    out(std::string_view(">"));
    text.skip(count);
    return decision::next;
  }
  bool finish(auto&) { return true; }
};

// Takes a byte in every third decision.
class thinker {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& out) {
    if (++thoughts_ % 3 == 0)
      out(text.up_to(1));
    return decision::next;
  }
  bool finish(auto&) { return true; }

private:
  unsigned thoughts_ = 0;
};

// Numbers with a comma between them; the last one needs none.
class numbers {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& number) {
    if (const auto part = text.until(any_of<','>); !part.empty())
      return word_.add(part) ? decision::next : decision::failed;
    text.skip(1);
    return ended(number) ? decision::next : decision::failed;
  }
  bool finish(auto& number) { return ended(number); }

private:
  bool ended(auto& number) {
    if (word_.empty())
      return false;
    int value = 0;
    for (const char digit : word_.view())
      value = value * 10 + (digit - '0');
    number(value);
    word_.clear();
    return true;
  }
  parse::word<4> word_;
};

// Looks at three bytes, then takes what comes before a '!'.
struct looks_then_takes {
  static constexpr std::size_t lookahead = 3;
  decision step(cursor& text, auto& out) {
    if (!text.has(3) && !text.ended())
      return decision::need_more;
    out(text.until(any_of<'!'>));
    return decision::next;
  }
  bool finish(auto&) { return true; }
};

// A parser that breaks the rule given by Which, on the text "ab". But for that it goes on
// through the text, so that no other rule ends it.
enum class rule {
  index,
  skip,
  lookahead,
  skip_twice,
  until_after,
  up_to_after,
  index_after,
  has_after,
  need_more,
  taken_more,
  stuck,
  none
};
template <rule Which>
struct breaker {
  static constexpr std::size_t lookahead = 2;
  decision step(cursor& text, auto&) {
    switch (Which) {
    case rule::index:
      (void)text[1];
      text.skip(1);
      break;
    case rule::skip:
      text.skip(2);
      break;
    case rule::lookahead:
      (void)text.has(3);
      text.skip(1);
      break;
    case rule::skip_twice:
      text.skip(1);
      text.skip(1);
      break;
    case rule::until_after:
      text.skip(1);
      (void)text.until(any_of<'!'>);
      break;
    case rule::up_to_after:
      text.skip(1);
      (void)text.up_to(1);
      break;
    case rule::index_after:
      text.skip(1);
      (void)text[0];
      break;
    case rule::has_after:
      text.skip(1);
      (void)text.has(1);
      break;
    case rule::need_more:
      return decision::need_more;
    case rule::taken_more:
      if (text.has(2)) {
        text.skip(1);
        return decision::next;
      }
      text.skip(1);
      return decision::need_more;
    case rule::stuck:
      return decision::next;
    case rule::none:
      if (text.has(2)) // twice is allowed, and so is a look at what was seen
        (void)(text.has(1) && text[1] == 'b');
      text.skip(1);
      break;
    }
    return decision::next;
  }
  bool finish(auto&) { return true; }
};
template <rule Which>
bool breaks() {
  void (*volatile run)() = [] { (void)parse::run(breaker<Which>{}, "ab", [](char) {}); };
  return panics([&] { run(); });
}

// Messages that end before a '|', which it leaves.
class until_bar {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& out) {
    const auto part = text.until(any_of<'|'>);
    out(part);
    return part.empty() ? decision::done : decision::next;
  }
  bool finish(auto&) { return true; }
};

// Counts a word for each part of one: right only when no cut goes through a word.
class counts_parts {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& count) {
    if (text.until(any_of<' '>).empty())
      text.skip(1);
    else
      count(1);
    return decision::next;
  }
  bool finish(auto&) { return true; }
};

// Hands out a letter before it asks for the next one, so twice at a cut.
class hasty {
public:
  static constexpr std::size_t lookahead = 2;
  decision step(cursor& text, auto& letter) {
    letter(text[0]);
    if (!text.has(2) && !text.ended())
      return decision::need_more;
    text.skip(1);
    return decision::next;
  }
  bool finish(auto&) { return true; }
};

// Loses its last word when the text ends without a space.
class forgets_the_end {
public:
  static constexpr std::size_t lookahead = 1;
  decision step(cursor& text, auto& length) {
    if (const auto part = text.until(any_of<' '>); !part.empty()) {
      length_ += part.size();
      return decision::next;
    }
    text.skip(1);
    length(length_);
    length_ = 0;
    return decision::next;
  }
  bool finish(auto&) { return length_ == 0; }

private:
  std::size_t length_ = 0;
};

} // namespace

TEST_CASE("parse: the kinds of bytes hold exactly theirs, one at a time and sixteen at once") {
  for (unsigned c = 0; c < 256; ++c) {
    const auto byte = static_cast<unsigned char>(c);
    CHECK_EQ(parse::not_digit_kind::test(byte), c < '0' || c > '9');
    CHECK_EQ((parse::any_of_kind<'\n', '\xff'>::test(byte)), c == '\n' || c == 0xff);
    for (const std::size_t at : {std::size_t{0}, std::size_t{15}, std::size_t{17}}) {
      std::string digits(20, '7'), letters(20, 'x');
      digits[at] = letters[at] = static_cast<char>(byte);
      const auto found = [&](auto kind, const std::string& text) {
        return static_cast<std::size_t>(
            parse::find<decltype(kind)>(text.data(), text.data() + text.size()) - text.data());
      };
      CHECK_EQ(found(parse::not_digit_kind{}, digits), c < '0' || c > '9' ? at : 20);
      CHECK_EQ(found(parse::any_of_kind<'\n', '\xff'>{}, letters),
               c == '\n' || c == 0xff ? at : 20);
    }
  }
}

TEST_CASE("parse: a step parser reads a text as the kernel and the rule do, at every two cuts") {
  std::size_t wrong = 0;
  for (std::size_t length = 0, count = 1; length <= 5; ++length, count *= 5)
    for (std::size_t number = 0; number < count; ++number) {
      std::string text(length, '\0');
      std::size_t rest = number;
      for (char& c : text) {
        c = "!abcx"[rest % 5];
        rest /= 5;
      }
      const std::string_view all = text;
      const auto expected = parse::testing::without_codes(text);
      for (std::size_t a = 0; a <= length; ++a)
        for (std::size_t b = a; b <= length; ++b) {
          const std::span<const char> parts[] = {all.substr(0, a), all.substr(a, b - a),
                                                 all.substr(b)};
          wrong += !(parse::testing::parse_codes(parts) == expected);
        }
    }
  CHECK_EQ(wrong, std::size_t{0});
}

TEST_CASE("parse: a part lies in the caller's piece, and ends where the piece does") {
  const std::string first = "12:hello,", second = " world3:abc";
  const pieces both{first, second};
  std::vector<std::span<const char>> parts;
  const auto add = [&](std::span<const char> part) { parts.push_back(part); };
  parse::position at;
  CHECK(parse::run(counted{}, both, add, at) == status::done);
  REQUIRE(parts.size() == 2);
  CHECK(parts[0].data() == first.data() + 3);
  CHECK_EQ(parts[0].size(), std::size_t{6});
  CHECK(parts[1].data() == second.data());
  CHECK_EQ(parts[1].size(), std::size_t{6});
  CHECK_EQ(at.buffer, std::size_t{1});
  CHECK_EQ(at.offset, std::size_t{6});
}

TEST_CASE("parse: a part found while bytes are joined over a cut is in the piece too") {
  // The '!' asks for four bytes, which lie in three pieces; it is no code, and the bytes
  // behind it are handed out where they lie.
  const std::string a = "x!", b = "q", c = "rs";
  const pieces all{a, {}, b, c};
  std::vector<std::span<const char>> parts;
  const auto add = [&](std::span<const char> part) { parts.push_back(part); };
  CHECK(parse::run(code_parser{}, all, add) == status::done);
  REQUIRE(parts.size() == 4);
  CHECK(parts[1].data() == a.data() + 1);
  CHECK(parts[2].data() == b.data());
  CHECK(parts[3].data() == c.data());

  // Here the part itself is longer than its piece, among the bytes put together.
  const std::string d = "a", e = "bcd";
  const pieces cut{d, e};
  parts.clear();
  CHECK(parse::run(looks_then_takes{}, cut, add) == status::done);
  REQUIRE(parts.size() >= 2);
  CHECK(parts[0].data() == d.data());
  CHECK_EQ(parts[0].size(), std::size_t{1});
  CHECK(parts[1].data() == e.data());
}

TEST_CASE("parse: run stops behind a message, and goes on there with more pieces") {
  std::vector<std::span<const char>> list{std::string_view("1:a2:b")};
  collector out;
  counted parser;
  parse::position at;
  CHECK(parse::run(parser, list, out, at) == status::done);
  CHECK_EQ(at.offset, std::size_t{3});
  CHECK(parse::run(parser, list, out, at) == status::need_more); // the text goes on
  list.push_back(std::string_view("c"));
  CHECK(parse::run(parser, list, out, at) == status::done);
  CHECK_EQ(out.text, "abc");
  CHECK(parse::run(parser, list, out, at, parse::input::ends) == status::need_more);
}

TEST_CASE("parse: a parser hears that the input has ended") {
  CHECK_EQ(said<slashes>("a/"), "[a][/][end]|done"); // and not a comment that begins
  CHECK_EQ(said<slashes>("a/b"), "[a][/][b][end]|done");
  CHECK_EQ(said<slashes>("a//b"), "[a]|done");
  CHECK_EQ(said<slashes>("a/x"), "[a][/]|cut off"); // `finish` is not asked
  CHECK_EQ(said<slashes>(""), "[end]|done");
  CHECK_EQ(said<counted>("5:abc"), "abc|cut off");
  CHECK_EQ(said<counted>("5:"), "|cut off");
}

TEST_CASE("parse: a parser hears the end with all the bytes that are left, over a cut too") {
  collector out;
  const std::span<const char> list[] = {std::string_view("a"), std::string_view("b")};
  CHECK(parse::run(threes{}, list, out) == status::done);
  CHECK_EQ(out.text, "<ab>");
}

TEST_CASE("parse: a parser may think before each byte of a long text") {
  collector out;
  CHECK(parse::run(thinker{}, std::string(200, 'x'), out) == status::done);
  CHECK_EQ(out.text.size(), std::size_t{200});
}

TEST_CASE("parse: a feeder gives the last message that only the end completes") {
  std::vector<int> got;
  const auto add = [&](int number) { got.push_back(number); };
  parse::feeder<numbers> feeder;
  for (const std::string_view text : {"1,2", "3", ",45"}) {
    std::span<const char> piece = text;
    CHECK(feeder.feed(piece, add) == status::need_more);
  }
  CHECK_EQ(got.size(), std::size_t{2});
  CHECK(feeder.finish(add) == status::done);
  CHECK(got == (std::vector<int>{1, 23, 45}));
  CHECK(feeder.finish(add) == status::done); // nothing came since
  CHECK_EQ(got.size(), std::size_t{3});
}

TEST_CASE("parse: a feeder says at the end whether a message was cut off") {
  collector out;
  parse::feeder<counted> feeder;
  CHECK(feeder.finish(out) == status::done); // nothing came at all
  std::span<const char> piece = std::string_view("1:a");
  CHECK(feeder.feed(piece, out) == status::done);
  CHECK(feeder.feed(piece, out) == status::need_more); // an empty rest begins nothing
  CHECK(feeder.finish(out) == status::done);           // between two messages
  piece = std::string_view("2");
  CHECK(feeder.feed(piece, out) == status::need_more);
  CHECK(feeder.finish(out) == status::need_more);
  piece = std::string_view(":ab");
  CHECK(feeder.feed(piece, out) == status::failed); // after the end nothing is read
  CHECK_EQ(piece.size(), std::size_t{3});
  CHECK(feeder.finish(out) == status::failed);
  CHECK_EQ(out.text, "a");
}

TEST_CASE("parse: bytes that waited are decided at the end, one message in each call") {
  collector out;
  parse::feeder<slashes> feeder;
  std::span<const char> piece = std::string_view("a/");
  CHECK(feeder.feed(piece, out) == status::need_more);
  CHECK_EQ(feeder.undecided(), std::size_t{1});
  CHECK(feeder.finish(out) == status::done);
  CHECK_EQ(out.text, "[a][/][end]");
  CHECK_EQ(feeder.undecided(), std::size_t{0});
}

TEST_CASE("parse: a feeder of a step parser fails for good after a refusal or a throw") {
  struct full {};
  parse::feeder<counted> refused, thrown;
  std::span<const char> piece = std::string_view("1:a:");
  collector out;
  CHECK(refused.feed(piece, out) == status::done);
  CHECK(refused.feed(piece, out) == status::failed);
  piece = std::string_view("1:b");
  CHECK(refused.feed(piece, out) == status::failed);
  bool caught = false;
  try {
    (void)thrown.feed(piece, [](std::span<const char>) { throw full{}; });
  } catch (const full&) {
    caught = true;
  }
  CHECK(caught);
  CHECK(thrown.feed(piece, out) == status::failed);
  CHECK_EQ(out.text, "a");
}

TEST_CASE("parse: each rule that a parser breaks is a panic") {
  CHECK(!breaks<rule::none>());
  CHECK(breaks<rule::index>());
  CHECK(breaks<rule::skip>());
  CHECK(breaks<rule::lookahead>());
  CHECK(breaks<rule::skip_twice>());
  CHECK(breaks<rule::until_after>());
  CHECK(breaks<rule::up_to_after>());
  CHECK(breaks<rule::index_after>());
  CHECK(breaks<rule::has_after>());
  CHECK(breaks<rule::need_more>());
  CHECK(breaks<rule::taken_more>());
  CHECK(breaks<rule::stuck>());
}

TEST_CASE("parse: a message of no bytes, which a feeder would give for ever, is a panic") {
  const auto feed = [](std::string_view text) {
    collector out;
    parse::feeder<until_bar> feeder;
    std::span<const char> piece = text;
    CHECK(feeder.feed(piece, out) == status::done);
    CHECK_EQ(piece.size(), std::size_t{2}); // the '|' is not part of the message
  };
  CHECK(!panics([&] { feed("a|b"); }));
  CHECK(panics([&] { feed("|b"); }));
}

TEST_CASE("parse: a word takes parts up to its size and no more") {
  parse::word<4> word;
  CHECK(word.empty());
  CHECK(word.add(std::string_view("ab")));
  CHECK(!word.add(std::string_view("cde")));
  CHECK_EQ(word.view(), std::string_view("ab")); // as it was
  CHECK(word.add(std::string_view("cd")));
  CHECK(!word.add(std::string_view("e")));
  CHECK(word.add({}));
  CHECK_EQ(std::string_view(word), std::string_view("abcd"));
  word.clear();
  CHECK_EQ(word.size(), std::size_t{0});
}

TEST_CASE("parse: check_parser passes parsers that are the same at every cut and every end") {
  CHECK(!parse::testing::check_parser<code_parser>("x!abcy!!z!a"));
  CHECK(!parse::testing::check_parser<counted>("3:abc0:12:hello, world1:x"));
  CHECK(!parse::testing::check_parser<slashes>("a/b//xy//c/x/"));
  CHECK(!parse::testing::check_parser<numbers>("1,23,456,7890"));
  CHECK(!parse::testing::check_parser<numbers>(std::string(150, '1'))); // a refusal
}

TEST_CASE("parse: check_parser finds a parser that depends on the cuts") {
  const auto parts = parse::testing::check_parser<counts_parts>("a bcd");
  REQUIRE(parts.has_value());
  CHECK_EQ(parts->end, std::size_t{4}); // "a bc": the first word that a cut goes through
  CHECK(parts->cut == std::optional<std::size_t>{3});
  const auto twice = parse::testing::check_parser<hasty>("ab");
  REQUIRE(twice.has_value());
  CHECK_EQ(twice->end, std::size_t{1});
  CHECK(twice->cut.has_value());
}

TEST_CASE("parse: check_parser passes a parser that says it was cut off, and run says so") {
  CHECK(!parse::testing::check_parser<forgets_the_end>("ab cd"));
  CHECK(parse::run(forgets_the_end{}, "ab cd", [](std::size_t) {}) == status::need_more);
}

TEST_CASE("parse: check_parser reads a long text at every cut, and its early ends by bytes") {
  std::string text(120, ' ');
  CHECK(!parse::testing::check_parser<counts_parts>(text));
  text += "ab";
  const auto wrong = parse::testing::check_parser<counts_parts>(text);
  REQUIRE(wrong.has_value());
  CHECK_EQ(wrong->end, text.size());
  CHECK(wrong->cut == std::optional<std::size_t>{121});
  text.insert(0, "ab");
  const auto early = parse::testing::check_parser<counts_parts>(text);
  REQUIRE(early.has_value());
  CHECK_EQ(early->end, std::size_t{2});
  CHECK(!early->cut);
}
