// check_splits: a kernel's result must not depend on how its input is cut into buffers.
//
//   auto bad = parse::testing::check_splits(input, [](parse::testing::buffers b) {
//     ... run a fresh parser over b (seam.hpp's run_segments) and return its result ...
//   });
//   CHECK(!bad); // or print bad->first, bad->second
//
// `run` is called with the whole input as one buffer, then with every two-way split (cut at
// each offset from 0 to the input's size, so empty buffers too), then, when the input is
// shorter than `three_way_below`, with every three-way split. Its results are compared with
// == against the whole input's. Each buffer is a heap copy of exactly its bytes, so a read
// past a buffer's end is a read outside an allocation, which AddressSanitizer reports.
#pragma once

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>

namespace vtr::parse::testing {

// A list of buffers, as run_segments takes it.
using buffers = std::span<const std::span<const char>>;

// The cuts of the first split whose result differed: at `first` and, for a three-way
// split, at `second` (otherwise none).
struct split {
  std::size_t first = 0;
  std::optional<std::size_t> second;
};

namespace detail {
// Up to three exact-size heap copies of parts of an input.
class cut_input {
public:
  cut_input(std::span<const char> input, std::span<const std::size_t> cuts) {
    std::size_t from = 0;
    for (std::size_t i = 0; i <= cuts.size(); ++i) {
      const std::size_t to = i < cuts.size() ? cuts[i] : input.size();
      copies_[i] = new char[to - from == 0 ? 1 : to - from];
      if (to != from)
        std::memcpy(copies_[i], input.data() + from, to - from);
      views_[i] = {copies_[i], to - from};
      from = to;
    }
    count_ = cuts.size() + 1;
  }
  cut_input(const cut_input&) = delete;
  cut_input& operator=(const cut_input&) = delete;
  ~cut_input() {
    for (std::size_t i = 0; i < count_; ++i)
      delete[] copies_[i];
  }
  [[nodiscard]] buffers list() const noexcept { return {views_, count_}; }

private:
  char* copies_[3] = {};
  std::span<const char> views_[3];
  std::size_t count_ = 0;
};
} // namespace detail

// The first split of `input` whose result differs from the whole input's, or none (this
// header's comment).
template <class Run>
std::optional<split> check_splits(std::span<const char> input, Run&& run,
                                  std::size_t three_way_below = 0) {
  const auto whole = [&] {
    const detail::cut_input one(input, {});
    return run(one.list());
  }();
  for (std::size_t a = 0; a <= input.size(); ++a) {
    const std::size_t cuts[] = {a};
    const detail::cut_input two(input, cuts);
    if (!(run(two.list()) == whole))
      return split{a, std::nullopt};
  }
  if (input.size() >= three_way_below)
    return std::nullopt;
  for (std::size_t a = 0; a <= input.size(); ++a)
    for (std::size_t b = a; b <= input.size(); ++b) {
      const std::size_t cuts[] = {a, b};
      const detail::cut_input three(input, cuts);
      if (!(run(three.list()) == whole))
        return split{a, b};
    }
  return std::nullopt;
}

} // namespace vtr::parse::testing
