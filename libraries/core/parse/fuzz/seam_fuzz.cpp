// Fuzzes run_segments and the seam iterator with a kernel that looks four bytes ahead
// (code_kernel.hpp). The input holds its own cuts: a byte whose value modulo 32 is their
// number, a byte for the length of each buffer but the last (modulo 16, so short and empty
// buffers are common), then the text, whose rest is the last buffer. Each buffer is a heap
// copy of exactly its bytes. The text kept and the bytes left undecided must be those of the
// rule over the whole text, with all buffers at once, with one more at each call, and through
// a feeder that sees one buffer at a time. The same for the parser with a `step`
// (code_parser.hpp), and there the end of the text too.
#include "code_kernel.hpp"
#include "code_parser.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/parse/feeder.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::parse;
  if (size == 0 || size > 4096)
    return 0;
  const std::size_t cuts = std::min<std::size_t>(data[0] % 32, size - 1);
  const std::uint8_t* const lengths = data + 1;
  const std::string_view text(reinterpret_cast<const char*>(data) + 1 + cuts, size - 1 - cuts);

  std::vector<std::unique_ptr<char[]>> copies;
  std::vector<std::span<const char>> buffers;
  std::size_t from = 0;
  for (std::size_t i = 0; i <= cuts; ++i) {
    const std::size_t left = text.size() - from;
    const std::size_t length = i < cuts ? std::min<std::size_t>(lengths[i] % 16, left) : left;
    copies.push_back(std::make_unique<char[]>(length));
    std::copy_n(text.data() + from, length, copies.back().get());
    buffers.emplace_back(copies.back().get(), length);
    from += length;
  }

  const testing::kept expected = testing::without_codes(text);
  if (!(testing::run_codes(buffers) == expected))
    __builtin_trap();

  std::string kept;
  auto append = [&](std::span<const char> piece) { kept.append(piece.data(), piece.size()); };
  testing::code_kernel kernel;
  position at;
  for (std::size_t count = 1; count <= buffers.size(); ++count)
    if (run_segments(kernel, std::span(buffers).first(count), append, at) != status::need_more)
      __builtin_trap();
  if (kept != expected.text)
    __builtin_trap();

  std::string fed;
  auto add = [&](std::span<const char> piece) { fed.append(piece.data(), piece.size()); };
  feeder<testing::code_kernel, 4> one_at_a_time;
  for (std::span<const char> piece : buffers)
    if (one_at_a_time.feed(piece, add) != status::need_more)
      __builtin_trap();
  if (fed != expected.text || one_at_a_time.undecided() != expected.undecided)
    __builtin_trap();

  // The same format as a parser with a `step`: what it keeps while the text may go on, and
  // the rest, which it keeps too, once the text has ended.
  if (!(testing::parse_codes(buffers) == expected))
    __builtin_trap();
  const std::string to_the_end =
      expected.text + std::string(text.substr(text.size() - expected.undecided));
  std::string whole;
  if (run(testing::code_parser{}, buffers,
          [&](std::span<const char> part) { whole.append(part.data(), part.size()); }) !=
          status::done ||
      whole != to_the_end)
    __builtin_trap();
  std::string stepped;
  auto put = [&](std::span<const char> part) { stepped.append(part.data(), part.size()); };
  feeder<testing::code_parser> steps;
  for (std::span<const char> piece : buffers)
    if (steps.feed(piece, put) != status::need_more)
      __builtin_trap();
  if (stepped != expected.text || steps.undecided() != expected.undecided ||
      steps.finish(put) != status::done || stepped != to_the_end)
    __builtin_trap();
  return 0;
}
