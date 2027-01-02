#include <vtr/uring/receive_buffers.hpp>

#include <utility>

namespace vtr::uring {

receive_buffers::~receive_buffers() {
  while (detail::receive_user* const user = users_.pop_front())
    user->buffers_end(*user); // a closed stream, which has left the line, or a panic
}

vtr::lease receive_buffers::take(std::uint16_t id, std::uint32_t size) noexcept {
  if (has_line())
    serve_line(); // before the top-up gives the pool's next buffer to whoever comes
  return take_for(&recycle, id, size);
}

void receive_buffers::lend(entry& buffer) noexcept {
  detail::receive_user& first = *line_.pop_front();
  vtr::lease given(buffer.storage, buffer.capacity, &recycle, &buffer);
  given.clear(cfg_.headroom);
  first.lend(first, std::move(given));
}

void receive_buffers::serve_line() noexcept {
  while (has_line()) {
    const std::uint32_t id = acquire();
    if (id == no_id)
      return;
    ++stats_.out;
    lend(at(id));
  }
}

void receive_buffers::recycle(void* ctx, std::byte* storage) noexcept {
  auto& buffer = *static_cast<entry*>(ctx);
  auto& self = static_cast<receive_buffers&>(*buffer.owner);
  if (self.has_line())
    self.lend(buffer);
  else
    buffer_ring::recycle(ctx, storage);
}

} // namespace vtr::uring
