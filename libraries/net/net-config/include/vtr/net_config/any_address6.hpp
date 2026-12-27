// net::any_address6: an IPv6 address, from a DHCPv6 server when the routers say that there is
// one, or one that the stack makes itself from a router's prefix (decision 0248). As
// leased_address, for a stack with IPv6:
//
//   net::any_address6 address(machine, loop, {.seed = secret});
//
// now() has only an address that nobody else uses: the stack has checked it (RFC 4862 5.4).
// The machine's link-local address does not count; it always has one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/net_config/detail/question_log.hpp>
#include <vtr/net_config/detail/router_servers.hpp>
#include <vtr/net_config/reports.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// What an any_address6 is made with.
struct any_address6_config {
  random::key seed; // as leased_address_config's
  // Whether run() gives the address back to the server when it is stopped, and how long it
  // tries at most when the server is silent.
  bool release_on_stop = true;
  time::duration release_limit = time::seconds(20);

  // Refuses a negative limit.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return release_limit >= time::duration::zero();
  }
};

namespace detail {
// As for dhcp::client_stats (dhcp_part.hpp).
[[nodiscard]] inline std::optional<address_trouble> judge_dhcp6(const dhcp6::client_stats& before,
                                                                const dhcp6::client_stats& after,
                                                                dhcp6::state asked_in) noexcept {
  using stats = dhcp6::client_stats;
  const auto more = [&](auto counter) { return after.*counter != before.*counter; };
  if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
    return address_trouble::no_buffer;
  if (more(&stats::address_refused))
    return address_trouble::no_room;
  if (more(&stats::declines))
    return address_trouble::taken;
  if (more(&stats::withdrawn) || more(&stats::no_binding))
    return address_trouble::taken_back;
  if (more(&stats::expirations))
    return address_trouble::lease_over;
  if (more(&stats::send_errors) || more(&stats::receive_errors) || more(&stats::send_short_buffer))
    return address_trouble::not_sent;
  if (more(&stats::no_addresses))
    return address_trouble::none_left;
  if (more(&stats::advertises) || more(&stats::replies))
    return std::nullopt;
  if (asked_in == dhcp6::state::requesting)
    return address_trouble::unconfirmed;
  if (more(&stats::ignored))
    return address_trouble::strange_messages;
  return address_trouble::silence;
}
} // namespace detail

// `Pages`: where the messages' buffers come from.
template <alloc::allocator Pages = alloc::pages>
class basic_any_address6 : public detail::address_waits<basic_any_address6<Pages>, address_state6> {
  using waits = detail::address_waits<basic_any_address6<Pages>, address_state6>;

public:
  // `machine` and `loop` must outlive this. Nothing goes out before run().
  // Throws: `state_conflict` (`address_in_use`) when the stack's DHCPv6 client port is taken, by
  // another address object for one, or when somebody else has its set_ipv6_events;
  // `out_of_space` when the stack has no place for a socket; `invalid_argument` for a stack
  // without IPv6 (`unsupported`) and for a negative limit.
  basic_any_address6(stack& machine, exec::executor& loop, const any_address6_config& config,
                     Pages pages = {})
      : waits(loop, config), machine_(&machine),
        buffers_(2048, detail::telling_pages<Pages, basic_any_address6>(pages, *this)),
        socket_(legacy::udp6_socket(machine.udp6_bind(dhcp6::client_port)), *this),
        host_(machine, *this), client_(socket_, loop, host_, machine.mac(), buffers_,
                                       {.seed = config.seed,
                                        .release_on_stop = config.release_on_stop,
                                        .release_limit = config.release_limit}),
        router_servers_(loop, this->changed()), flags_(machine, router_flags_), events_(*this) {}

  // Has an address until `stop`; then gives a server's back, which takes one round trip with a
  // server that answers, and `release_limit` at most. The stack's own stay. May run again after
  // it has ended, one at a time. Throws: as leased_address::run.
  task<void> run(io::cancel_token stop) {
    log_.start(client_.stats());
    const typename waits::running until_the_end(*this);
    const forgetting afterwards{this};
    router_servers_.watch();
    co_await client_.run(stop);
  }

  // The address, whose it is, why there is none, and up to three name servers: those of the
  // DHCPv6 server first, then the routers' (RFC 8106 5.3.1).
  [[nodiscard]] address_state6 now() const noexcept;

  // As leased_address::cable_in, and forgets the name servers. An address that the stack made
  // itself stays until its router's time for it is over.
  void cable_in() noexcept {
    if (!this->is_running())
      return;
    log_.start(client_.stats());
    host_.configure(dhcp6::other_config{});
    router_servers_.forget();
    client_.start_over();
    wake_all(this->changed());
  }
  // As leased_address::cable_back (RFC 8415 18.2.3), and keeps the name servers.
  void cable_back() noexcept {
    if (this->is_running())
      client_.link_changed(true);
  }
  // The card has its first hardware address, or another: a DHCPv6 server knows the machine by the
  // first one from then on (dhcp6::client::first_mac).
  void new_mac(io::mac_address mac) noexcept { client_.first_mac(mac); }

