// For your program to take: a host that cleans up after the client, waiting for the machine's
// address, and words for why there is none.
#pragma once

#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>

// guide: host
// Gives each address to the machine's network stack. Make it before the client: it goes after
// the client then, and the stack no longer tells the client.
class tidy_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit tidy_host(vtr::net::stack& machine) : dhcp6_host_adapter(machine), machine_(&machine) {}
  tidy_host(const tidy_host&) = delete;
  tidy_host& operator=(const tidy_host&) = delete;
  ~tidy_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
  }

private:
  vtr::net::stack* machine_;
};
// guide: end

// guide: wait
// Whether the machine has an address that it may use. While the client is still checking that
// no neighbor uses it, it may not.
template <class Client>
bool has_address(const Client& client) {
  return client.bound() && client.current() != vtr::dhcp6::state::checking;
}

// Waits until has_address() is `wanted`; false when `limit` or `stop` came first.
template <class Client>
vtr::task<bool> wait_for_address(const Client& client, vtr::exec::executor& loop,
                                 vtr::time::duration limit, vtr::io::cancel_token stop,
                                 bool wanted = true) {
  const vtr::time::instant end = loop.now() + limit;
  while (has_address(client) != wanted) {
    if (loop.now() >= end || stop.requested())
      co_return false;
    (void)co_await loop.sleep_for(vtr::time::milliseconds(250), stop); // there is no event for it
  }
  co_return true;
}
// guide: end

// guide: why
// Says why there is no address. Make one where the wait begins, and ask it now and then.
template <class Client>
class trouble_log {
public:
  trouble_log(const Client& client, vtr::exec::executor& loop)
      : client_(&client), loop_(&loop), before_(client.stats()), since_(loop.now()) {}

  const char* why() {
    using vtr::dhcp6::state;
    if (client_->current() == state::idle)
      return "no router has told us to ask for one";
    if (client_->current() == state::information)
      return "the router has told us to ask for the name servers alone";
    const char* news = met();
    // The client may pause for 66 minutes. Only silence that is longer means anything.
    if (news == nullptr && loop_->now() - since_ > vtr::time::seconds(4000))
      news = "no server answers";
    if (news != nullptr) {
      last_ = news;
      before_ = client_->stats();
      since_ = loop_->now();
    }
    return last_;
  }

private:
  // What the client has met since the last news; null for nothing.
  const char* met() const {
    using stats = vtr::dhcp6::client_stats;
    using vtr::dhcp6::state;
    const auto more = [this](auto count) { return client_->stats().*count != before_.*count; };
    if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
      return "this machine has no buffer free";
    if (more(&stats::send_short_buffer))
      return "this machine's buffers are too short";
    if (more(&stats::send_errors) || more(&stats::receive_errors))
      return "this machine's network stack fails to send or to receive";
    if (more(&stats::address_refused))
      return "this machine's network stack has no room for another address";
    if (more(&stats::declines))
      return "a neighbor has the address that we were given";
    if (client_->current() == state::checking)
      return "we have one, and are checking that nobody else uses it";
    if (more(&stats::no_addresses))
      return "a server answers, but has no address for us";
    if (more(&stats::advertises) || client_->current() == state::requesting)
      return "a server offers an address, but does not give it";
    if (more(&stats::ignored))
      return "messages come, but none that we can use";
    return nullptr;
  }
  const Client* client_;
  vtr::exec::executor* loop_;
  vtr::dhcp6::client_stats before_;
  vtr::time::instant since_;
  const char* last_ = "no server has answered yet";
};
// guide: end

// guide: report
// Tells of each address that comes or goes, and without one, why: after 10 s, and then every
// ten minutes.
template <class Client>
vtr::task<void> report(const Client& client, vtr::exec::executor& loop,
                       vtr::io::cancel_token stop) {
  using vtr::time::seconds;
  const auto say = [&loop, began = loop.now()](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>((loop.now() - began).ns) * 1e-9, what,
                which);
    std::fflush(stdout);
  };
  while (!stop.requested()) {
    trouble_log trouble(client, loop);
    vtr::time::duration patience = seconds(10);
    while (!co_await wait_for_address(client, loop, patience, stop)) {
      if (stop.requested())
        co_return;
      say(trouble.why());
      patience = seconds(600);
    }
    say("the address is ", vtr::io::text(client.current_lease().address).c_str());

    while (has_address(client) && !stop.requested())
      (void)co_await wait_for_address(client, loop, seconds(3600), stop, false);
    if (!stop.requested())
      say("the address is gone");
  }
}
// guide: end
