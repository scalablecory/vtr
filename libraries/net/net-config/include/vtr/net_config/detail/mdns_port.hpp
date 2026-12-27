// The machine's place in the local network's conversation about names: UDP port 5353, which can
// be bound once on a stack, and the group 224.0.0.251 (RFC 6762). machine_name has one, which
// its browsers share, and a lone_service_browser has its own.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/neighbors/name_state.hpp>
#include <vtr/neighbors/neighbor_address.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

[[nodiscard]] inline random::key next_key(random::generator& seeds) noexcept {
  const std::uint64_t first = seeds.next();
  return {first, seeds.next()};
}

class mdns_listener;

class mdns_port {
public:
  mdns_port(const mdns_port&) = delete;
  mdns_port& operator=(const mdns_port&) = delete;

  // The address of `name`, "grinder.local", from whoever answers first: asked for now, a
  // second later, and then with pauses that double, until `stop`, and then `canceled`. It
  // needs no run(). A machine without an address looks for one of its own each second.
  // Throws: `invalid_argument` for what is no name under .local, `out_of_space` when there is
  // no memory for the wait, or no place for a socket in the stack.
  // It asks for IPv4 addresses alone, as the stack takes no part in the names of IPv6.
  [[nodiscard]] task<io::outcome<neighbor_address>> find(const char* name,
                                                         io::cancel_token stop = {}) {
    return ask_for(name_under_local(name), stop);
  }
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  [[nodiscard]] auto find(const char* name, time::duration limit, io::cancel_token stop = {}) {
    return io::within(*loop_, limit, stop,
                      [this, wanted = name_under_local(name)](io::cancel_token either) {
                        return ask_for(wanted, either);
                      });
  }

  // For a service_source alone.
  [[nodiscard]] exec::executor& port_loop() const noexcept { return *loop_; }
  [[nodiscard]] random::key port_key() noexcept { return new_key(); }
  // The machine may be in another network, or missed what was said in this one.
  inline void tell_returned() noexcept;

protected:
  using socket_type = legacy::udp_socket;

  // Throws: `state_conflict` (`address_in_use`) when the port is taken, `out_of_space` when
  // the stack has no place for a socket or for a group.
  mdns_port(stack& machine, exec::executor& loop, buffer_pool& buffers, const random::key& seed)
      : machine_(&machine), loop_(&loop), buffers_(&buffers), seeds_(seed),
        socket_(open(machine, mdns::port)) {
    if (!machine.join_group(mdns::group))
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  }
  ~mdns_port() {
    VTR_ASSERT(first_ == nullptr); // a browser goes before the machine_name that it is made of
    machine_->leave_group(mdns::group);
  }

  [[nodiscard]] stack& machine() const noexcept { return *machine_; }
  [[nodiscard]] buffer_pool& buffers() const noexcept { return *buffers_; }
  [[nodiscard]] socket_type& socket() noexcept { return socket_; }
  [[nodiscard]] random::key new_key() noexcept { return next_key(seeds_); }

  // A message that another machine sent to the group, for the browsers.
  inline void tell_heard(std::span<const std::byte> message, io::ipv4_address from) noexcept;
  // The machine has another address now, or none.
  inline void tell_address() noexcept;

private:
  friend class mdns_listener;

  static socket_type open(stack& machine, std::uint16_t port) {
    udp_socket socket = machine.udp_bind(port);
    socket.set_ttl(255); // RFC 6762 11
    return socket_type(std::move(socket));
  }

