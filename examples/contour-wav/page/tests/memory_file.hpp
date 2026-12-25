// A visitor's file and the browser's Blob in memory, for visitor_test.cpp and visitor_fuzz.cpp.
#pragma once
#include "../visitor.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>
#include <vtr/core/panic.hpp>

namespace wav_app {
// The bytes belong to the test. The read number `fails_at`, from 0, and each after it fail.
struct memory_file {
  std::span<const std::byte> bytes;
  std::size_t* reads;
  std::size_t fails_at = SIZE_MAX;
  bool read(std::uint64_t at, std::span<std::byte> into) const noexcept {
    // A page would answer what is beyond the file with "cannot be read", which is not so.
    VTR_ASSERT(!into.empty() && at <= bytes.size() && into.size() <= bytes.size() - at);
    if ((*reads)++ >= fails_at)
      return false;
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), into.size(), into.begin());
    return true;
  }
};
// Takes `room` bytes.
struct memory_result {
  std::vector<std::byte> bytes{};
  std::size_t room = SIZE_MAX;
  std::expected<std::size_t, int> write(std::span<const std::byte> more) {
    if (more.size() > room - bytes.size())
      return std::unexpected(1);
    bytes.insert(bytes.end(), more.begin(), more.end());
    return more.size();
  }
};
} // namespace wav_app
