// The stack's echo requests (stack::ping; RFC 1122 3.2.2.6, RFC 4443 4.1): sending, the waiters,
// and the replies and errors handed to them. Only a composition that pings links this file's code:
// the stack's input reaches echo_code's reply and error hooks through the table a waiting
// ping holds (echo_code::table).
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

namespace {
// `data` may be empty, and then without an address.
void append_data(vtr::lease& frame, std::span<const std::byte> data) noexcept {
  const auto room = frame.append(static_cast<std::uint32_t>(data.size()));
  if (!data.empty())
    std::memcpy(room.data(), data.data(), data.size());
}
} // namespace

stack::ping_awaiter stack::ping(io::ipv6_address to, std::uint16_t identifier,
                                std::uint16_t sequence, vtr::lease data,
                                io::cancel_token t) noexcept {
  return {this, to, identifier, sequence, std::move(data), t};
}

stack::ping_awaiter stack::ping(io::ipv4_address to, std::uint16_t identifier,
                                std::uint16_t sequence, vtr::lease data,
                                io::cancel_token t) noexcept {
  return {this, io::ipv6_address::mapped(to), identifier, sequence, std::move(data), t};
}

io::error stack::send_echo(const io::ipv6_address& to, std::uint16_t id, std::uint16_t seq,
                           std::span<const std::byte> data) noexcept {
  constexpr std::size_t header = 8; // type, code, checksum, identifier, sequence
  std::byte head[header]{};
  store_be16(head + 4, id);
  store_be16(head + 6, seq);
  if (to.is_v4_mapped()) { // ICMP (RFC 792)
    const io::ipv4_address dst = to.v4();
    const bool group = dst.is_broadcast() || dst.is_multicast();
    if (!cfg_.ip.configured())
      return io::error::address_unavailable;
    if (dst.is_any() || (!group && next_hop(dst).is_any()))
      return io::error::network_unreachable;
    if (ip::header_size + header + data.size() > 65535)
      return io::error::message_too_long;
    head[0] = std::byte{ip::icmp::echo_request};
    store_be16(head + 2, ip::checksum_fold(ip::checksum_add(ip::checksum_add(0, head), data)));
    const std::uint8_t ttl = dst.is_multicast() ? 1 : cfg_.ttl;
    const std::uint16_t mtu = group ? caps_.mtu : path_mtu(dst);
    if (ip::header_size + header + data.size() > mtu)
      return send_ipv4_fragments(ip::proto::icmp, dst, ttl, 0, head, data, mtu)
                 ? io::error{}
                 : io::error::no_buffer_space;
    vtr::lease f = begin_ipv4(header + data.size());
    if (f.empty())
      return io::error::no_buffer_space;
    std::memcpy(f.append(header).data(), head, header);
    append_data(f, data);
    finish_ipv4(f, ip::proto::icmp, cfg_.ip.address, dst, ttl);
    const handover went = send_ipv4(std::move(f), dst);
    return told_no(went) ? why_not(went) : io::error{};
  }
  // ICMPv6 (RFC 4443 4.1).
  if (!has_ipv6())
    return io::error::unsupported;
  if (to.is_any())
    return io::error::network_unreachable;
  if (!to.is_multicast() && v6_next_hop(to).is_any())
    return io::error::network_unreachable;
  const io::ipv6_address src = ipv6_source_for(to);
  if (src.is_any())
    return io::error::address_unavailable;
  if (header + data.size() > 65535)
    return io::error::message_too_long;
  head[0] = std::byte{ip::icmp6::type::echo_request};
  const auto len = static_cast<std::uint32_t>(header + data.size());
  store_be16(
      head + 2,
      ip::checksum_fold(ip::checksum_add(
          ip::checksum_add(ip::v6::pseudo_header_sum(src, to, ip::v6::next::icmp6, len), head),
          data)));
  const std::uint8_t hops = to.is_multicast() ? 1 : v6v().s->hop_limit;
  const std::uint32_t label = flow_label6(src, to, ip::v6::next::icmp6, id, 0);
  const std::uint16_t mtu = to.is_multicast() ? ipv6_link_mtu() : v6_path_mtu(to);
  if (ip::v6::header_size + len > mtu)
    return send_ipv6_fragments(ip::v6::next::icmp6, src, to, hops, head, data, mtu, label)
               ? io::error{}
               : io::error::no_buffer_space;
  vtr::lease f = begin_ipv6(len);
  if (f.empty())
    return io::error::no_buffer_space;
  std::memcpy(f.append(header).data(), head, header);
  append_data(f, data);
  finish_ipv6(f, ip::v6::next::icmp6, src, to, hops, 0, label);
  const handover went = send_ipv6(std::move(f), to);
  return told_no(went) ? why_not(went) : io::error{};
}

