// The memory of an own_text (detail/own_text.hpp). In a file of its own: a server that is told no
// text links nothing of it.
#include <vtr/web/detail/own_text.hpp>

#include <cstring>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>

namespace vtr::web::detail {

own_text::own_text(std::string_view text) {
  if (text.empty())
    return;
  bytes_ = static_cast<char*>(alloc::default_pool::allocate(text.size()));
  if (bytes_ == nullptr)
    raise<out_of_space>(errc::no_buffer_space);
  std::memcpy(bytes_, text.data(), text.size());
  size_ = text.size();
}
own_text::~own_text() {
  if (bytes_ != nullptr)
    alloc::default_pool::deallocate(bytes_, size_);
}

} // namespace vtr::web::detail
