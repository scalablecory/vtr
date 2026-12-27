// What the tests of the calls in one line share: a runner that tells what a task threw.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/testing/thrown.hpp>

namespace block_tests {

using vtr::io::testing::thrown;

// How a task ended: `kind` and `code` of what it threw.
struct ending {
  bool ended = false;
  thrown kind = thrown::none;
  vtr::errc code{};
  [[nodiscard]] bool good() const { return ended && kind == thrown::none; }
  [[nodiscard]] bool threw(thrown what, vtr::errc why) const {
    return ended && kind == what && code == why;
  }
};

inline vtr::task<void> watched(vtr::task<void> work, ending& out) {
  try {
    co_await std::move(work);
  } catch (const vtr::failure& e) {
    out.kind = vtr::io::testing::kind_of(e);
    out.code = e.code();
  }
  out.ended = true;
}

// Runs `work` for as long as `disk` has something to answer.
template <class D>
ending run(D& disk, vtr::task<void> work) {
  ending out;
  vtr::start_detached(watched(std::move(work), out));
  while (disk.poll()) {
  }
  return out;
}

// Bytes of which no two blocks are the same.
inline std::vector<std::byte> pattern(std::size_t bytes, unsigned seed = 1) {
  std::vector<std::byte> out(bytes);
  std::uint32_t state = seed * 2654435761u + 1;
  for (std::byte& b : out) {
    state = state * 1664525u + 1013904223u;
    b = static_cast<std::byte>(state >> 24);
  }
  return out;
}

} // namespace block_tests