  task<io::outcome<neighbor_address>> ask_for(dns::name wanted, io::cancel_token stop) {
    // From a port of its own, so that the answers come to it alone (RFC 6762 5.1, 6.7).
    socket_type socket = open(*machine_, 0);
    time::duration pause = time::seconds(1);
    while (!stop.requested()) {
      const time::instant end = loop_->now() + pause;
      if (vtr::lease question = buffers_->try_acquire();
          !question.empty() && !machine_->interface().address.is_any()) {
        dns::writer w(question.spare());
        w.write_header({.qdcount = 1});
        w.write_question(wanted, dns::type_a, dns::class_in);
        question.commit(static_cast<std::uint32_t>(w.size()));
        const auto sent = co_await socket.send_to(std::move(question), {mdns::group, mdns::port});
        if (sent.status)
          pause = std::min(pause * 2, time::seconds(3600));
      }
      while (loop_->now() < end && !stop.requested()) {
        vtr::lease buffer = buffers_->try_acquire();
        if (buffer.empty()) {
          (void)co_await loop_->sleep_until(end, stop);
          break;
        }
        io::linked_cancel_source late(stop);
        exec::executor::deadline timer(*loop_, late.source(), end);
        const auto got = co_await socket.receive_from(std::move(buffer), late.token());
        if (!got.status) { // the pause is over; or the stack fails, and that is waited out
          (void)co_await loop_->sleep_until(end, stop);
          break;
        }
        const io::ipv4_endpoint from = got.status->source;
        if (from.port() != mdns::port || !machine_->interface().on_link(from.address()))
          continue;
        if (const auto address = mdns::address_in(got.buffer.bytes(), wanted))
          co_return neighbor_address(*address);
      }
    }
    co_return std::unexpected(io::error::canceled);
  }

  stack* machine_;
  exec::executor* loop_;
  buffer_pool* buffers_;
  random::generator seeds_;
  mdns_listener* first_ = nullptr; // the browsers, in no order
  socket_type socket_;
};

// Who follows what is said on a port, for as long as it exists: a service_browser.
class mdns_listener {
public:
  mdns_listener(const mdns_listener&) = delete;
  mdns_listener& operator=(const mdns_listener&) = delete;

protected:
  // What the port calls, given the listener. Two functions and not virtual ones, which would
  // bring a destructor of their own into every image.
  struct calls {
    // A message that another machine of this network sent to the group.
    void (*heard)(mdns_listener&, std::span<const std::byte> message,
                  io::ipv4_address from) noexcept;
    // The machine may have another address now, or none; or it `returned`.
    void (*link_changed)(mdns_listener&, bool returned) noexcept;
  };
  // `told` lives as long as the program.
  mdns_listener(mdns_port& port, const calls& told) noexcept
      : port_(&port), told_(&told), next_(port.first_) {
    port.first_ = this;
  }
  ~mdns_listener() {
    mdns_listener** at = &port_->first_;
    while (*at != this)
      at = &(*at)->next_;
    *at = next_;
  }

  // The machine's one link, as a neighborhood has them, with its IPv4 address alone.
  [[nodiscard]] link_info own_link(std::uint32_t returns) const noexcept {
    const auto& at = port_->machine().interface();
    return {.number = 1, .returns = returns, .ipv4 = at.address, .ipv4_prefix = at.prefix_length};
  }
  [[nodiscard]] buffer_pool& buffers() const noexcept { return port_->buffers(); }
  // To the group.
  [[nodiscard]] auto send(vtr::lease message) {
    return port_->socket().send_to(std::move(message), {mdns::group, mdns::port});
  }
  [[nodiscard]] static exec::executor& loop_of(mdns_port& port) noexcept { return *port.loop_; }

private:
  friend class mdns_port;

  mdns_port* port_;
  const calls* told_;
  mdns_listener* next_;
};

inline void mdns_port::tell_heard(std::span<const std::byte> message,
                                  io::ipv4_address from) noexcept {
  if (first_ == nullptr || !machine_->interface().on_link(from)) // (RFC 6762 11)
    return;
  for (mdns_listener* l = first_; l != nullptr; l = l->next_)
    l->told_->heard(*l, message, from);
}
inline void mdns_port::tell_address() noexcept {
  for (mdns_listener* l = first_; l != nullptr; l = l->next_)
    l->told_->link_changed(*l, false);
}
inline void mdns_port::tell_returned() noexcept {
  for (mdns_listener* l = first_; l != nullptr; l = l->next_)
    l->told_->link_changed(*l, true);
}

} // namespace vtr::net::detail