  // For the parts of this object: a message goes out, and there was no page for a buffer.
  void question() noexcept {
    const dhcp6::state now = client_.current();
    log_.question(client_.stats(), now,
                  now != dhcp6::state::returning && now != dhcp6::state::information);
    wake_all(this->changed());
  }
  void out_of_pages() noexcept {
    log_.no_buffer();
    wake_all(this->changed());
  }

private:
  using socket_type = detail::asking_socket<legacy::udp6_socket, basic_any_address6>;

  // The client's side of the stack.
  class host : public dhcp6_host_adapter {
  public:
    host(stack& machine, basic_any_address6& self) noexcept
        : dhcp6_host_adapter(machine), self_(&self) {}
    void bind(const dhcp6::lease& lease) noexcept {
      dhcp6_host_adapter::bind(lease);
      leased_ = lease.address;
      self_->log_.given();
      wake_all(self_->changed());
    }
    void unbind(const dhcp6::lease& lease) noexcept {
      dhcp6_host_adapter::unbind(lease);
      leased_ = {};
      self_->log_.gone(self_->client_.stats());
      wake_all(self_->changed());
    }
    void configure(const dhcp6::other_config& other) noexcept {
      dhcp6_host_adapter::configure(other);
      wake_all(self_->changed());
    }
    // The server's address, checked or not; any() without one.
    [[nodiscard]] const io::ipv6_address& leased() const noexcept { return leased_; }

  private:
    basic_any_address6* self_;
    io::ipv6_address leased_{};
  };

  // Told by the routers' flags.
  struct flags_listener {
    basic_any_address6* self;
    void mode_changed() noexcept {
      self->client_.mode_changed();
      wake_all(self->changed());
    }
  };
  // The stack's set_ipv6_events, taken back when this goes.
  class events_report {
  public:
    explicit events_report(basic_any_address6& self) : machine_(self.machine_) {
      static constexpr ipv6_events tell{
          .addresses_changed =
              [](void* ctx) noexcept {
                wake_all(static_cast<basic_any_address6*>(ctx)->changed());
              },
          .name_servers =
              [](void* ctx, const io::ipv6_address&, std::span<const io::ipv6_address> servers,
                 std::uint32_t seconds) noexcept {
                static_cast<basic_any_address6*>(ctx)->router_servers_.told(servers, seconds);
              }};
      if (!machine_->set_ipv6_events(&tell, &self))
        vtr::raise<vtr::state_conflict>(vtr::errc::address_in_use);
    }
    events_report(const events_report&) = delete;
    events_report& operator=(const events_report&) = delete;
    ~events_report() { machine_->set_ipv6_events(nullptr, nullptr); }

  private:
    stack* machine_;
  };
  // At the end of a run: what came with the address goes with it.
  struct forgetting {
    basic_any_address6* self;
    ~forgetting() {
      self->host_.configure(dhcp6::other_config{});
      self->router_servers_.clear();
    }
  };

  stack* machine_;
  paged_buffer_pool<detail::telling_pages<Pages, basic_any_address6>> buffers_;
  socket_type socket_;
  host host_;
  dhcp6::client<socket_type, exec::executor, host> client_;
  detail::question_log<dhcp6::client_stats, dhcp6::state, detail::judge_dhcp6> log_;
  detail::router_servers router_servers_;
  flags_listener router_flags_{this};
  router_flags_report flags_;
  events_report events_;
};
using any_address6 = basic_any_address6<>;

template <alloc::allocator Pages>
address_state6 basic_any_address6<Pages>::now() const noexcept {
  address_state6 now;
  // The stack's addresses: the server's, if it has been checked, or else the best other one.
  bool deprecated = false, checking = false, taken = false;
  for (const v6::address_slot& each : machine_->ipv6_addresses()) {
    if (each.state == v6::address_state::unused || each.address.is_link_local())
      continue;
    const bool leased = each.address == host_.leased();
    checking |= !leased && each.state == v6::address_state::tentative;
    taken |= !leased && each.state == v6::address_state::duplicate;
    if (!each.usable() || now.from_server)
      continue;
    const bool old = each.state == v6::address_state::deprecated;
    if (leased || now.address.is_any() || (deprecated && !old)) {
      now.address = each.address;
      now.from_server = leased;
      deprecated = old;
    }
  }
  if (!this->is_running()) {
    now.trouble = now.address.is_any() ? address_trouble::not_running : address_trouble::none;
    return now;
  }
  if (now.from_server)
    now.trouble = address_trouble::none;
  else if (machine_->ipv6_router_flags().managed)
    now.trouble = log_.trouble();
  else if (!now.address.is_any())
    now.trouble = address_trouble::none;
  else if (checking)
    now.trouble = address_trouble::pending;
  else
    now.trouble = taken ? address_trouble::taken : address_trouble::no_router;

  for (const io::ipv6_address& server : host_.dns())
    now.name_servers.add(server);
  router_servers_.add_to(now.name_servers);
  return now;
}

} // namespace vtr::net
