// A text that a client or an answer owns, in a block of the default pool or in pages: what
// std::string is, where an image has none.
#pragma once

#include <cstddef>
#include <string_view>
#include <utility>

namespace vtr::web::detail {

class kept_text {
public:
  kept_text() noexcept = default;
  kept_text(kept_text&& other) noexcept
      : bytes_(std::exchange(other.bytes_, nullptr)), size_(std::exchange(other.size_, 0)),
        room_(std::exchange(other.room_, 0)) {}
  kept_text& operator=(kept_text&& other) noexcept {
    std::swap(bytes_, other.bytes_);
    std::swap(size_, other.size_);
    std::swap(room_, other.room_);
    return *this;
  }
  ~kept_text();

  [[nodiscard]] std::string_view view() const noexcept { return {bytes_, size_}; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  void clear() noexcept { size_ = 0; }

  // Room for `size` bytes in all, so that what is added until then does not move it. False
  // without memory for that, as from `add`; the text is then what it was.
  [[nodiscard]] bool reserve(std::size_t size) noexcept;
  // Puts `more`, which is no part of this text, at its end.
  [[nodiscard]] bool add(std::string_view more) noexcept;

private:
  char* bytes_ = nullptr;
  std::size_t size_ = 0, room_ = 0;
};

} // namespace vtr::web::detail
