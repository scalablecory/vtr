// check_parser: what a parser (step.hpp) says must not depend on how its text is cut, nor be
// lost when the text ends early.
//
//   CHECK(!vtr::parse::testing::check_parser<my_parser>(text)); // a good text, not too short
//
// It reads the text, and each part of it from the start as if the text ended there, in one
// piece: that is what is expected. Then it reads them in two pieces cut at every place, by a
// feeder and as a list, and in single bytes, and compares: what the parser handed out, where
// its messages ended, and how the text ended. A rule that the parser breaks on the way is a
// panic (step.hpp).
//
// It cannot say that the parser is right, only that it is the same everywhere: compare the
// whole text's result with one of your own too.
//
// The parser's sink here takes parts of the text (their characters are compared, not where
// one part ended), and numbers, characters and enumerators, one or several in a call. For a
// parser that hands out anything else, give a second argument, `make`: a function that takes
// a std::string& and returns the sink, which writes down there what it gets.
//
// It costs about the third power of the text's length up to 100 bytes. Of a longer text, the
// early ends are read in one piece and in single bytes only, which costs the second power.
#pragma once

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/step.hpp>
#include <vtr/parse/testing/check_splits.hpp>

namespace vtr::parse::testing {

// A way of cutting that changed what the parser said: the text's first `end` bytes, cut at
// `cut`, or into single bytes when there is no `cut`.
struct wrong_cut {
  std::size_t end = 0;
  std::optional<std::size_t> cut;
};

// The sink that check_parser gives a parser: writes down what it gets.
class written_down {
public:
  explicit written_down(std::string& out) : out_(&out) {}
  void operator()(std::span<const char> part) { out_->append(part.data(), part.size()); }
  template <class... Values>
    requires(sizeof...(Values) > 0 &&
             ((std::is_arithmetic_v<Values> || std::is_enum_v<Values>) && ...))
  void operator()(Values... values) {
    *out_ += '(';
    (add(values), ...);
    *out_ += ')';
  }

private:
  template <class Value>
  void add(Value value) {
    char bytes[sizeof value];
    std::memcpy(bytes, &value, sizeof value);
    out_->append(bytes, sizeof value);
  }

  std::string* out_;
};

namespace detail {

// Everything that a new Parser says, fed one piece after another.
template <class Parser, class Make>
class listener {
public:
  explicit listener(Make& make) : sink_(make(said_)) {}
  listener(const listener&) = delete;
  listener& operator=(const listener&) = delete;

  void feed(std::span<const char> piece) {
    if (failed_)
      return;
    status s;
    do {
      between_ = between_ && piece.empty();
      s = feeder_.feed(piece, sink_);
      note(s);
    } while (s == status::done);
  }
  // The input ends here; what the parser said.
  const std::string& all() {
    while (!failed_ && !(between_ && feeder_.undecided() == 0)) {
      const status s = feeder_.finish(sink_);
      note(s);
      if (s == status::need_more) {
        said_ += "[cut off]";
        break;
      }
    }
    return said_;
  }

private:
  void note(status s) {
    if (s == status::done)
      said_ += "[done]";
    if (s == status::failed)
      said_ += "[failed]";
    between_ = between_ || s == status::done;
    failed_ = s == status::failed;
  }

  std::string said_;
  decltype(std::declval<Make&>()(std::declval<std::string&>())) sink_;
  feeder<Parser> feeder_;
  bool between_ = true; // no byte came since the last message ended
  bool failed_ = false;
};

// The same of a list of pieces that lie there together.
template <class Parser, class Make>
std::string listed(buffers pieces, Make& make) {
  std::string out;
  auto sink = make(out);
  Parser parser;
  position at;
  const auto left = [&] {
    std::size_t bytes = 0;
    for (std::size_t i = at.buffer; i < pieces.size(); ++i)
      bytes += pieces[i].size();
    return bytes - at.offset;
  };
  while (left() != 0) { // one message in each round
    const std::size_t before = left();
    const status s = run(parser, pieces, sink, at, input::ends);
    if (s != status::done)
      return out + (s == status::failed ? "[failed]" : "[cut off]");
    if (left() == before)
      return out + "[a message of no bytes]";
    out += "[done]";
  }
  return out;
}

} // namespace detail

// The first way of cutting `text` that a new Parser reads otherwise than in one piece, or
// none (this header's comment).
template <class Parser, class Make>
std::optional<wrong_cut> check_parser(std::string_view text, Make make) {
  constexpr std::size_t short_text = 100;
  using listener = detail::listener<Parser, Make>;
  for (std::size_t end = 0; end <= text.size(); ++end) {
    const std::string_view part = text.substr(0, end);
    const detail::cut_input one(part, {});
    listener at_once(make);
    at_once.feed(one.list()[0]);
    const std::string whole = at_once.all();
    if (text.size() <= short_text || end == text.size())
      for (std::size_t cut = 0; cut <= end; ++cut) {
        const std::size_t cuts[] = {cut};
        const detail::cut_input two(part, cuts);
        listener in_two(make);
        in_two.feed(two.list()[0]);
        in_two.feed(two.list()[1]);
        if (in_two.all() != whole || detail::listed<Parser>(two.list(), make) != whole)
          return wrong_cut{end, cut};
      }
    listener by_byte(make);
    char byte = 0; // where the next one overwrites the last
    for (const char c : part) {
      byte = c;
      by_byte.feed({&byte, 1});
    }
    if (by_byte.all() != whole)
      return wrong_cut{end, std::nullopt};
  }
  return std::nullopt;
}
template <class Parser>
std::optional<wrong_cut> check_parser(std::string_view text) {
  return check_parser<Parser>(text, [](std::string& out) { return written_down(out); });
}

} // namespace vtr::parse::testing
