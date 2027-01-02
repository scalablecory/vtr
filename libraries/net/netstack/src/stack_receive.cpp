// tcp_stream as an io::receive_stream: wait, data, consume and take over the connection's receive
// buffers.
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

tcp_stream::wait_awaiter::~wait_awaiter() { stack::unregister_waiter(w_); }

bool tcp_stream::wait_awaiter::await_ready() noexcept {
  auto* const c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return true;
  const auto& k = c->c;
  return k.readable_bytes() > beyond_ || k.eof() || k.error() || k.finished() ||
         beyond_ >= k.most_unread();
}

bool tcp_stream::wait_awaiter::await_suspend(std::coroutine_handle<> reader) noexcept {
  w_.beyond = static_cast<std::uint32_t>(beyond_); // less than the window
  // The window can still shrink while it waits: after a quiet second in which an opening was not
  // told, since the card was full and another connection's output is first there.
  w_.goes_on = [](tcp::connection& k, std::uint32_t beyond) noexcept {
    if (beyond >= k.most_unread())
      return false;
    k.settle(); // the peer may never send the rest
    return true;
  };
  auto& c = *s_->conn(id_);
  if (c.c.readable_bytes() != 0)
    c.c.settle();
  return s_->register_waiter(w_, c.reader, reader, stop_);
}

io::arrival tcp_stream::wait_awaiter::await_resume() {
  auto* const c = s_ ? s_->conn(id_) : nullptr;
  if (!c || !c->attached) // closed while it waited, or after its wake
    io::raise_failure(io::error::closed);
  auto& k = c->c;
  const bool enough = k.readable_bytes() > beyond_;
  const bool over = k.eof() || k.error() || k.finished();
  if (enough || over)
    k.gather(beyond_);
  if (enough)
    return io::arrival::data;
  if (!over)
    return beyond_ >= k.most_unread() ? io::arrival::full : io::arrival::canceled;
  if (k.eof())
    return io::arrival::ended;
  io::raise_failure(k.error().value_or(io::error::closed));
}

std::span<const std::byte> tcp_stream::data() const noexcept {
  const auto* const c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->c.first_readable() : std::span<const std::byte>{};
}

void tcp_stream::consume(std::size_t bytes) noexcept {
  VTR_ASSERT(bytes <= data().size()); // more was consumed than data() shows
  if (bytes == 0)
    return;
  auto* const c = s_->conn(id_);
  c->c.consume(bytes, s_->now());
  if (c->c.opens_window())
    s_->flush_conn(*c);
}

vtr::lease tcp_stream::take(std::size_t bytes) noexcept {
  VTR_ASSERT(bytes != 0 && bytes <= data().size()); // more was taken than data() shows
  auto* const c = s_->conn(id_);
  vtr::lease given = c->c.take(bytes, s_->now());
  if (c->c.opens_window())
    s_->flush_conn(*c);
  return given;
}

} // namespace vtr::net
