// The stack's UDP sockets: send, receive and close (split from stack.cpp).
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/net/detail/stack_udp_send.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

using namespace detail;

void udp_socket::close() noexcept {
  if (!s_)
    return;
  if (auto* u = s_->udp(id_)) {
    s_->wake(u->reader);
    while (u->count) {
      u->queue[u->head].frame.reset();
      u->head = static_cast<std::uint8_t>((u->head + 1) % udp_queue);
      --u->count;
    }
    s_->ports_.erase(u->port, port_kind::udp, id_.index);
    u->in_use = false;
  }
  s_ = nullptr;
}

io::ipv4_endpoint udp_socket::local_endpoint() const noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return u ? io::ipv4_endpoint{s_->cfg_.ip.address, u->port} : io::ipv4_endpoint{};
}

void udp_socket::set_dont_fragment(bool on) noexcept {
  if (auto* u = s_ ? s_->udp(id_) : nullptr)
    u->dont_fragment = on;
}

io::ipv4_endpoint udp_socket::remote_endpoint() const noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return u ? u->peer : io::ipv4_endpoint{};
}

std::optional<udp_error> udp_socket::take_error() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u || !u->has_error)
    return std::nullopt;
  u->has_error = false;
  return u->error;
}

void udp_socket::set_ttl(std::uint8_t ttl) noexcept {
  if (auto* u = s_ ? s_->udp(id_) : nullptr)
    u->ttl = ttl;
}

// The interface's address as the source (send_from, with another: stack_udp_from.cpp).
udp_socket::send_awaiter udp_socket::send_to(vtr::lease l, io::ipv4_endpoint to,
                                             io::cancel_token) noexcept {
  return send_as<false>(l, to, {});
}

udp_socket::receive_awaiter::~receive_awaiter() { stack::unregister_waiter(w_); }

bool udp_socket::receive_awaiter::await_ready() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return !u || u->count > 0 || u->refused;
}

bool udp_socket::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->udp(id_)->reader, h, t_);
}

io::completion<io::datagram_info<>> udp_socket::receive_awaiter::await_resume() {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u || (u->count == 0 && !u->refused && !w_.canceled)) { // closed before or while waiting
    l_.reset();
    io::raise_failure(io::error::closed);
  }
  if (u->refused) { // reported ahead of queued datagrams, once (a value: item 4.3)
    u->refused = false;
    return {std::unexpected(io::error::connection_refused), std::move(l_)};
  }
  if (u->count == 0)
    return {std::unexpected(io::error::canceled), std::move(l_)};
  auto& d = u->queue[u->head];
  u->head = static_cast<std::uint8_t>((u->head + 1) % udp_queue);
  --u->count;
  io::datagram_info<> info;
  const auto src = d.frame.bytes();
  const auto room = l_.tailroom();
  info.truncated = src.size() > room;
  info.size = info.truncated ? room : src.size();
  std::memcpy(l_.spare().data(), src.data(), info.size);
  l_.commit(static_cast<std::uint32_t>(info.size));
  info.source = d.source;
  info.destination = d.destination;
  d.frame.reset();
  return {info, std::move(l_)};
}

} // namespace vtr::net
