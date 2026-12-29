// A value that a cache had, read where the network put it.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/memcached/detail/buffers.hpp>

namespace vtr::memcached {

namespace detail {
class line;
}

// It holds the block that the value came in, 16 KiB or more, and may outlive its cache. What
// text() and bytes() give looks into it, and is good for as long as this is there: copy what
// stays longer. A moved-from one is empty.
class found {
public:
  found(found&& from) noexcept
      : in_(std::exchange(from.in_, nullptr)), value_(std::exchange(from.value_, {})) {}
  found& operator=(found&& from) noexcept {
    std::swap(in_, from.in_);
    std::swap(value_, from.value_);
    return *this;
  }
  ~found() {
    if (in_ != nullptr)
      in_->let_go();
  }

  [[nodiscard]] std::string_view text() const& noexcept {
    return {reinterpret_cast<const char*>(value_.data()), value_.size()};
  }
  [[nodiscard]] std::span<const std::byte> bytes() const& noexcept { return value_; }
  // Of one that nobody holds: they would look into nothing.
  std::string_view text() const&& = delete;
  std::span<const std::byte> bytes() const&& = delete;

private:
  friend class detail::line;
  // `value` lies in `in`.
  found(detail::block& in, std::span<const std::byte> value) noexcept
      : in_(in.share()), value_(value) {}

  detail::block* in_;
  std::span<const std::byte> value_;
};

} // namespace vtr::memcached
