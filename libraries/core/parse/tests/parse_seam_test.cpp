// The kernel vocabulary (kernel.hpp), the seam iterator and run_segments (seam.hpp), and
// check_splits, on a small kernel: lines ended by CR LF, lookahead 2 (testing/lines.hpp).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/check_splits.hpp>
#include <vtr/parse/testing/lines.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using parse::testing::line_kernel;

namespace {

// Collects lines from pieces.
struct line_sink {
  std::vector<std::string> lines{std::string()};
  std::size_t pieces = 0;
  void piece(std::span<const char> bytes) {
    lines.back().append(bytes.data(), bytes.size());
    ++pieces;
  }
  void line_end() { lines.emplace_back(); }
};

struct line_result {
  parse::status status;
  std::vector<std::string> lines;
  bool operator==(const line_result&) const = default;
};

line_result lines_of(parse::testing::buffers buffers, std::size_t limit = SIZE_MAX) {
  line_kernel kernel{.limit = limit};
  line_sink sink;
  parse::position at;
  const parse::status s = parse::run_segments(kernel, buffers, sink, at);
  return {s, sink.lines};
}

} // namespace

TEST_CASE("parse: the vector scans find what the byte loop finds, at every length and offset") {
  std::string text(80, 'a');
  for (std::size_t length = 0; length <= 40; ++length)
    for (std::size_t offset = 0; offset < 16; ++offset)
      for (const unsigned char stop : {'\r', '\n', '\x01', '\x7f', ' ', '\x80', '\t'}) {
        for (std::size_t at = 0; at <= length; ++at) {
          std::string t(text);
          if (at < length)
            t[offset + at] = static_cast<char>(stop);
          const char* first = t.data() + offset;
          const char* last = first + length;
          const auto expect = [&](auto test) {
            const char* p = first;
            while (p != last && !test(static_cast<unsigned char>(*p)))
              ++p;
            return p;
          };
          CHECK(parse::find<parse::not_field_value>(first, last) ==
                expect(parse::not_field_value::test));
          CHECK(parse::find<parse::not_visible>(first, last) == expect(parse::not_visible::test));
        }
      }
}

TEST_CASE("parse: the byte classes hold exactly the bytes RFC 9110 excludes") {
  for (unsigned c = 0; c < 256; ++c) {
    const bool control = c < 0x20 || c == 0x7f;
    CHECK_EQ(parse::not_field_value::test(static_cast<unsigned char>(c)), control && c != '\t');
    CHECK_EQ(parse::not_visible::test(static_cast<unsigned char>(c)), c <= 0x20 || c >= 0x7f);
  }
}

TEST_CASE("parse: the seam iterator crosses empty buffers, counts, and says when it crossed") {
  const std::span<const char> buffers[] = {std::string_view("ab"), {}, std::string_view("c"), {},
                                           std::string_view("de"), {}};
  parse::seam_iterator it(buffers, 0, buffers[0].data() + 1);
  CHECK(*it == 'b');
  CHECK_EQ(it.left(), std::size_t{4});
  CHECK_EQ(it.room(), std::size_t{1});
  CHECK(!parse::yield_now(it));
  CHECK(parse::available(it, parse::seam_end{}, 4));
  CHECK(!parse::available(it, parse::seam_end{}, 5));
  CHECK(parse::peek(it, 3) == 'e');
  const parse::seam_iterator from = it;
  ++it;
  CHECK(*it == 'c');
  CHECK_EQ(it.buffer(), std::size_t{2});
  CHECK(parse::yield_now(it));
  ++it;
  ++it;
  CHECK(*it == 'e');
  CHECK_EQ(parse::distance(from, it), std::size_t{3});
  CHECK_EQ(parse::distance(it, parse::seam_end{}), std::size_t{1});
  ++it;
  CHECK(it == parse::seam_end{});
  CHECK_EQ(it.buffer(), std::size_t{6});
  CHECK_EQ(it.room(), std::size_t{0});
  // Constructed at the end of a buffer, it stands at the next byte.
  const parse::seam_iterator at_end(buffers, 0, buffers[0].data() + 2);
  CHECK(*at_end == 'c');
}

