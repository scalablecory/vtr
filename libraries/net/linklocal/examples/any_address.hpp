// For your program to take: an address from a DHCP server, and one of the machine's own while no
// server gives any.
#pragma once

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/sync.hpp>

// guide: any
// Gets the machine an address and keeps one: a server's, or its own while there is no server.
class any_address {
public:
  // Waits `patience` for a server before it takes an address of its own. The two secrets come
  // from the machine's entropy, each by itself. `machine`, `card` and `loop` must outlive this.
  // Throws what udp_bind throws when the client's port is taken.
  template <class Card>
  any_address(vtr::net::stack& machine, Card& card, vtr::exec::executor& loop,
              vtr::random::key secret, vtr::random::key other_secret,
              vtr::time::duration patience = vtr::time::seconds(10))
      : machine_(&machine), loop_(&loop), patience_(patience), changed_(loop), lease_news_(loop),
        socket_(machine.udp_bind(vtr::dhcp::client_port)),
        dhcp_side_(machine, changed_, lease_news_),
        client_(socket_, loop, dhcp_side_, machine.mac(), buffers_, {.seed = secret}),
        own_side_(machine, changed_),
        agent_(loop, own_side_, {.seed = other_secret, .mac = machine.mac()}) {
    vtr::net::attach_device<&vtr::linklocal::broadcast_link_local_arp>(machine, card);
    machine.set_address_lost_hook(
        [](void* self) noexcept { static_cast<any_address*>(self)->lost(); }, this);
  }
  any_address(const any_address&) = delete;
  any_address& operator=(const any_address&) = delete;
  ~any_address() {
    machine_->set_address_lost_hook(nullptr, nullptr);
    own_side_.unbind(); // both are gone already after a run that has ended in good order
    if (dhcp_side_.leased())
      dhcp_side_.unbind();
  }

  // Until `stop`, and then up to 7 s more: a server's address that is still being checked is
  // given back to the server first. May run again after it has ended.
  vtr::task<void> run(vtr::io::cancel_token stop) {
    vtr::io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client_.run(both.token()), stand_in(both.token()));
  }

  // The cable is in again, and maybe in another network: lets go of a server's address, which
  // is of no use there, and asks as at the start. Open connections end.
  void cable_in() noexcept { client_.start_over(); }

  // Until the address may have changed or is gone, also because `run` ends; or until `stop`.
  // For one caller at a time, who tells the others.
  vtr::task<void> wait_for_change(vtr::io::cancel_token stop) {
    (void)co_await changed_.wait(stop);
    changed_.reset();
  }
  // 0.0.0.0 while there is none.
  [[nodiscard]] vtr::io::ipv4_address address() const noexcept {
    return machine_->interface().address;
  }
  // Is it a server's, with a router and the world behind it?
  [[nodiscard]] bool from_server() const noexcept { return dhcp_side_.leased(); }
  // guide: end

private:
  // guide: sides
  // The DHCP client's host. The stack asks "does anybody have this address?" for one of the two
  // at a time, so they share it. While the machine has no lease, the server answers to all, for
  // the machine may have an address that the server does not know.
  class dhcp_side : public vtr::net::dhcp_host_adapter {
  public:
    dhcp_side(vtr::net::stack& machine, vtr::sync::event& changed, vtr::sync::event& news)
        : dhcp_host_adapter(machine), series_(machine), changed_(&changed), news_(&news) {}
    void bind(const vtr::dhcp::lease_info& lease) noexcept {
      dhcp_host_adapter::bind(lease);
      now_leased(true);
    }
    void unbind() noexcept {
      dhcp_host_adapter::unbind();
      now_leased(false);
    }
    void probe(vtr::io::ipv4_address address) noexcept { series_.probe(address); }
    void probe_done() noexcept { series_.done(); }
    [[nodiscard]] bool conflict() const noexcept { return series_.conflict(); }
    [[nodiscard]] bool broadcast_replies() const noexcept { return !leased_; }
    [[nodiscard]] bool leased() const noexcept { return leased_; }

  private:
    void now_leased(bool leased) noexcept {
      leased_ = leased;
      changed_->set(); // for the program
      news_->set();    // for stand_in
    }

    vtr::net::probe_series series_;
    vtr::sync::event* changed_;
    vtr::sync::event* news_;
    bool leased_ = false;
  };
  struct own_side : vtr::net::link_local_host_adapter {
    own_side(vtr::net::stack& machine, vtr::sync::event& changed) noexcept
        : link_local_host_adapter(machine), changed_(&changed) {}
    void bind(vtr::io::ipv4_address address) noexcept {
      link_local_host_adapter::bind(address);
      changed_->set();
    }
    void unbind() noexcept {
      link_local_host_adapter::unbind();
      changed_->set();
    }
    vtr::sync::event* changed_;
  };

  // Another machine has taken the address: whose was it?
  void lost() noexcept {
    if (dhcp_side_.leased())
      client_.address_lost();
    else
      agent_.lost();
    changed_.set();
  }
  // guide: end

  // guide: stand_in
  // Has an address of our own whenever there has been no lease for `patience_`.
  vtr::task<void> stand_in(vtr::io::cancel_token stop) {
    while (!stop.requested()) {
      lease_news_.reset();
      if (dhcp_side_.leased()) {
        (void)co_await lease_news_.wait(stop);
        continue;
      }
      vtr::io::linked_cancel_source enough(stop);
      vtr::exec::executor::deadline timer(*loop_, enough.source(), loop_->now() + patience_);
      (void)co_await lease_news_.wait(enough.token());
      if (lease_news_.is_set() || stop.requested())
        continue;
      vtr::io::linked_cancel_source leased(stop);
      co_await vtr::exec::when_all(leased.source(), agent_.run(leased.token()),
                                   cancel_at_news(leased.source()));
    }
  }
  vtr::task<void> cancel_at_news(vtr::io::cancel_source& agent_run) {
    (void)co_await lease_news_.wait(agent_run.token());
    agent_run.request_cancel();
  }
  // guide: end

  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  vtr::time::duration patience_;
  vtr::sync::event changed_, lease_news_;
  vtr::paged_buffer_pool<> buffers_{2048};
  vtr::net::legacy::udp_socket socket_;
  dhcp_side dhcp_side_;
  vtr::dhcp::client<vtr::net::legacy::udp_socket, vtr::exec::executor, dhcp_side> client_;
  own_side own_side_;
  vtr::linklocal::agent<vtr::exec::executor, own_side> agent_;
};
