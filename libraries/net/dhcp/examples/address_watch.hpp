// For your program to take: waiting for the machine's address, and words for why there is none.
#pragma once

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/sync/sync.hpp>

// guide: watch
// Gives each address to the machine's network stack, and wakes who waits for one.
class address_watch : public vtr::net::dhcp_host_adapter {
public:
  address_watch(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), loop_(&loop), there_(loop), gone_(loop) {
    gone_.set();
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

  // Waits until there is an address, or until there is none; false when `limit` came first.
  vtr::task<bool> wait_for_address(vtr::time::duration limit) { return wait(there_, limit); }
  vtr::task<bool> wait_for_loss(vtr::time::duration limit) { return wait(gone_, limit); }

private:
  vtr::task<bool> wait(vtr::sync::event& event, vtr::time::duration limit) {
    vtr::io::cancel_source late;
    vtr::exec::executor::deadline timer(*loop_, late, loop_->now() + limit);
    (void)co_await event.wait(late.token());
    co_return event.is_set();
  }
  vtr::exec::executor* loop_;
  vtr::sync::event there_, gone_;
};
// guide: end

// guide: why
// Why no address came between two moments, from what the client had counted at each.
inline const char* why_no_address(const vtr::dhcp::client_stats& before,
                                  const vtr::dhcp::client_stats& now) {
  if (now.send_no_buffer != before.send_no_buffer ||
      now.receive_no_buffer != before.receive_no_buffer)
    return "this machine has no buffer free";
  if (now.declines != before.declines)
    return "another machine uses the address that we were given";
  if (now.naks != before.naks)
    return "the server offers an address, then refuses it";
  if (now.acks != before.acks)
    return "we have one, and are checking that nobody else uses it";
  if (now.offers != before.offers)
    return "a server offers an address, but does not confirm it";
  if (now.ignored != before.ignored)
    return "messages come, but no offer that we can use";
  return "no server answers";
}
// guide: end
