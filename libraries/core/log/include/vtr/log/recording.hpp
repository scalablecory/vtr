// A recording sink: keeps copies of the last `N` records it was given, for tests and for a
// composition's simulated twin, which checks what its host logged. A record is a value
// (vtr/log/record.hpp), so a copy stays readable after the ring slot it came from is reused.
// Fixed storage, N records of 192 bytes; nothing allocates.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>

namespace vtr::log {

// A writing sink that keeps the last N records (the header comment).
template <std::size_t N = 64>
class recording_sink {
  static_assert(N >= 1);

public:
  void write(const record& rec) noexcept {
    kept_[total_ % N] = rec;
    ++total_;
  }

  // Records kept: min(total(), N).
  [[nodiscard]] std::size_t size() const noexcept { return total_ < N ? total_ : N; }
  // Records written since construction or clear().
  [[nodiscard]] std::uint64_t total() const noexcept { return total_; }
  // The i-th kept record, oldest first (i below size()).
  [[nodiscard]] const record& operator[](std::size_t i) const noexcept {
    VTR_ASSERT(i < size());
    const std::uint64_t first = total_ - size();
    return kept_[(first + i) % N];
  }
  // The index-th kept record's message, formatted into `buf` (vtr/log/text.hpp).
  [[nodiscard]] std::string_view message(std::size_t index, std::span<char> buf) const noexcept {
    return format_message((*this)[index], buf);
  }
  void clear() noexcept { total_ = 0; }

private:
  record kept_[N];
  std::uint64_t total_ = 0;
};

} // namespace vtr::log
