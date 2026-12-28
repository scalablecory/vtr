// The bodies of dhcp's codec (`parse`, `build` and the option readers they use) and of
// dhcp::client's member functions (vtr/dhcp/dhcp.hpp, which declares them with their
// contracts). Part of dhcp.hpp, which includes it at its end; included first, it includes
// dhcp.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/dhcp/dhcp.hpp> // IWYU pragma: keep

namespace vtr::dhcp {

namespace detail {
// True if `d` is a well-formed option area: every option complete, up to an end option (255)
// or the area's end.
inline bool well_formed(std::span<const std::byte> d) noexcept {
  for (std::size_t i = 0; i < d.size();) {
    const auto code = std::to_integer<std::uint8_t>(d[i]);
    if (code == 255)
      return true;
    if (code == 0) {
      ++i;
      continue;
    }
    if (i + 1 >= d.size() || i + 2 + std::to_integer<std::size_t>(d[i + 1]) > d.size())
      return false;
    i += 2 + std::to_integer<std::size_t>(d[i + 1]);
  }
  return true;
}

// The option areas of a message in the order options are read (RFC 2131 4.1: the options
// field, then `file`, then `sname`), each well formed.
struct option_areas {
  std::array<std::span<const std::byte>, 3> area{};
  std::size_t count = 0;
};

// One option's value: the concatenation of every instance of its code, across the areas in
// order (RFC 3396 section 7: a long option is split into several instances, which the
// receiver joins). Reads it as one byte stream.
class option_reader {
public:
  option_reader(const option_areas& a, std::uint8_t code) noexcept : a_(&a), code_(code) {
    for (std::size_t k = 0; k < a.count; ++k) {
      std::size_t i = 0;
      std::span<const std::byte> v;
      while (find(a.area[k], i, v)) {
        size_ += v.size();
        present_ = true;
      }
    }
  }
  [[nodiscard]] bool present() const noexcept { return present_; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The next `out.size()` bytes of the value; false (and `out` unspecified) past its end.
  bool read(std::span<std::byte> out) noexcept {
    for (std::size_t n = 0; n < out.size();) {
      while (cur_.empty()) {
        if (area_ >= a_->count)
          return false;
        if (!find(a_->area[area_], pos_, cur_)) {
          ++area_;
          pos_ = 0;
        }
      }
      const std::size_t take = std::min(out.size() - n, cur_.size());
      std::memcpy(out.data() + n, cur_.data(), take);
      cur_ = cur_.subspan(take);
      n += take;
    }
    return true;
  }

private:
  // The next instance of `code_` in `d` at or after `i` (in `v`); `i` moves past it.
  bool find(std::span<const std::byte> d, std::size_t& i,
            std::span<const std::byte>& v) const noexcept {
    while (i < d.size()) {
      const auto code = std::to_integer<std::uint8_t>(d[i]);
      if (code == 255)
        break;
      if (code == 0) {
        ++i;
        continue;
      }
      const std::size_t len = std::to_integer<std::size_t>(d[i + 1]);
      const std::size_t at = i + 2;
      i = at + len;
      if (code == code_) {
        v = d.subspan(at, len);
        return true;
      }
    }
    i = d.size();
    return false;
  }

  const option_areas* a_;
  std::uint8_t code_;
  bool present_ = false;
  std::size_t size_ = 0;
  std::size_t area_ = 0, pos_ = 0;
  std::span<const std::byte> cur_{};
};

// A fixed-size option: present with exactly `N` bytes or, for a `list`, at least `N` bytes
// of which the first `N` are read.
template <std::size_t N>
inline bool read_fixed(const option_areas& a, std::uint8_t code, std::array<std::byte, N>& out,
                       bool list = false) noexcept {
  option_reader r(a, code);
  if (!r.present() || (list ? r.size() < N : r.size() != N))
    return false;
  return r.read(out);
}

// Option 121 (RFC 3442 section 3): routes as (width, significant destination octets,
// router). The whole option is ignored if malformed (a width over 32, a route cut short),
// or if a destination has bits set past its width.
inline void parse_static_routes(const option_areas& a, message& m) noexcept {
  option_reader r(a, 121);
  if (!r.present() || r.size() < 5)
    return;
  message out = m;
  out.route_count = 0;
  out.routes_dropped = 0;
  out.default_route.reset();
  for (std::size_t left = r.size(); left > 0;) {
    std::array<std::byte, 1> w;
    if (!r.read(w))
      return;
    const auto width = std::to_integer<std::uint8_t>(w[0]);
    if (width > 32)
      return;
    const std::size_t octets = (width + 7u) / 8u;
    if (left < 1 + octets + 4)
      return;
    std::array<std::byte, 8> v{};
    if (!r.read(std::span(v).first(octets + 4)))
      return;
    left -= 1 + octets + 4;
    std::array<std::byte, 4> dst{};
    std::memcpy(dst.data(), v.data(), octets);
    const std::uint32_t d = load_be32(dst.data());
    const std::uint32_t mask = width == 0 ? 0 : ~std::uint32_t{0} << (32 - width);
    if ((d & ~mask) != 0)
      return;
    const io::ipv4_address router{load_be32(v.data() + octets)};
    if (width == 0) {
      if (!out.default_route)
        out.default_route = router;
    } else if (out.route_count < max_static_routes) {
      out.routes[out.route_count++] = {io::ipv4_address{d}, width, router};
    } else {
      // Full: the least specific route gives way to a more specific one, so a dropped
      // route's traffic follows a wider one (or the default) rather than a /32 being lost
      // for its place in the option (review P9A-14).
      static_route* widest = &out.routes[0];
      for (auto& kept : out.routes)
        if (kept.prefix_length < widest->prefix_length)
          widest = &kept;
      if (widest->prefix_length < width)
        *widest = {io::ipv4_address{d}, width, router};
      if (out.routes_dropped < 0xffff)
        ++out.routes_dropped;
    }
  }
  out.has_static_routes = true;
  m = out;
}

// The prefix length of the lease that `m` gives: its mask's, or 24 without one.
inline std::uint8_t prefix_of(const message& m) noexcept {
  return m.subnet_mask ? prefix_from_mask(*m.subnet_mask) : 24;
}

// Whether a host may have the address that `m` gives (RFC 1122 3.2.1.3): not one of network
// 0, loopback, multicast or 255.255.255.255, nor, under the prefix the lease would have, the
// network's own or its broadcast address: the host's stack would take that one for a
// broadcast. On a /31 (RFC 3021) and a /32 every address is a host's.
inline bool host_address(const message& m) noexcept {
  const io::ipv4_address given = m.yiaddr;
  if ((given.value >> 24) == 0 || given.is_loopback() || given.is_multicast() ||
      given.is_broadcast())
    return false;
  const std::uint8_t prefix = prefix_of(m);
  if (prefix >= 31)
    return true;
  const std::uint32_t all_ones = ~std::uint32_t{0} >> prefix;
  const std::uint32_t host = given.value & all_ones;
  return host != 0 && host != all_ones;
}

// The send of `buffer` (moved from) to `to`, from 0.0.0.0 when `unspecified`
// (unspecified_source), else from the socket's address: one operation, so client::send
// awaits it from one place (a `co_await` of `?:` is one GCC miscompiles:
// research/gcc-coawait-operands.md). The lease by reference, so no copy of it outlives the
// call in the awaiting frame.
template <class Socket>
auto send_operation(Socket& socket, vtr::lease& buffer, io::ipv4_endpoint to, bool unspecified) {
  if (unspecified)
    return socket.send_from(std::move(buffer), io::ipv4_address{}, to);
  return socket.send_to(std::move(buffer), to);
}
} // namespace detail

inline std::optional<message> parse(std::span<const std::byte> d) noexcept {
  if (d.size() < fixed_size + 4 || load_be32(d.data() + fixed_size) != magic_cookie)
    return std::nullopt;
  if (d[1] != std::byte{1} || d[2] != std::byte{6})
    return std::nullopt;
  message m;
  m.op = std::to_integer<std::uint8_t>(d[0]);
  m.xid = load_be32(d.data() + 4);
  m.flags = load_be16(d.data() + 10);
  m.ciaddr = {load_be32(d.data() + 12)};
  m.yiaddr = {load_be32(d.data() + 16)};
  m.siaddr = {load_be32(d.data() + 20)};
  std::memcpy(m.chaddr.bytes.data(), d.data() + 28, 6);
  detail::option_areas a;
  a.area[a.count++] = d.subspan(fixed_size + 4);
  if (!detail::well_formed(a.area[0]))
    return std::nullopt;
  // Only the options field may carry the overload option (RFC 2132 9.3).
  std::uint8_t overload = 0;
  if (std::array<std::byte, 1> v; detail::read_fixed(a, 52, v))
    overload = std::to_integer<std::uint8_t>(v[0]);
  if (overload > 3)
    return std::nullopt;
  if (overload & 1)
    a.area[a.count++] = d.subspan(file_offset, file_size);
  if (overload & 2)
    a.area[a.count++] = d.subspan(sname_offset, sname_size);
  for (std::size_t k = 1; k < a.count; ++k)
    if (!detail::well_formed(a.area[k]))
      return std::nullopt;
  auto addr = [&](std::uint8_t code, bool list = false) -> std::optional<io::ipv4_address> {
    if (std::array<std::byte, 4> v; detail::read_fixed(a, code, v, list))
      return io::ipv4_address{load_be32(v.data())};
    return std::nullopt;
  };
  auto u32 = [&](std::uint8_t code) -> std::optional<std::uint32_t> {
    if (std::array<std::byte, 4> v; detail::read_fixed(a, code, v))
      return load_be32(v.data());
    return std::nullopt;
  };
  if (std::array<std::byte, 1> v; detail::read_fixed(a, 53, v))
    m.type = static_cast<message_type>(std::to_integer<std::uint8_t>(v[0]));
  m.server_id = addr(54);
  m.subnet_mask = addr(1);
  m.router = addr(3, true);
  m.dns = addr(6, true);
  m.requested = addr(50);
  m.lease_seconds = u32(51);
  m.t1_seconds = u32(58);
  m.t2_seconds = u32(59);
  if (std::array<std::byte, 2> v; detail::read_fixed(a, 26, v) && load_be16(v.data()) >= 68)
    m.mtu = load_be16(v.data());
  detail::parse_static_routes(a, m);
  return m;
}

inline std::size_t build(std::span<std::byte> out, const request_fields& f) noexcept {
  if (out.size() < max_request_size)
    return 0;
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{1};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, f.xid);
  store_be16(out.data() + 8, f.secs);
  store_be16(out.data() + 10, f.broadcast ? 0x8000 : 0);
  store_be32(out.data() + 12, f.ciaddr.value);
  std::memcpy(out.data() + 28, f.mac.bytes.data(), 6);
  store_be32(out.data() + fixed_size, magic_cookie);
  std::size_t i = fixed_size + 4;
  auto opt = [&](std::uint8_t code, std::span<const std::byte> v) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(v.size()));
    std::memcpy(out.data() + i, v.data(), v.size());
    i += v.size();
  };
  const std::byte t[1] = {std::byte(static_cast<std::uint8_t>(f.type))};
  opt(53, t);
  std::byte id[7] = {std::byte{1}};
  std::memcpy(id + 1, f.mac.bytes.data(), 6);
  opt(61, id);
  std::byte a[4];
  if (f.requested) {
    store_be32(a, f.requested->value);
    opt(50, a);
  }
  if (f.server_id) {
    store_be32(a, f.server_id->value);
    opt(54, a);
  }
  if (f.type == message_type::discover || f.type == message_type::request) {
    // 121 before 3, as RFC 3442 section 4 asks (for servers that answer in request order).
    const std::byte prl[] = {std::byte{1},  std::byte{121}, std::byte{3},  std::byte{6},
                             std::byte{26}, std::byte{51},  std::byte{58}, std::byte{59}};
    opt(55, prl);
    const std::byte maxsize[2] = {std::byte{0x05}, std::byte{0xdc}}; // 1500
    opt(57, maxsize);
  }
  if (f.hostname && *f.hostname) { // option 12: at least one octet, no NUL (RFC 2132 3.14)
    const std::size_t n = std::strlen(f.hostname);
    opt(12, std::as_bytes(std::span(f.hostname, n < 63 ? n : 63)));
  }
  out[i++] = std::byte{255};
  return i < 300 ? 300 : i; // BOOTP minimum
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
void client<Socket, Timers, Host, Store, Frames>::link_changed(bool up) noexcept {
  ++stats_.link_changes;
  if (!up || !running_)
    return;
  link_returned_ = true;
  if (wake_)
    wake_->request_cancel();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
void client<Socket, Timers, Host, Store, Frames>::address_lost() noexcept {
  if (!running_ || !bound_)
    return;
  if (!drop_lease_)
    ++stats_.addresses_lost;
  start_over();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
void client<Socket, Timers, Host, Store, Frames>::start_over() noexcept {
  if (!running_)
    return;
  drop_lease_ = true; // not here: an answer that has come already could bind it again
  if (wake_)
    wake_->request_cancel();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
void client<Socket, Timers, Host, Store, Frames>::set_mac(io::mac_address mac) noexcept {
  mac_ = mac;
  lose_lease(); // to INIT, where run() goes on once its phase has ended
  if (wake_)
    wake_->request_cancel();
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::run(io::cancel_token stop) {
  running_ = true;
  const run_end at_end{this};
  if constexpr (!std::is_same_v<Store, no_lease_store>) {
    lease_ = {}; // an earlier run's, which DISCOVER would ask for
    if (auto s = store_.load(); s && !s->address.is_any()) {
      lease_.address = s->address;
      lease_.server = s->server;
      set_state(state::rebooting);
    }
  }
  if (state_ == state::init && cfg_.initial_delay_max > time::duration::zero())
    restart_at_ = timers_->now() + random_between(time::duration::zero(), cfg_.initial_delay_max);
  // One block for every state's frame (decision 0040): it grows to the largest state's
  // frame once, then serves each state the client enters for as long as it runs.
  state_frames frames(frames_.get());
  for (;;) {
    const bool stopping = stop.requested();
    if (stopping && !owes_release())
      break;
    // A check that owes a release is not ended by a stop, only by a returning link or
    // another MAC; nor is the wait for an answer after a stop.
    const bool to_its_end = stopping || (state_ == state::probing && cfg_.release_on_stop);
    io::linked_cancel_source phase(to_its_end ? io::cancel_token{} : stop);
    wake_ = &phase.source();
    // Named, not awaited at once: Clang would then place the frame of every state in this
    // coroutine's, side by side, and leave the shared block unused (coro's README, "Elision").
    vtr::task<void> step = next_state(frames, stopping, phase.token());
    co_await std::move(step);
    wake_ = nullptr;
    if (drop_lease_ && !stop.requested()) {
      drop_lease_ = false;
      link_returned_ = false;
      lose_lease();
      continue;
    }
    if (link_returned_ && !stop.requested()) {
      link_returned_ = false;
      set_state(bound_ ? state::rebooting : state::init);
    }
  }
  running_ = false;
  if (bound_ && cfg_.release_on_stop) {
    request_fields f = make_fields(message_type::release, next_xid());
    f.ciaddr = lease_.address;
    f.server_id = lease_.server;
    const bool sent = co_await send(f, {lease_.server, server_port});
    if (sent) { // or the server holds the address for this client yet: it stays stored
      ++stats_.releases;
      (void)co_await timers_->sleep_until(timers_->now() + cfg_.release_linger);
      store_.clear();
    }
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
void client<Socket, Timers, Host, Store, Frames>::end_run() noexcept {
  running_ = drop_lease_ = link_returned_ = false;
  wake_ = nullptr;
  if (state_ == state::probing)
    host_->probe_done();
  unbind();
  answer_until_ = {};
  set_state(state::init);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::next_state(state_frames& frames,
                                                                        bool stopping,
                                                                        io::cancel_token stop) {
  if (stopping || state_ == state::probing)
    return do_probe(std::allocator_arg, frames, stop);
  switch (state_) {
  case state::bound:
    return do_bound(std::allocator_arg, frames, stop);
  case state::rebooting:
    return do_reboot(std::allocator_arg, frames, stop);
  default:
    return do_init(std::allocator_arg, frames, stop);
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
time::duration client<Socket, Timers, Host, Store, Frames>::backoff(unsigned attempt) noexcept {
  time::duration d = cfg_.initial_retransmit;
  for (unsigned i = 0; i < attempt && d < cfg_.max_retransmit; ++i)
    d = time::duration{d.ns * 2};
  if (d > cfg_.max_retransmit)
    d = cfg_.max_retransmit;
  // Uniform +/- 1 s randomization (RFC 2131 4.1).
  return d + time::microseconds(rng_.between(std::int64_t{-1'000'000}, 1'000'000));
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<bool> client<Socket, Timers, Host, Store, Frames>::send(const request_fields& f,
                                                                  io::ipv4_endpoint to) {
  // A failed send is not retried here: the attempt's receive waits out its time.
  vtr::lease l = pool_->try_acquire();
  if (l.empty()) {
    ++stats_.send_no_buffer;
    co_return false;
  }
  const std::size_t n = build(l.spare(), f);
  if (n == 0) {
    ++stats_.send_short_buffer;
    co_return false;
  }
  l.commit(static_cast<std::uint32_t>(n));
  if constexpr (unspecified_source<Socket>) {
    // One await of either send, so the frame holds one awaiter.
    const bool unspecified = f.ciaddr.is_any(); // not from the address the host holds
    auto r = co_await detail::send_operation(*sock_, l, to, unspecified);
    if (!r.status)
      ++stats_.send_errors;
    co_return r.status.has_value();
  } else {
    auto r = co_await sock_->send_to(std::move(l), to);
    if (!r.status)
      ++stats_.send_errors;
    co_return r.status.has_value();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<std::optional<message>>
client<Socket, Timers, Host, Store, Frames>::receive(std::uint32_t xid, time::instant until,
                                                     io::cancel_token stop) {
  while (!stop.requested() && timers_->now() < until) {
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(*timers_, src.source(), until);
    vtr::lease l = pool_->try_acquire();
    if (l.empty()) {
      ++stats_.receive_no_buffer;
      co_await wait_out(until, stop);
      co_return std::nullopt;
    }
    auto c = co_await sock_->receive_from(std::move(l), src.token());
    if (!c.status) {
      if (c.status.error() != io::error::canceled) { // not the deadline or stop
        ++stats_.receive_errors;
        co_await wait_out(until, stop);
      }
      co_return std::nullopt;
    }
    auto m = parse(c.buffer.bytes());
    if (m && m->op == 2 && m->xid == xid && m->chaddr == mac_ && m->type)
      co_return m;
    ++stats_.ignored;
  }
  co_return std::nullopt;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
bool client<Socket, Timers, Host, Store, Frames>::take_lease(const message& m) noexcept {
  if ((!m.server_id && !m.siaddr.value) || !detail::host_address(m))
    return false;
  lease_info l;
  l.address = m.yiaddr;
  l.prefix_length = detail::prefix_of(m);
  // RFC 3442: with option 121, option 3 is ignored; the default route, if any, is the router.
  if (m.has_static_routes) {
    l.router = m.default_route.value_or(io::ipv4_address{});
    l.route_count = m.route_count;
    l.routes_dropped = m.routes_dropped;
    l.routes = m.routes;
  } else {
    l.router = m.router.value_or(io::ipv4_address{});
  }
  l.mtu = m.mtu.value_or(0);
  l.dns = m.dns.value_or(io::ipv4_address{});
  l.server = m.server_id.value_or(m.siaddr);
  const std::uint32_t secs = m.lease_seconds.value_or(3600);
  if (secs == 0) // no lease: the address would have to be given up as it is taken
    return false;
  l.lease_time = time::seconds(secs == 0xffffffffu ? 0x7fffffff : secs);
  // Defaults 0.5 and 0.875 of the lease, each with a random fuzz of up to 1/32 of the
  // lease so that clients leased together do not renew together (RFC 2131 4.4.5).
  const std::int64_t fuzz = l.lease_time.ns / 32 / 1000; // microseconds
  const time::duration t1 =
      time::duration{l.lease_time.ns / 2} + time::microseconds(rng_.between(-fuzz, fuzz));
  const time::duration t2 =
      time::duration{l.lease_time.ns / 8 * 7} + time::microseconds(rng_.between(-fuzz, fuzz));
  l.t1 = m.t1_seconds ? time::seconds(*m.t1_seconds) : t1;
  l.t2 = m.t2_seconds ? time::seconds(*m.t2_seconds) : t2;
  // T1 < T2 < lease time (MUST); inconsistent server values get the defaults. So does a T1
  // sooner than the least time between two requests (RFC 2131 4.4.5), or than half of a
  // lease too short for that: each ACK starts T1 anew, so one of 0 would renew without end.
  const time::duration least_t1 =
      std::min<time::duration>(least_renewal_wait, time::duration{l.lease_time.ns / 2});
  if (l.t1 < least_t1 || !(l.t1 < l.t2 && l.t2 < l.lease_time)) {
    l.t1 = t1;
    l.t2 = t2;
  }
  l.obtained = request_sent_;
  lease_ = l;
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
bool client<Socket, Timers, Host, Store, Frames>::take_ack(const message& m,
                                                           io::ipv4_address wanted) noexcept {
  const bool taken = (wanted.is_any() || m.yiaddr == wanted) && take_lease(m);
  ++(taken ? stats_.acks : stats_.unusable_acks);
  return taken;
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::do_init(std::allocator_arg_t,
                                                                     state_frames&,
                                                                     io::cancel_token stop) {
  // Once: what ends the wait (a returning link, another MAC) starts discovery at once.
  const time::instant start = std::exchange(restart_at_, {});
  if (start > timers_->now()) {
    co_await wait_out(start, stop);
    if (stop.requested())
      co_return;
  }
  set_state(state::selecting);
  const std::uint32_t xid = next_xid();
  const time::instant started = timers_->now();
  io::ipv4_address offered{}, server{}; // of the offer it requests; any() while selecting
  std::uint16_t secs = 0;               // of the DISCOVER that drew the offer (RFC 2131 3.1)
  // One loop for both exchanges, so the frame holds one send and one receive.
  for (unsigned attempt = 0; !stop.requested(); ++attempt) {
    const bool selecting = offered.is_any();
    if (!selecting && attempt >= cfg_.request_attempts)
      break;
    request_fields f = make_fields(selecting ? message_type::discover : message_type::request, xid);
    f.hostname = cfg_.hostname;
    if (selecting) {
      ++stats_.discovers;
      secs = secs_since(started);
      if constexpr (!std::is_same_v<Store, no_lease_store>) {
        // The address it had before, which no server has refused (RFC 2131 4.4.1, MAY).
        if (!lease_.address.is_any())
          f.requested = lease_.address;
      }
    } else {
      ++stats_.requests;
      f.requested = offered;
      f.server_id = server;
      request_sent_ = timers_->now();
    }
    f.secs = secs; // a REQUEST's is the DISCOVER's, so relays forward it alike (3.1)
    const bool sent = co_await send(f, {io::ipv4_address::broadcast(), server_port});
    const time::instant until = timers_->now() + backoff(attempt);
    if constexpr (wait_host<Host>)
      host_->waiting({.what = selecting ? wait::on::offer : wait::on::answer, .until = until});
    if (!selecting)
      expect_answer(sent, xid);
    while (!stop.requested()) {
      auto m = co_await receive(xid, until, stop);
      if (!m)
        break;
      if (selecting) {
        if (*m->type == message_type::offer && detail::host_address(*m) &&
            (m->server_id || m->siaddr.value)) {
          ++stats_.offers;
          offered = m->yiaddr;
          server = m->server_id.value_or(m->siaddr);
          set_state(state::requesting, offered);
          attempt = ~0u; // the first REQUEST is attempt 0
          break;
        }
        ++stats_.ignored;
        continue;
      }
      if (*m->type == message_type::ack && take_ack(*m)) {
        set_state(state::probing);
        co_return;
      }
      if (*m->type == message_type::nak) {
        ++stats_.naks;
        lose_lease(); // also the stored address, which may be the one refused
        // The first refusal since an address was bound starts over at once: another host may
        // have taken the offer in between. A server that goes on refusing is asked on the
        // retransmission's backoff, or the two would exchange messages without a pause.
        if (refusals_++ > 0)
          restart_at_ = timers_->now() + backoff(refusals_ - 2);
        co_return;
      }
    }
  }
  set_state(state::init);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::do_probe(std::allocator_arg_t,
                                                                      state_frames&,
                                                                      io::cancel_token stop) {
  while (state_ != state::probing) { // run() was stopped before the answer came
    auto m = co_await receive(answer_xid_, answer_until_, stop);
    if (!m)
      co_return;
    if (*m->type == message_type::ack && take_ack(*m)) {
      set_state(state::probing);
    } else if (*m->type == message_type::nak) {
      ++stats_.naks;
      lose_lease();
      co_return;
    }
  }
  bool conflict = false;
  time::duration wait = random_between(time::duration{}, cfg_.probe_wait);
  for (unsigned i = 0; i < cfg_.probe_num && !conflict; ++i) {
    if constexpr (wait_host<Host>)
      host_->waiting({.what = dhcp::wait::on::check_timer, .until = timers_->now() + wait});
    co_await wait_out(timers_->now() + wait, stop);
    if (stop.requested()) {
      host_->probe_done();
      co_return;
    }
    conflict = host_->conflict();
    if (!conflict)
      host_->probe(lease_.address);
    wait = i + 1 < cfg_.probe_num ? random_between(cfg_.probe_min, cfg_.probe_max)
                                  : cfg_.announce_wait;
  }
  if (!conflict) {
    if constexpr (wait_host<Host>) // announce_wait's
      host_->waiting({.what = dhcp::wait::on::check_timer, .until = timers_->now() + wait});
    co_await wait_out(timers_->now() + wait, stop);
    if (stop.requested()) {
      host_->probe_done();
      co_return;
    }
    conflict = host_->conflict();
  }
  host_->probe_done();
  if (conflict) {
    ++stats_.declines;
    ++conflicts_;
    request_fields f = make_fields(message_type::decline, next_xid());
    f.requested = lease_.address;
    f.server_id = lease_.server;
    co_await send(f, {io::ipv4_address::broadcast(), server_port});
    lose_lease(); // also the stored address, which may be the one in use
    const time::duration pause =
        conflicts_ >= cfg_.max_conflicts ? cfg_.rate_limit_interval : cfg_.decline_wait;
    restart_at_ = timers_->now() + pause;
    co_return;
  }
  conflicts_ = 0; // MAX_CONFLICTS counts conflicts since the last address that held
  if (timers_->now() >= lease_.obtained + lease_.lease_time) { // it ran out meanwhile
    ++stats_.expirations;
    lose_lease();
    co_return;
  }
  bind();
  set_state(state::bound);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
time::duration
client<Socket, Timers, Host, Store, Frames>::random_between(time::duration lo,
                                                            time::duration hi) noexcept {
  if (hi <= lo)
    return lo;
  return lo + time::microseconds(rng_.between(0, (hi - lo).ns / 1000));
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::do_reboot(std::allocator_arg_t,
                                                                       state_frames&,
                                                                       io::cancel_token stop) {
  ++stats_.reboots;
  const std::uint32_t xid = next_xid();
  const time::instant started = timers_->now();
  const io::ipv4_address known = lease_.address;
  for (unsigned attempt = 0; attempt < cfg_.request_attempts && !stop.requested(); ++attempt) {
    ++stats_.requests;
    request_fields f = make_fields(message_type::request, xid);
    f.requested = known;
    f.hostname = cfg_.hostname;
    f.secs = secs_since(started);
    request_sent_ = timers_->now();
    const bool sent = co_await send(f, {io::ipv4_address::broadcast(), server_port});
    expect_answer(sent, xid);
    const time::instant until = timers_->now() + backoff(attempt);
    if constexpr (wait_host<Host>)
      host_->waiting({.what = wait::on::answer, .until = until});
    while (!stop.requested()) {
      auto m = co_await receive(xid, until, stop);
      if (!m)
        break;
      if (*m->type == message_type::ack && take_ack(*m, known)) {
        if (bound_) {
          bind(); // same address, new times
          set_state(state::bound);
        } else {
          set_state(state::probing);
        }
        co_return;
      }
      if (*m->type == message_type::nak) {
        ++stats_.naks;
        ++refusals_;
        lose_lease();
        co_return;
      }
    }
  }
  if (stop.requested())
    co_return;
  if (bound_ && timers_->now() < lease_.obtained + lease_.lease_time) {
    set_state(state::bound);
    co_return;
  }
  if (bound_) {
    lose_lease();
    co_return;
  }
  // No server confirmed the stored address and none refused it: DISCOVER asks for it, and
  // it stays stored until one gives another.
  set_state(state::init);
}

template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host, lease_store Store,
          class Frames>
vtr::task<void> client<Socket, Timers, Host, Store, Frames>::do_bound(std::allocator_arg_t,
                                                                      state_frames&,
                                                                      io::cancel_token stop) {
  const time::instant t1 = lease_.obtained + lease_.t1, t2 = lease_.obtained + lease_.t2,
                      expiry = lease_.obtained + lease_.lease_time;
  co_await wait_out(t1, stop);
  if (stop.requested())
    co_return;
  const std::uint32_t xid = next_xid();
  while (!stop.requested()) {
    const time::instant now = timers_->now();
    if (now >= expiry) {
      ++stats_.expirations;
      lose_lease();
      co_return;
    }
    const bool rebinding = now >= t2;
    set_state(rebinding ? state::rebinding : state::renewing);
    ++(rebinding ? stats_.rebinds : stats_.renewals);
    request_fields f = make_fields(message_type::request, xid);
    f.ciaddr = lease_.address;
    request_sent_ = now;
    co_await send(f, rebinding ? io::ipv4_endpoint{io::ipv4_address::broadcast(), server_port}
                               : io::ipv4_endpoint{lease_.server, server_port});
    // RFC 2131 4.4.5: wait half the remaining time to T2 (or expiry), with a least wait.
    const time::instant limit = rebinding ? expiry : t2;
    time::duration wait{(limit - now).ns / 2};
    if (wait < least_renewal_wait)
      wait = std::min<time::duration>(least_renewal_wait, limit - now);
    const time::instant until = now + wait;
    if constexpr (wait_host<Host>) // a renewal's or a rebind's
      host_->waiting({.what = dhcp::wait::on::answer, .until = until});
    while (!stop.requested()) {
      auto m = co_await receive(xid, until, stop);
      if (!m)
        break;
      if (*m->type == message_type::ack && take_ack(*m, lease_.address)) {
        bind();
        set_state(state::bound);
        co_return;
      }
      if (*m->type == message_type::nak) {
        ++stats_.naks;
        ++refusals_;
        lose_lease();
        co_return;
      }
    }
  }
}

} // namespace vtr::dhcp
