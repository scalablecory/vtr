// A fixed-size secret (a private key, a shared secret) whose bytes are wiped when the
// object dies (decision 0045). Copyable, because protocols copy keys into their state;
// each copy wipes itself. Compare secrets with crypto::equal, never with ==.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vtr/crypto/bytes.hpp>

namespace vtr::crypto {

template <std::size_t N>
class secret {
public:
  static constexpr std::size_t size_bytes = N;

  secret() noexcept = default;
  explicit secret(std::span<const std::byte, N> b) noexcept {
    std::copy(b.begin(), b.end(), bytes_.begin());
  }
  secret(const secret&) noexcept = default;
  secret& operator=(const secret&) noexcept = default;
  ~secret() { wipe(bytes_); }

  [[nodiscard]] std::span<const std::byte, N> view() const noexcept { return bytes_; }
  [[nodiscard]] std::span<std::byte, N> view() noexcept { return bytes_; }
  [[nodiscard]] const std::byte* data() const noexcept { return bytes_.data(); }
  [[nodiscard]] std::byte* data() noexcept { return bytes_.data(); }
  [[nodiscard]] static constexpr std::size_t size() noexcept { return N; }

private:
  std::array<std::byte, N> bytes_{};
};

} // namespace vtr::crypto
