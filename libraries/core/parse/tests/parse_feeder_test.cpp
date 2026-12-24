// feeder (feeder.hpp): one piece at a time, over every cut, with messages that end inside the
// bytes it kept, refusals, throws, and a kernel that leaves more undecided than it may.
#include "../fuzz/code_kernel.hpp"
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/parse/feeder.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using parse::status;

namespace {

struct semicolon {
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) noexcept { return byte == ';'; }
};

// Messages that end with a ';', which it decides with the two bytes after it: "??" there
// refuses the message. So a message ends before bytes that it has looked at.
struct message_kernel {
  template <class It, class End, class Sink>
  status run(It& pos, End end, Sink& sink) {
    using namespace vtr::parse;
    while (!yield_now(pos)) {
      const It text = pos;
      pos = find<semicolon>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 3))
        return status::need_more;
      if (peek(pos, 1) == '?' && peek(pos, 2) == '?')
        return status::failed;
      ++pos;
      return status::done;
    }
    return status::yielded;
  }
};
using message_feeder = parse::feeder<message_kernel, 3>;

// Feeds `text` in pieces of `size` bytes, each in one buffer that is wiped after its turn, and
// writes down what comes: the messages, '|' where each ends, '!' at a refusal.
std::string fed(std::string_view text, std::size_t size) {
  std::string out;
  auto append = [&](std::span<const char> part) { out.append(part.data(), part.size()); };
  message_feeder feeder;
  std::string buffer;
  for (std::size_t from = 0; from < text.size(); from += size) {
    buffer = text.substr(from, size);
    std::span<const char> piece = buffer;
    status s;
    while ((s = feeder.feed(piece, append)) == status::done)
      out += '|';
    if (s == status::failed)
      return out + '!';
    CHECK(piece.empty());
    buffer.assign(size, '#');
  }
  return out;
}

} // namespace

TEST_CASE("parse: a feeder gives each message once, however small the pieces are") {
  for (std::size_t size = 1; size <= 16; ++size) {
    CHECK_EQ(fed("one;two;;three;xy", size), std::string("one|two||three|xy"));
    CHECK_EQ(fed("one;two;??three;xy", size), std::string("one|two!"));
  }
}

TEST_CASE("parse: a feeder keeps the bytes after a message's end that it had looked at") {
  std::string got;
  auto append = [&](std::span<const char> part) { got.append(part.data(), part.size()); };
  message_feeder feeder;
  std::span<const char> piece = std::string_view("a;;");
  CHECK(feeder.feed(piece, append) == status::need_more); // a ';' needs two bytes after it
  CHECK_EQ(feeder.undecided(), std::size_t{2});
  piece = std::string_view(";");
  CHECK(feeder.feed(piece, append) == status::done); // the first ';', of the two kept
  CHECK_EQ(feeder.undecided(), std::size_t{1});
  CHECK_EQ(piece.size(), std::size_t{1});
  CHECK(feeder.feed(piece, append) == status::need_more);
  CHECK_EQ(feeder.undecided(), std::size_t{2});
  CHECK(piece.empty());
  CHECK_EQ(got, std::string("a"));
}

TEST_CASE("parse: a feeder over every two cuts keeps what the rule keeps") {
  const std::string_view text = "x!!!!abcy!!z!abc!a";
  const auto expected = parse::testing::without_codes(text);
  for (std::size_t a = 0; a <= text.size(); ++a)
    for (std::size_t b = a; b <= text.size(); ++b) {
      std::string got;
      auto append = [&](std::span<const char> part) { got.append(part.data(), part.size()); };
      parse::feeder<parse::testing::code_kernel, 4> feeder;
      for (const std::string& part : {std::string(text.substr(0, a)),
                                     std::string(text.substr(a, b - a)),
                                     std::string(text.substr(b))}) {
        std::span<const char> piece = part;
        CHECK(feeder.feed(piece, append) == status::need_more);
      }
      CHECK_EQ(got, expected.text);
      CHECK_EQ(feeder.undecided(), expected.undecided);
    }
}

TEST_CASE("parse: after a refusal a feeder reads and keeps nothing") {
  std::size_t calls = 0;
  auto count = [&](std::span<const char>) { ++calls; };
  message_feeder feeder;
  std::span<const char> piece = std::string_view("a;??");
  CHECK(feeder.feed(piece, count) == status::failed);
  const std::size_t before = calls;
  for (int i = 0; i < 3; ++i) {
    std::span<const char> more = std::string_view("more;more;");
    CHECK(feeder.feed(more, count) == status::failed);
    CHECK_EQ(more.size(), std::size_t{10});
  }
  CHECK_EQ(calls, before);
}

TEST_CASE("parse: a sink's exception goes through, and the feeder has failed") {
  struct full {};
  message_feeder feeder;
  std::span<const char> piece = std::string_view("text");
  bool thrown = false;
  try {
    (void)feeder.feed(piece, [](std::span<const char>) { throw full{}; });
  } catch (const full&) {
    thrown = true;
  }
  CHECK(thrown);
  CHECK(feeder.feed(piece, [](std::span<const char>) {}) == status::failed);
}

TEST_CASE("parse: a kernel that leaves its whole lookahead undecided panics") {
  const auto feed = [](std::size_t bytes) {
    // The kernel asks for four bytes, so up to three wait.
    parse::feeder<parse::testing::code_kernel, 3> feeder;
    const std::string text(bytes, '!');
    std::span<const char> piece = text;
    (void)feeder.feed(piece, [](std::span<const char>) {});
  };
  CHECK(!vtr::testing::panics([&] { feed(2); }));
  CHECK(vtr::testing::panics([&] { feed(3); }));
}
