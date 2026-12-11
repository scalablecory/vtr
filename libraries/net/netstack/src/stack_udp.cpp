// The stack's UDP sockets: send, receive and close (split from stack.cpp).
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>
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

udp_socket::send_awaiter udp_socket::send_to(vtr::lease l, io::ipv4_endpoint to,
                                             io::cancel_token) noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u)
    return {{std::unexpected(io::error::closed), std::move(l)}};
  const std::size_t n = l.size();
  // DF is set on a datagram that fits the path MTU (RFC 1191; the interface MTU for
  // broadcast and multicast); a larger one goes in fragments, or is refused.
  const std::uint16_t mtu = to.address().is_broadcast() || to.address().is_multicast()
                                ? s_->caps_.mtu
                                : s_->path_mtu(to.address());
  const bool fits = n + udp::header_size + ip::header_size <= mtu;
  if ((!fits && u->dont_fragment) || n + udp::header_size + ip::header_size > 65535)
    return {{std::unexpected(io::error::message_too_long), std::move(l)}};
  if (!to.address().is_broadcast() && !to.address().is_multicast() &&
      s_->cfg_.ip.next_hop(to.address()).is_any())
    return {{std::unexpected(io::error::network_unreachable), std::move(l)}};
  const io::ipv4_address src = s_->cfg_.ip.address;
  const std::uint8_t ttl = u->ttl ? u->ttl : to.address().is_multicast() ? 1 : s_->cfg_.ttl;
  if (!fits) {
    std::byte h[udp::header_size];
    udp::write_header(h, u->port, to.port(), src, to.address(), l.bytes());
    if (!s_->send_ipv4_fragments(ip::proto::udp, to.address(), ttl, s_->cfg_.tos, h, l.bytes(),
                                 mtu))
      return {{std::unexpected(io::error::no_buffer_space), std::move(l)}};
    return {{n, std::move(l)}};
  }
  vtr::lease f = s_->begin_ipv4(udp::header_size + n);
  if (f.empty())
    return {{std::unexpected(io::error::no_buffer_space), std::move(l)}};
  auto seg = f.append(static_cast<std::uint32_t>(udp::header_size + n));
  std::memcpy(seg.data() + udp::header_size, l.bytes().data(), n);
  udp::finish(seg, u->port, to.port(), src, to.address(), s_->caps_.tx_checksum_offload);
  s_->finish_ipv4(f, ip::proto::udp, src, to.address(), ttl);
  s_->send_ipv4(std::move(f), to.address());
  return {{n, std::move(l)}};
}

udp_socket::receive_awaiter::~receive_awaiter() { stack::unregister_waiter(w_); }

bool udp_socket::receive_awaiter::await_ready() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return !u || u->count > 0;
}

bool udp_socket::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->udp(id_)->reader, h, t_);
}

io::completion<io::datagram_info<>> udp_socket::receive_awaiter::await_resume() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u)
    return {std::unexpected(io::error::closed), std::move(l_)};
  if (u->count == 0)
    return {std::unexpected(w_.canceled ? io::error::canceled : io::error::closed), std::move(l_)};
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
