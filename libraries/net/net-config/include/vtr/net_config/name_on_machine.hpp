// net::machine_name on a net::machine: a program that gives its computer a name under .local on a
// system's network (vtr/neighbors/machine_name.hpp) does it with the same lines on a computer
// without an operating system (decision 0261):
//
//   net::machine_name name(net, {.hostname = "coffee"}, page);
//   ... beside the program's work: name.run(stop)
//   const auto grinder = co_await name.find("grinder.local");
//
// It is machine_name.hpp's, on the machine's stack, with random numbers from its board. Two
// things are otherwise than on a system: nobody shares port 5353 here, so that a second
// machine_name throws, and it is found, and finds others, over IPv4 alone.
//
// With net::run_on_every_core one core has the name for the machine, `if (net.core().first())`:
// several with the same one would not hear each other.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstring>
#include <expected>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/neighbors/name_state.hpp>
#include <vtr/neighbors/neighbor_address.hpp>
#include <vtr/net_config/detail/cable_watch.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// The class of vtr/neighbors/name_state.hpp for a net::machine.
template <std::size_t Services, alloc::allocator Pages, machine_card Card>
class machine_name<Services, Pages, machine<Card>> : public machine_name<Services, Pages> {
  using on_stack = machine_name<Services, Pages>;

public:
  // `net` and the services' texts must outlive this; the services themselves and the host name
  // are copied. Nothing goes out before run().
  // Throws: `invalid_argument` with an mdns::text_error for a name, type or text that is not
  // allowed; `state_conflict` (`address_in_use`) when port 5353 is taken; `io_failure` when the
  // board has no random numbers; `out_of_space` when the stack has no place for a socket.
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(machine<Card>& net, const name_options& options, const S&... services)
      : machine_name(net, options, Pages{}, services...) {}
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(machine<Card>& net, const name_options& options, Pages pages, const S&... services)
      : on_stack(net.tcp_ip(), net.loop(),
                 {.seed = random::make_key(net.entropy()), .hostname = options.hostname}, pages,
                 services...),
        net_(&net) {}

  // As machine_name.hpp's, and asks for the name again whenever the cable was out, for the
  // machine may be in another network, or missed what was said in this one (RFC 6762 10.2).
  task<void> run(io::cancel_token stop) {
    co_await exec::with_scope(stop, [this](exec::open_scope& scope) { return beside(scope); });
  }

  // As there, for ten seconds at most if no limit is given.
  auto wait_for_name(time::duration limit, io::cancel_token stop = {}) {
    return on_stack::wait_for_name(limit, stop);
  }
  auto wait_for_name(io::cancel_token stop = {}) { return wait_for_name(name_limit, stop); }

  // As there, for three seconds at most if no limit is given. The machine finds itself, too.
  [[nodiscard]] auto find(const char* name, time::duration limit, io::cancel_token stop = {}) {
    return io::within(this->loop(), limit, stop,
                      [this, name, wanted = name_under_local(name)](io::cancel_token either) {
                        return found(name, wanted, either);
                      });
  }
  [[nodiscard]] auto find(const char* name, io::cancel_token stop = {}) {
    return find(name, find_limit, stop);
  }

  [[nodiscard]] bool has_cable() const noexcept { return net_->has_cable(); } // the machine's

private:
  task<void> beside(exec::open_scope& scope) {
    scope.start(detail::each_time_cable_is_in(*net_, [this] { this->cable_in(); }, scope.token()));
    co_await on_stack::run(scope.token()); // ends when that is stopped, and then both do
  }
  // `name` is read until the first message has gone.
  task<io::outcome<neighbor_address>> found(const char* name, dns::name wanted,
                                            io::cancel_token stop) {
    // What the stack sends to a group does not come back to it.
    if (const char* const mine = this->name(); mine != nullptr) {
      dns::name own;
      char text[mdns::max_hostname + 32];
      const std::size_t size = std::strlen(mine);
      std::memcpy(text, mine, size);
      std::memcpy(text + size, ".local", 7);
      if (own.assign(text) && equal(own, wanted))
        co_return neighbor_address(net_->tcp_ip().interface().address);
    }
    co_return co_await on_stack::find(name, stop);
  }

  machine<Card>* net_;
};
template <machine_card Card, class... S>
machine_name(machine<Card>&, const name_options&, const S&...)
    -> machine_name<sizeof...(S), alloc::pages, machine<Card>>;
// On one of a machine's cores (every_core.hpp).
template <detail::made_from_machine Net, class... S>
machine_name(Net&, const name_options&, const S&...)
    -> machine_name<sizeof...(S), alloc::pages, machine<typename Net::card_type>>;

} // namespace vtr::net
