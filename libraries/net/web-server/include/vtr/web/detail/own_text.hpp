// A text that an option of web::serve owns, in a block of the default pool: what std::string is,
// where an image has none. The one that was given may be gone before the server starts.
#pragma once

#include <cstddef>
#include <string_view>
#include <utility>

namespace vtr::web::detail {

class own_text {
public:
  own_text() noexcept = default;
  // Copies `text`. Throws: out_of_space.
  explicit own_text(std::string_view text);
  own_text(const own_text& other) : own_text(other.view()) {}
  own_text(own_text&& other) noexcept
      : bytes_(std::exchange(other.bytes_, nullptr)), size_(std::exchange(other.size_, 0)) {}
  own_text& operator=(own_text other) noexcept {
    std::swap(bytes_, other.bytes_);
    std::swap(size_, other.size_);
    return *this;
  }
  ~own_text();

  [[nodiscard]] std::string_view view() const noexcept { return {bytes_, size_}; }

private:
  char* bytes_ = nullptr; // null when the text is empty
  std::size_t size_ = 0;
};

} // namespace vtr::web::detail