TEST_CASE("parse: a span across a seam is a broken kernel's, and panics") {
  // Through a volatile pointer, so the compiler cannot see the precondition fail.
  std::span<const char> (*volatile span_of)(const parse::seam_iterator&,
                                            const parse::seam_iterator&) = parse::span_of;
  const std::span<const char> buffers[] = {std::string_view("ab"), std::string_view("cd")};
  const parse::seam_iterator first(buffers, 0, buffers[0].data());
  parse::seam_iterator in_first = first, past_seam = first;
  ++in_first;
  ++past_seam;
  ++past_seam;
  ++past_seam;
  using vtr::testing::panics;
  CHECK_EQ(span_of(first, in_first).size(), std::size_t{1});
  CHECK(!panics([&] { (void)span_of(first, first); }));
  CHECK(panics([&] { (void)span_of(first, past_seam); }));
}

TEST_CASE("parse: a kernel over a seam runs the seam iterator for the undecided bytes only") {
  const std::string_view text = "ab\r\ncd\r\nef";
  // Cut between CR and LF: one seam run, which decides the CR LF and yields.
  {
    const std::span<const char> buffers[] = {text.substr(0, 3), text.substr(3)};
    line_kernel kernel;
    line_sink sink;
    parse::position at;
    CHECK(parse::run_segments(kernel, buffers, sink, at) == parse::status::need_more);
    CHECK_EQ(kernel.seam_runs, std::size_t{1});
    CHECK_EQ(kernel.seam_bytes, std::size_t{2});
    CHECK_EQ(kernel.pointer_runs, std::size_t{2});
    CHECK(sink.lines == (std::vector<std::string>{"ab", "cd", "ef"}));
    CHECK_EQ(at.buffer, std::size_t{2});
  }
  // Cut between lines or inside one: pointers only.
  for (const std::size_t cut : {std::size_t{1}, std::size_t{4}, std::size_t{5}}) {
    const std::span<const char> buffers[] = {text.substr(0, cut), text.substr(cut)};
    line_kernel kernel;
    line_sink sink;
    parse::position at;
    CHECK(parse::run_segments(kernel, buffers, sink, at) == parse::status::need_more);
    CHECK_EQ(kernel.seam_runs, std::size_t{0});
    CHECK(sink.lines == (std::vector<std::string>{"ab", "cd", "ef"}));
  }
}

TEST_CASE("parse: run_segments stops where the kernel is done, or at the undecided bytes") {
  const std::string_view text = "ab\r\ncd\r\nef\r";
  const std::span<const char> buffers[] = {text.substr(0, 5), text.substr(5)};
  {
    line_kernel kernel{.limit = 2};
    line_sink sink;
    parse::position at;
    CHECK(parse::run_segments(kernel, buffers, sink, at) == parse::status::done);
    CHECK_EQ(at.buffer, std::size_t{1});
    CHECK_EQ(at.offset, std::size_t{3}); // just past the second CR LF
  }
  line_kernel kernel;
  line_sink sink;
  parse::position at;
  CHECK(parse::run_segments(kernel, buffers, sink, at) == parse::status::need_more);
  CHECK_EQ(at.buffer, std::size_t{1});
  CHECK_EQ(at.offset, std::size_t{5}); // at the last CR, which waits for its next byte
  // Called again with one more buffer, it resumes there.
  const std::span<const char> more[] = {buffers[0], buffers[1], std::string_view("\n")};
  CHECK(parse::run_segments(kernel, more, sink, at) == parse::status::need_more);
  CHECK(sink.lines == (std::vector<std::string>{"ab", "cd", "ef", ""}));
  CHECK_EQ(at.buffer, std::size_t{3});
}

TEST_CASE("parse: check_splits passes a kernel whose result does not depend on the cuts") {
  const std::string_view text = "a\rb\r\n\r\r\ncd\r";
  CHECK(!parse::testing::check_splits(
      text, [](parse::testing::buffers b) { return lines_of(b); }, 64));
}

TEST_CASE("parse: check_splits reports the first split a kernel gets wrong") {
  // A wrong wrapper: every buffer's end is taken as a line's end.
  const auto wrong = [](parse::testing::buffers buffers) {
    line_result all{parse::status::need_more, {}};
    for (const std::span<const char> b : buffers) {
      const std::span<const char> one[] = {b};
      const line_result r = lines_of(one);
      all.lines.insert(all.lines.end(), r.lines.begin(), r.lines.end());
    }
    return all;
  };
  const auto bad = parse::testing::check_splits("ab\r\ncd", wrong);
  REQUIRE(bad.has_value());
  CHECK_EQ(bad->first, std::size_t{0});
  CHECK(!bad->second);
  // Two-way splits that all agree, then a three-way one that does not.
  const auto three = [](parse::testing::buffers buffers) { return buffers.size() == 3; };
  const auto split3 = parse::testing::check_splits("xy", three, 8);
  REQUIRE(split3.has_value());
  CHECK(split3->second.has_value());
}
