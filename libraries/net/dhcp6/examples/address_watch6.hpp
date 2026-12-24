// For your program to take: a host that cleans up after the client, waiting for the machine's
// address, and words for why there is none.
#pragma once

#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>

// guide: host
// Gives each address to the machine's network stack. Make it before the client: it goes after
// the client then, and leaves the stack without either.
class tidy_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit tidy_host(vtr::net::stack& machine) : dhcp6_host_adapter(machine), machine_(&machine) {}
  tidy_host(const tidy_host&) = delete;
  tidy_host& operator=(const tidy_host&) = delete;
  ~tidy_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
    if (lease_)
      dhcp6_host_adapter::unbind(*lease_); // the client ended by an exception
  }
  void bind(const vtr::dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    lease_ = lease;
  }
  void unbind(const vtr::dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    lease_.reset();
  }

private:
  vtr::net::stack* machine_;
  std::optional<vtr::dhcp6::lease> lease_;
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
    if (more(&stats::receive_no_buffer))
      return "this machine has no buffer free";
    if (more(&stats::receive_errors))
      return "this machine's network stack fails to receive";
    if (more(&stats::declines))
      return "a neighbor has the address, or our stack has no room for it";
    if (client_->current() == state::checking)
      return "we have one, and are checking that nobody else uses it";
    if (more(&stats::advertises) || client_->current() == state::requesting)
      return "a server offers an address, but does not give it";
    if (more(&stats::ignored))
      return "a server answers, but has no address for us";
    return nullptr;
  }
  const Client* client_;
  vtr::exec::executor* loop_;
  vtr::dhcp6::client_stats before_;
  vtr::time::instant since_;
  const char* last_ = "no server has answered yet";
};
// guide: end
