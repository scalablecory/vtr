// Sources of chance for the tests of what draws from one. None says that it is predictable,
// so that the calls under test take them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

// Gives the bytes of `script`, then the same ones again, and says no from the draw `good` on.
struct scripted_source {
  std::vector<std::byte> script;
  std::size_t good = ~std::size_t{0};
  std::size_t draws = 0;     // calls so far
  std::size_t delivered = 0; // bytes so far

  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    const bool ok = draws++ < good;
    // A source that fails may have written a part.
    for (std::byte& b : out.first(ok ? out.size() : out.size() / 2))
      b = script[delivered++ % script.size()];
    return ok;
  }
};

// Counts up, so that each draw is another.
inline scripted_source counting_source() {
  scripted_source s;
  for (int i = 0; i < 251; ++i)
    s.script.push_back(static_cast<std::byte>(i + 1));
  return s;
}