// The echo's input, a friend of the stack and of its awaiter, reached only through
// detail::echo_hooks (table), which a waiting ping holds.
struct echo_code {
  static bool deliver(stack& s, const io::ipv6_address& from, std::span<const std::byte> msg,
                      io::error failed) noexcept;
  static bool icmp_error(stack& s, const ip::icmp::error_info& e, io::error err) noexcept;
  static bool icmp6_error(stack& s, const ip::icmp6::error_info& e) noexcept;
  static const echo_hooks table;
};

bool echo_code::deliver(stack& s, const io::ipv6_address& from, std::span<const std::byte> msg,
                        io::error failed) noexcept {
  using ping_awaiter = stack::ping_awaiter;
  if (msg.size() < 8)
    return false;
  const std::uint16_t id = load_be16(msg.data() + 4), seq = load_be16(msg.data() + 6);
  const bool v4 = from.is_v4_mapped();
  ping_awaiter* match = nullptr;
  for (ping_awaiter* p = s.echo_waiters_; p && !match; p = p->next_) {
    if (p->id_ != id || p->seq_ != seq || p->to_.is_v4_mapped() != v4)
      continue;
    // From the address asked; any address answers a request to a group. An error's `from`
    // is the address its quote was sent to.
    const bool group =
        v4 ? p->to_.v4().is_broadcast() || p->to_.v4().is_multicast() : p->to_.is_multicast();
    if (group || p->to_ == from)
      match = p;
  }
  if (!match)
    return false;
  ping_awaiter& p = *match;
  p.unlist();
  if (failed != io::error{}) { // no reply will come (RFC 1122 3.2.2.1: to the application)
    p.failed_ = true;
    p.error_ = failed;
    s.wake(p.slot_);
    return true;
  }
  const auto body = msg.subspan(8);
  p.l_.clear(p.l_.offset());
  const std::size_t room = p.l_.tailroom();
  p.reply_.truncated = body.size() > room;
  p.reply_.size = p.reply_.truncated ? room : body.size();
  if (p.reply_.size != 0) // an empty lease has no address to copy to
    std::memcpy(p.l_.spare().data(), body.data(), p.reply_.size);
  p.l_.commit(static_cast<std::uint32_t>(p.reply_.size));
  p.reply_.source = from;
  p.reply_.identifier = id;
  p.reply_.sequence = seq;
  p.reply_.rtt = s.clock_.now() - p.sent_;
  p.done_ = true;
  s.wake(p.slot_);
  return true;
}

bool echo_code::icmp_error(stack& s, const ip::icmp::error_info& e, io::error err) noexcept {
  if (e.protocol != ip::proto::icmp ||
      std::to_integer<std::uint8_t>(e.transport[0]) != ip::icmp::echo_request)
    return false;
  // Its quote holds the identifier and sequence where a reply has them.
  return deliver(s, io::ipv6_address::mapped(e.original_destination), e.transport, err);
}

bool echo_code::icmp6_error(stack& s, const ip::icmp6::error_info& e) noexcept {
  if (e.protocol != ip::v6::next::icmp6 || e.type == ip::icmp6::type::packet_too_big ||
      std::to_integer<std::uint8_t>(e.transport[0]) != ip::icmp6::type::echo_request)
    return false;
  // The error as tcp6's hook names it.
  const bool no_route =
      e.type == ip::icmp6::type::dest_unreachable && e.code == ip::icmp6::unreachable::no_route;
  return deliver(s, e.original_destination, e.transport,
                 no_route ? io::error::network_unreachable : io::error::host_unreachable);
}

constinit const echo_hooks echo_code::table{&deliver, &icmp_error, &icmp6_error};

std::size_t stack::pings_waiting() const noexcept {
  std::size_t n = 0;
  for (const ping_awaiter* p = echo_waiters_; p; p = p->next_)
    ++n;
  return n;
}

void stack::ping_awaiter::unlist() noexcept {
  if (!listed_)
    return;
  for (ping_awaiter** p = &s_->echo_waiters_; *p; p = &(*p)->next_)
    if (*p == this) {
      *p = next_;
      break;
    }
  next_ = nullptr;
  listed_ = false;
}

stack::ping_awaiter::~ping_awaiter() {
  unlist();
  unregister_waiter(w_);
}

bool stack::ping_awaiter::await_ready() noexcept {
  if (t_.requested()) {
    failed_ = true;
    error_ = io::error::canceled;
    return true;
  }
  if (const io::error e = s_->send_echo(to_, id_, seq_, l_.bytes()); e != io::error{}) {
    failed_ = true;
    error_ = e;
    return true;
  }
  sent_ = s_->clock_.now();
  hooks_ = &echo_code::table;
  next_ = s_->echo_waiters_;
  s_->echo_waiters_ = this;
  listed_ = true;
  return false;
}

bool stack::ping_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, slot_, h, t_);
}

io::completion<echo_reply> stack::ping_awaiter::await_resume() noexcept {
  if (done_)
    return {reply_, std::move(l_)};
  unlist();
  return {std::unexpected(failed_ ? error_ : io::error::canceled), std::move(l_)};
}

} // namespace vtr::net
