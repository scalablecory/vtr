// Every way to cut an input into buffers, on a kernel that looks further ahead than a CR
// LF does (fuzz/code_kernel.hpp).
#include "../fuzz/code_kernel.hpp"
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/check_splits.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using parse::testing::run_codes;
using parse::testing::without_codes;

namespace {

// The texts of `length` bytes over the code's bytes and one other, one per number.
std::string text_of(std::size_t number, std::size_t length) {
  std::string text(length, '\0');
  for (char& c : text) {
    c = "!abcx"[number % 5];
    number /= 5;
  }
  return text;
}

} // namespace

TEST_CASE("parse: a kernel that looks four bytes ahead reads a text the same at every cut") {
  for (const std::string_view text :
       {"x!abcy", "x!!!!abcy!!z____", "x!q____", "!!!!!!!!", "!ab!abc!abcabc", "!abc!abc!a"}) {
    const std::span<const char> one[] = {text};
    CHECK(run_codes(one) == without_codes(text));
    const auto bad = parse::testing::check_splits(
        text, [](parse::testing::buffers b) { return run_codes(b); }, 64);
    CHECK(!bad);
  }
}

TEST_CASE("parse: each short text over the code's bytes, at every two cuts") {
  std::size_t wrong = 0;
  for (std::size_t length = 0, count = 1; length <= 5; ++length, count *= 5)
    for (std::size_t number = 0; number < count; ++number) {
      const std::string text = text_of(number, length);
      const std::string_view all = text;
      const auto expected = without_codes(text);
      for (std::size_t a = 0; a <= length; ++a)
        for (std::size_t b = a; b <= length; ++b) {
          const std::span<const char> parts[] = {all.substr(0, a), all.substr(a, b - a),
                                                 all.substr(b)};
          wrong += !(run_codes(parts) == expected);
        }
    }
  CHECK_EQ(wrong, std::size_t{0});
}

TEST_CASE("parse: one byte in each buffer, with empty buffers between them or without") {
  std::size_t wrong = 0;
  for (std::size_t number = 0; number < 78'125; ++number) {
    const std::string text = text_of(number, 7);
    const std::string_view all = text;
    const auto expected = without_codes(text);
    std::vector<std::span<const char>> bytes, sparse(2);
    for (std::size_t i = 0; i < all.size(); ++i) {
      bytes.emplace_back(all.substr(i, 1));
      sparse.emplace_back(all.substr(i, 1));
      sparse.resize(sparse.size() + i % 3);
    }
    wrong += !(run_codes(bytes) == expected);
    wrong += !(run_codes(sparse) == expected);
  }
  CHECK_EQ(wrong, std::size_t{0});
}

TEST_CASE("parse: buffers that arrive one at a time give what they give together") {
  const std::string_view text = "x!!!!abcy!!z!abc!a";
  const auto expected = without_codes(text);
  for (std::size_t size = 1; size <= text.size(); ++size) {
    std::vector<std::span<const char>> buffers;
    std::string kept;
    auto append = [&](std::span<const char> piece) { kept.append(piece.data(), piece.size()); };
    parse::testing::code_kernel kernel;
    parse::position at;
    for (std::size_t from = 0; from < text.size(); from += size) {
      buffers.emplace_back(text.substr(from, size));
      CHECK(parse::run_segments(kernel, buffers, append, at) == parse::status::need_more);
    }
    CHECK_EQ(kept, expected.text);
  }
}

TEST_CASE("parse: a lookahead of four costs three runs over the seam iterator, not the text") {
  const std::string text(100, '!'); // no byte begins a code, and each is a decision
  const std::string_view all = text;
  const std::span<const char> buffers[] = {all.substr(0, 50), all.substr(50)};
  std::size_t kept = 0;
  auto count = [&](std::span<const char> piece) { kept += piece.size(); };
  parse::testing::code_kernel kernel;
  parse::position at;
  CHECK(parse::run_segments(kernel, buffers, count, at) == parse::status::need_more);
  CHECK_EQ(kept, std::size_t{97});
  // One for each of the first buffer's last three bytes, and one that finds the text's last
  // three bytes undecided.
  CHECK_EQ(kernel.seam_runs, std::size_t{4});
}

TEST_CASE("parse: the seam iterator yields as soon as it has moved, in the same buffer too") {
  const std::span<const char> buffers[] = {std::string_view("abc"), std::string_view("d")};
  parse::seam_iterator it(buffers, 0, buffers[0].data());
  CHECK(!parse::yield_now(it));
  ++it;
  CHECK_EQ(it.buffer(), std::size_t{0});
  CHECK(parse::yield_now(it));
}
