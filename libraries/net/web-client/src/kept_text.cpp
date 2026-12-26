// The memory of a kept_text (detail/kept_text.hpp).
#include <algorithm>
#include <cstring>
#include <vtr/allocators/pool.hpp>
#include <vtr/web/detail/kept_text.hpp>

namespace vtr::web::detail {

kept_text::~kept_text() {
  if (bytes_ != nullptr)
    alloc::default_pool::deallocate(bytes_, room_);
}

bool kept_text::reserve(std::size_t size) noexcept {
  if (size <= room_)
    return true;
  auto* const larger = static_cast<char*>(alloc::default_pool::allocate(size));
  if (larger == nullptr)
    return false;
  if (bytes_ != nullptr) {
    std::memcpy(larger, bytes_, size_);
    alloc::default_pool::deallocate(bytes_, room_);
  }
  bytes_ = larger;
  room_ = size;
  return true;
}

bool kept_text::add(std::string_view more) noexcept {
  if (more.empty())
    return true;
  // Twice the room each time, so that a long text is not copied for each of its pieces.
  if (more.size() > room_ - size_ && !reserve(std::max(size_ + more.size(), 2 * room_)))
    return false;
  std::memcpy(bytes_ + size_, more.data(), more.size());
  size_ += more.size();
  return true;
}

} // namespace vtr::web::detail
