// A UDP port that several cores of a made-up machine have (made_up_shared_socket.hpp).
#include <vtr/net/testing/made_up_shared_socket.hpp>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/failure.hpp>

namespace vtr::net::testing {

namespace detail {

std::uint16_t made_up_udp_ports::shown_of(std::uint16_t own) {
  const auto it = shown.find(own);
  return it != shown.end() ? it->second : own;
}
std::uint16_t made_up_udp_ports::own_of(std::uint16_t seen) {
  for (const auto& [own, now] : shown)
    if (now == seen)
      return own;
  return shown.contains(seen) ? 0 : seen;
}

made_up_udp_port::made_up_udp_port(exec::executor& loop, made_up_socket socket)
    : loop_(&loop), socket_(std::move(socket)), room_(65536), takes_(take(*this)) {
  takes_.handle().resume();
}

made_up_udp_port::member& made_up_udp_port::join() {
  member& one = all_.emplace_back(*loop_);
  here_.push_back(&one);
  return one;
}

void made_up_udp_port::leave(member& one) noexcept {
  std::erase(here_, &one);
  one.closed = true;
  one.waiting.wake_all();
  if (here_.empty())
    socket_.close(); // which ends `takes_`, at the loop's next turn at the latest
}

task<void> made_up_udp_port::take(made_up_udp_port& me) {
  for (;;) {
    arrival next{std::unexpected(io::error::canceled), {}};
    try {
      auto got = co_await me.socket_.receive_from(lease::borrow(me.room_));
      const auto bytes = got.buffer.bytes();
      next = {got.status, {bytes.begin(), bytes.end()}};
    } catch (const state_conflict&) { // closed
      co_return;
    }
    if (me.here_.empty())
      co_return;
    member* to = me.sent_last_; // an error is of a datagram that it sent
    if (next.what) {
      const io::ipv6_endpoint from = next.what->source;
      next.what->source = {from.address(), made_up_udp_ports::shown_of(from.port())};
      const std::size_t hash = made_up_udp_ports::hash ? made_up_udp_ports::hash(next.what->source)
                                                       : next.what->source.port();
      to = me.here_[hash % me.here_.size()];
    }
    if (to == nullptr || to->closed)
      continue;
    to->there.push_back(std::move(next));
    to->waiting.wake_one();
  }
}
made_up_socket& made_up_udp_port::sends(member* one) noexcept {
  sent_last_ = one;
  return socket_;
}

namespace {
made_up_udp_port& port_at(made_up_network& net, const io::ipv6_endpoint& at) {
  for (made_up_udp_port& one : made_up_udp_ports::all)
    if (one.open_at(at.port()))
      return one;
  return made_up_udp_ports::all.emplace_back(net.loop(), net.bind(at));
}
} // namespace

} // namespace detail

made_up_shared_socket::made_up_shared_socket(made_up_network& net, const io::ipv6_endpoint& at)
    : port_(&detail::port_at(net, at)), mine_(&port_->join()) {}

void made_up_shared_socket::close() noexcept {
  if (port::member* const mine = std::exchange(mine_, nullptr))
    port_->leave(*mine);
}

io::completion<io::datagram_info<io::ipv6_endpoint>>
made_up_shared_socket::receiving::await_resume() {
  if (w.canceled)
    return {std::unexpected(io::error::canceled), std::move(room_)};
  if (from_ == nullptr || from_->closed)
    io::raise_failure(io::error::closed);
  const port::arrival next = std::move(from_->there.front());
  from_->there.pop_front();
  if (!next.what)
    return {next.what, std::move(room_)};
  auto what = *next.what;
  const std::size_t size = std::min<std::size_t>(next.bytes.size(), room_.tailroom());
  if (size != 0) // an empty datagram has no address to copy from
    std::memcpy(room_.spare().data(), next.bytes.data(), size);
  room_.commit(size);
  what.truncated |= size < next.bytes.size();
  what.size = size;
  return {what, std::move(room_)};
}

} // namespace vtr::net::testing
