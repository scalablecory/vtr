// Memory for a secret: it is erased when it goes.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace vtr::secrets {

namespace detail {
// Zeros that the compiler may not leave out, though nobody reads them. Its own, so that a program
// that only keeps a file links no cryptography.
[[gnu::noinline]] inline void erase(std::span<std::byte> what) noexcept {
  for (std::byte& one : what)
    *static_cast<volatile std::byte*>(&one) = std::byte{};
}
} // namespace detail

// The bytes of a secret, of a size that is fixed when they are made. A contiguous range of
// std::byte, so it goes where a std::span<const std::byte> is asked for. It moves, and is not
// copied by accident; what a program copies out of it is not erased.
class bytes {
public:
  bytes() noexcept = default;
  explicit bytes(std::size_t size) : all_(size) {}
  explicit bytes(std::span<const std::byte> from) : all_(from.begin(), from.end()) {}
  bytes(bytes&& other) noexcept : all_(std::exchange(other.all_, {})) {}
  bytes& operator=(bytes&& other) noexcept {
    if (this != &other) {
      detail::erase(all_);
      all_ = std::exchange(other.all_, {});
    }
    return *this;
  }
  bytes(const bytes&) = delete;
  bytes& operator=(const bytes&) = delete;
  ~bytes() { detail::erase(all_); }

  // The same bytes in other memory of `size`, cut or with zeros behind them.
  [[nodiscard]] bytes resized(std::size_t size) const {
    bytes out(size);
    std::copy_n(all_.begin(), std::min(size, all_.size()), out.all_.begin());
    return out;
  }

  [[nodiscard]] std::byte* data() noexcept { return all_.data(); }
  [[nodiscard]] const std::byte* data() const noexcept { return all_.data(); }
  [[nodiscard]] std::size_t size() const noexcept { return all_.size(); }
  [[nodiscard]] bool empty() const noexcept { return all_.empty(); }
  [[nodiscard]] std::byte* begin() noexcept { return all_.data(); }
  [[nodiscard]] std::byte* end() noexcept { return all_.data() + all_.size(); }
  [[nodiscard]] const std::byte* begin() const noexcept { return all_.data(); }
  [[nodiscard]] const std::byte* end() const noexcept { return all_.data() + all_.size(); }
  [[nodiscard]] std::span<const std::byte> view() const noexcept { return all_; }
  // The same as text; nothing checks that it is.
  [[nodiscard]] std::string_view text() const noexcept {
    return {reinterpret_cast<const char*>(all_.data()), all_.size()};
  }

private:
  std::vector<std::byte> all_;
};

} // namespace vtr::secrets
