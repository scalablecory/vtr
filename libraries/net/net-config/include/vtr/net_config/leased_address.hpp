// net::leased_address: an IPv4 address from a DHCP server, for a machine on the native stack
// (decision 0248):
//
//   net::leased_address address(machine, loop, {.seed = secret, .hostname = "coffee-machine"});
//   ... beside the program's work: address.run(stop)
//   const auto mine = co_await address.wait_for_address(time::seconds(20), stop);
//
// It has the client's port, buffers and hook, and gives them back when it goes. The first
// buffer is taken when the first message goes out.
#pragma once

#include <vtr/allocators/pages.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/net_config/detail/dhcp_part.hpp>
#include <vtr/net_config/reports.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::net {

// What a leased_address is made with.
struct leased_address_config {
  // From the machine's entropy source: it makes the messages' numbers and times hard to guess.
  // No default, so forgetting it does not compile.
  random::key seed;
  // What the server may list the machine as: letters, digits, hyphens and dots, 63 at most.
  // Copied. Null: no name.
  const char* hostname = nullptr;
  // Whether run() gives the address back to the server when it is stopped.
  bool release_on_stop = true;

  // Refuses a host name that is not as above.
  [[nodiscard]] constexpr bool valid() const noexcept { return detail::valid_host_name(hostname); }
};

// `Pages`: where the messages' buffers come from.
template <alloc::allocator Pages = alloc::pages>
class basic_leased_address
    : public detail::address_waits<basic_leased_address<Pages>, address_state> {
  using waits = detail::address_waits<basic_leased_address<Pages>, address_state>;

public:
  // `machine` and `loop` must outlive this. Nothing goes out before run().
  // Throws: `state_conflict` (`address_in_use`) when the stack's DHCP client port is taken, by
  // another address object for one; `out_of_space` when the stack has no place for a socket;
  // `invalid_argument` for a host name that is not allowed.
  basic_leased_address(stack& machine, exec::executor& loop, const leased_address_config& config,
                       Pages pages = {})
      : waits(loop, config), client_(machine, loop, this->changed(), config.seed, config.hostname,
                                     config.release_on_stop, pages),
        loss_(machine, client_) {}

  // Gets an address and keeps it until `stop`; then gives it back, which takes up to 7 s when
  // the address was still being checked. May run again after it has ended, one at a time.
  // Throws: `out_of_space` when there is no memory for a frame, and what the client throws.
  // The machine has no address then, and every wait ends.
  task<void> run(io::cancel_token stop) {
    client_.start();
    const typename waits::running until_the_end(*this);
    co_await client_.run(stop);
  }

  // The address, whose it is, why there is none, and the name server that came with it.
  [[nodiscard]] address_state now() const noexcept {
    return this->is_running() ? client_.state() : address_state{};
  }

  // The machine may have been carried to another network: lets go of the address, which may be
  // of no use there, and asks as at the start. Open connections end. Nothing without a run().
  void cable_in() noexcept {
    if (this->is_running())
      client_.start_over();
  }
  // The cable was out for a moment, and the machine is most likely where it was: keeps the
  // address, and what is open, and asks the server whether it still holds (RFC 2131 3.2). A
  // server that says no takes it away; when nobody answers it is kept until its time is over.
  void cable_back() noexcept {
    if (this->is_running())
      client_.confirm();
  }
  // The card has another hardware address: the machine is another client to a server (RFC 2131 2),
  // so it lets go of the address and asks for one. The stack's set_mac comes after this.
  void new_mac(io::mac_address mac) noexcept { client_.new_mac(mac); }
  // How often a server has given or confirmed an address.
  [[nodiscard]] std::uint32_t leases() const noexcept { return client_.leases(); }

private:
  detail::dhcp_part<dhcp_host_adapter, Pages> client_;
  address_loss_report loss_;
};
using leased_address = basic_leased_address<>;

} // namespace vtr::net
