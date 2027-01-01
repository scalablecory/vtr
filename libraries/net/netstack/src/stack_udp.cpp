// The stack's UDP sockets: send, receive and close (split from stack.cpp).
#include <cstring>
#include <utility>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

using namespace detail;

void stack::keep(udp_slot& slot, datagram&& got) noexcept {
  if (slot.count < udp_queue) {
    slot.queue[(slot.head + slot.count) % udp_queue] = std::move(got);
    ++slot.count;
  } else if (slot.more == nullptr || !slot.more->add(*slot.more, got)) {
    ++stats_.udp_queue_drops;
    return;
  }
  wake(slot.reader);
}

// Kept out of line: each receive awaiter would link a copy of it.
[[gnu::noinline]] void stack::udp_slot::drop_oldest() noexcept {
  auto& oldest = queue[head];
  oldest.frame.reset();
  head = static_cast<std::uint8_t>((head + 1) % udp_queue);
  // `more` holds something only while `queue` is full: the place that is free now is its end.
  if (more != nullptr && more->next(*more, oldest))
    return;
  if (--count == 0 && more != nullptr)
    more->rest(*more);
}

void udp_socket::close() noexcept {
  if (!s_)
    return;
  if (auto* u = s_->udp(id_)) {
    s_->wake(u->reader);
    while (u->count) // `more` last: these may lie in its blocks
      u->drop_oldest();
    if (longer_queue* const more = std::exchange(u->more, nullptr))
      more->end(*more);
    s_->ports_.erase(u->port, port_kind::udp, id_.index);
    u->in_use = false;
  }
  s_ = nullptr;
}

io::ipv4_endpoint udp_socket::local_endpoint() const noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return u ? io::ipv4_endpoint{s_->cfg_.ip.address, u->port} : io::ipv4_endpoint{};
}

bool udp_socket::room_to_send() const noexcept { return s_ == nullptr || s_->has_room(); }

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

// Out of line and kept so, so that send_to and send_from share one copy: a program that
// links both pays for the body once.
[[gnu::noinline]] udp_socket::send_awaiter
udp_socket::send_as(vtr::lease& buffer, io::ipv4_endpoint to, io::ipv4_address source) noexcept {
  auto* slot = s_ ? s_->udp(id_) : nullptr;
  if (!slot)
    return {{std::unexpected(io::error::closed), std::move(buffer)}};
  if (slot->refused) { // the peer's refusal of an earlier datagram, reported once
    slot->refused = false;
    return {{std::unexpected(io::error::connection_refused), std::move(buffer)}};
  }
  const std::size_t size = buffer.size();
  // DF is set on a datagram that fits the path MTU (RFC 1191; the interface MTU for
  // broadcast and multicast); a larger one goes in fragments, or is refused.
  const std::uint16_t mtu = to.address().is_broadcast() || to.address().is_multicast()
                                ? s_->caps_.mtu
                                : s_->path_mtu(to.address());
  const bool fits = size + udp::header_size + ip::header_size <= mtu;
  if ((!fits && slot->dont_fragment) || size + udp::header_size + ip::header_size > 65535)
    return {{std::unexpected(io::error::message_too_long), std::move(buffer)}};
  if (!to.address().is_broadcast() && !to.address().is_multicast() &&
      s_->next_hop(to.address()).is_any())
    return {{std::unexpected(io::error::network_unreachable), std::move(buffer)}};
  const std::uint8_t ttl = slot->ttl ? slot->ttl : to.address().is_multicast() ? 1 : s_->cfg_.ttl;
  if (!fits) {
    std::byte h[udp::header_size];
    udp::write_header(h, slot->port, to.port(), source, to.address(), buffer.bytes());
    if (!s_->send_ipv4_fragments(ip::proto::udp, to.address(), ttl, s_->cfg_.tos, h, buffer.bytes(),
                                 mtu))
      return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
    return {{size, std::move(buffer)}};
  }
  vtr::lease f = s_->begin_ipv4(udp::header_size + size);
  if (f.empty())
    return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
  auto seg = f.append(static_cast<std::uint32_t>(udp::header_size + size));
  std::memcpy(seg.data() + udp::header_size, buffer.bytes().data(), size);
  udp::finish(seg, slot->port, to.port(), source, to.address(), s_->caps_.tx_checksum_offload);
  s_->finish_ipv4(f, ip::proto::udp, source, to.address(), ttl);
  if (!s_->send_ipv4(std::move(f), to.address())) // the card has no place for it
    return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
  return {{size, std::move(buffer)}};
}

// The interface's address as the source (send_from, below, with another).
udp_socket::send_awaiter udp_socket::send_to(vtr::lease l, io::ipv4_endpoint to,
                                             io::cancel_token) noexcept {
  return send_as(l, to, s_ ? s_->cfg_.ip.address : io::ipv4_address{});
}

// A given IPv4 source, checked here: the linker drops it from a program that does not call
// it (stack.hpp).
udp_socket::send_awaiter udp_socket::send_from(vtr::lease buffer, io::ipv4_address source,
                                               io::ipv4_endpoint to, io::cancel_token) noexcept {
  // The interface's address, or 0.0.0.0 to the limited broadcast (stack.hpp).
  const bool own = s_ != nullptr && !source.is_any() && source == s_->cfg_.ip.address;
  const bool starting = source.is_any() && to.address().is_broadcast();
  if (!own && !starting)
    return {{std::unexpected(io::error::invalid_argument), std::move(buffer)}};
  return send_as(buffer, to, source);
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
  io::datagram_info<> info;
  const auto src = d.frame.bytes();
  const auto room = l_.tailroom();
  info.truncated = src.size() > room;
  info.size = info.truncated ? room : src.size();
  std::memcpy(l_.spare().data(), src.data(), info.size);
  l_.commit(static_cast<std::uint32_t>(info.size));
  info.source = d.source;
  info.destination = d.destination;
  u->drop_oldest();
  return {info, std::move(l_)};
}

} // namespace vtr::net
