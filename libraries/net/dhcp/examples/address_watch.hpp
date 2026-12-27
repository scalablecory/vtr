// For your program to take: waiting for the machine's address, and words for why there is none.
#pragma once

#include <cstdio>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/sync/sync.hpp>

// guide: watch
// Gives each address to the machine's network stack, and wakes who waits for one. Make it
// before the client: it goes after the client then, and the stack no longer tells the client.
class address_watch : public vtr::net::dhcp_host_adapter {
public:
  address_watch(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), machine_(&machine), loop_(&loop), there_(loop), gone_(loop) {
    gone_.set();
  }
  address_watch(const address_watch&) = delete;
  address_watch& operator=(const address_watch&) = delete;
  ~address_watch() {
    machine_->set_address_lost_hook(nullptr, nullptr); // report_address_loss set it
  }
  void bind(const vtr::dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    gone_.reset();
    there_.set();
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    there_.reset();
    gone_.set();
  }

  // Wait until there is an address, or until there is none. False when `limit` or `stop` came
  // first.
  vtr::task<bool> wait_for_address(vtr::time::duration limit, vtr::io::cancel_token stop) {
    return wait(there_, loop_->now() + limit, stop);
  }
  vtr::task<bool> wait_for_loss(vtr::io::cancel_token stop) {
    return wait(gone_, vtr::time::instant::max(), stop);
  }

private:
  vtr::task<bool> wait(vtr::sync::event& event, vtr::time::instant end,
                       vtr::io::cancel_token stop) {
    while (!event.is_set() && !stop.requested() && loop_->now() < end) {
      vtr::io::linked_cancel_source late(stop);
      vtr::exec::executor::deadline timer(*loop_, late.source(), end);
      (void)co_await event.wait(late.token());
    }
    co_return event.is_set();
  }
  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  vtr::sync::event there_, gone_;
};
// guide: end

// guide: why
// Why no address came, from what the client does now and what it has counted since `before`.
template <class Client>
const char* why_no_address(const vtr::dhcp::client_stats& before, const Client& client) {
  using stats = vtr::dhcp::client_stats;
  using vtr::dhcp::state;
  const auto more = [&](auto counter) { return client.stats().*counter != before.*counter; };

  if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
    return "this machine has no buffer free";
  if (more(&stats::send_short_buffer))
    return "this machine's buffers are too short";
  if (more(&stats::send_errors) || more(&stats::receive_errors))
    return "this machine's network stack fails to send or to receive";
  if (more(&stats::declines))
    return "another machine uses the address that we were given";
  if (more(&stats::naks))
    return "a server refuses the address that it offered, or that we had";
  if (more(&stats::unusable_acks))
    return "a server confirms an address that no machine can use";
  if (more(&stats::expirations))
    return "the loan is over before we have checked the address";
  if (more(&stats::acks))
    return "we have one, and are checking that nobody else uses it";
  if (more(&stats::offers) || client.current() == state::requesting)
    return "a server offers an address, but does not confirm it";
  if (client.current() == state::rebooting)
    return "no server confirms the address that we had before";
  if (more(&stats::ignored))
    return "messages come, but no offer that we can use";
  if (!more(&stats::discovers))
    return "nothing new: the client waits before it asks again";
  return "no server answers";
}
// guide: end

// guide: report
// Tells of each address that comes or goes, and without one, why: after 8 s, and then every
// 90 s. The client pauses for up to 65 s between two attempts, so each 90 s hold one.
template <class Client>
vtr::task<void> report(const Client& client, address_watch& address, vtr::exec::executor& loop,
                       vtr::io::cancel_token stop) {
  const auto say = [&loop, began = loop.now()](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>((loop.now() - began).ns) * 1e-9, what,
                which);
    std::fflush(stdout);
  };
  while (!stop.requested()) {
    vtr::dhcp::client_stats before = client.stats();
    vtr::time::duration patience = vtr::time::seconds(8);
    while (!co_await address.wait_for_address(patience, stop)) {
      if (stop.requested())
        co_return;
      say(why_no_address(before, client));
      before = client.stats();
      patience = vtr::time::seconds(90);
    }
    say("the address is ", vtr::io::text(client.lease().address).c_str());

    if (co_await address.wait_for_loss(stop))
      say("the address is gone");
  }
}
// guide: end
