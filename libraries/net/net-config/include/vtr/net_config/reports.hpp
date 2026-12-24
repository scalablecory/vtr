// The hooks through which the native stack tells a client what it must know, as objects: set
// while the object lives, and taken back when it goes (decision 0244 item 5). For a program
// that runs dhcp::client or dhcp6::client itself; leased_address and any_address6 have them.
//
// The stack has one place for each hook. Of two reports on one stack the second takes the
// first one's place, nothing says so, and whichever goes first clears it.
#pragma once

#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net {

// Tells `client.address_lost()` when another machine has taken the address (RFC 5227 2.4).
class address_loss_report {
public:
  // Both must outlive this.
  template <class Client>
  address_loss_report(stack& machine, Client& client) noexcept : machine_(&machine) {
    report_address_loss(machine, client);
  }
  address_loss_report(const address_loss_report&) = delete;
  address_loss_report& operator=(const address_loss_report&) = delete;
  ~address_loss_report() { machine_->set_address_lost_hook(nullptr, nullptr); }

private:
  stack* machine_;
};

// Tells `client.mode_changed()` when the routers' Managed or Other flag changes, so that a
// client that had nothing to do begins.
class router_flags_report {
public:
  // Both must outlive this.
  template <class Client>
  router_flags_report(stack& machine, Client& client) noexcept : machine_(&machine) {
    report_router_flags(machine, client);
  }
  router_flags_report(const router_flags_report&) = delete;
  router_flags_report& operator=(const router_flags_report&) = delete;
  ~router_flags_report() { machine_->set_router_flags_hook(nullptr, nullptr); }

private:
  stack* machine_;
};

} // namespace vtr::net
