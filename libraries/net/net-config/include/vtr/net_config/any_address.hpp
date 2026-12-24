// net::any_address: an IPv4 address from a DHCP server, and one of the machine's own
// (169.254.x.y, RFC 3927) while no server gives any (decision 0244). As leased_address, with
// the network card besides:
//
//   net::any_address address(machine, card, loop, {.seed = secret});
//
// The two clients share the stack's one address and its one question "does anybody have this
// address?"; who may do what, and when, is what this object is for.
#pragma once

#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/net_config/detail/dhcp_part.hpp>
#include <vtr/net_config/reports.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// What an any_address is made with.
struct any_address_config {
  random::key seed; // as leased_address_config's
  const char* hostname = nullptr;
  bool release_on_stop = true;
  // How long to wait for a server before the machine takes an address of its own. Not negative.
  time::duration patience = time::seconds(10);
};

namespace detail {
// The DHCP client's side of the stack, when the link-local agent has one too.
class sharing_dhcp_host : public dhcp_host_adapter {
public:
  explicit sharing_dhcp_host(stack& machine) noexcept
      : dhcp_host_adapter(machine), series_(machine) {}
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    leased_ = true;
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    leased_ = false;
  }
  void probe(io::ipv4_address address) noexcept { series_.probe(address); }
  void probe_done() noexcept { series_.done(); }
  [[nodiscard]] bool conflict() const noexcept { return series_.conflict(); }
  // Without a lease the machine may have an address that the server does not know, and an
  // answer to the offered one would not reach it: the server is asked to answer to all.
  [[nodiscard]] bool broadcast_replies() const noexcept { return !leased_; }

private:
  probe_series series_;
  bool leased_ = false;
};
} // namespace detail

// `Pages`: where the messages' buffers come from.
template <alloc::allocator Pages = alloc::pages>
class basic_any_address : public detail::address_waits<basic_any_address<Pages>, address_state> {
  using waits = detail::address_waits<basic_any_address<Pages>, address_state>;

public:
  // `machine`, `card` and `loop` must outlive this. `card` is attached to the stack anew, so
  // that ARP packets from an address of the machine's own go to all (RFC 3927 2.5); it stays so
  // when this goes. Throws: as leased_address, and `invalid_argument` for a negative patience.
  template <io::packet_device Card>
  basic_any_address(stack& machine, Card& card, exec::executor& loop,
                    const any_address_config& config, Pages pages = {})
      : basic_any_address(machine, loop, config, random::generator(config.seed), pages) {
    attach_device<&linklocal::broadcast_link_local_arp>(machine, card);
  }

  // Has an address, of one kind or the other, until `stop`; then gives a server's back, which
  // takes up to 7 s when it was still being checked. May run again after it has ended, one at a
  // time. Throws: as leased_address::run.
  task<void> run(io::cancel_token stop) {
    client_.start();
    const typename waits::running until_the_end(*this);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await exec::when_all(both.source(), client_.run(both.token()), stand_in(both.token()));
  }

  // The address and whose it is. With one of its own, the trouble is why it has no other.
  [[nodiscard]] address_state now() const noexcept {
    if (!this->is_running())
      return {};
    address_state now = client_.state();
    const io::ipv4_address own = own_.bound();
    if (now.address.is_any() && !own.is_any() && machine_->interface().address == own)
      now.address = own;
    return now;
  }

  // As leased_address::cable_in. An address of the machine's own stays: it is checked again
  // whenever another machine speaks up.
  void cable_in() noexcept {
    if (this->is_running())
      client_.start_over();
  }

private:
  using part = detail::dhcp_part<detail::sharing_dhcp_host, Pages>;

  // The link-local agent's side of the stack.
  class own_host : public link_local_host_adapter {
  public:
    own_host(stack& machine, const part& client, sync::event& changed) noexcept
        : link_local_host_adapter(machine), client_(&client), changed_(&changed) {}
    void bind(io::ipv4_address address) noexcept {
      // A lease can come in the same turn of the loop, before the agent has been told to end.
      if (client_->leased())
        return;
      link_local_host_adapter::bind(address);
      detail::wake_all(*changed_);
    }
    void unbind() noexcept {
      link_local_host_adapter::unbind();
      detail::wake_all(*changed_);
    }

  private:
    const part* client_;
    sync::event* changed_;
  };

  basic_any_address(stack& machine, exec::executor& loop, const any_address_config& config,
                    random::generator seeds, Pages pages)
      : waits(loop), machine_(&machine), patience_(checked(config.patience)),
        client_(machine, loop, this->changed(), next_key(seeds), config.hostname,
                config.release_on_stop, pages),
        own_(machine, client_, this->changed()),
        agent_(loop, own_, {.seed = next_key(seeds), .mac = machine.mac()}),
        loss_(machine, whose_) {}
  static random::key next_key(random::generator& seeds) noexcept {
    const std::uint64_t first = seeds.next();
    return {first, seeds.next()};
  }
  static time::duration checked(time::duration patience) {
    if (patience < time::duration::zero())
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
    return patience;
  }

  // Another machine has taken the address: whose was it?
  struct loss {
    basic_any_address* self;
    void address_lost() noexcept {
      if (self->client_.leased()) {
        self->client_.address_lost();
      } else {
        self->agent_.lost();
        detail::wake_all(self->changed());
      }
    }
  };

  // Has an address of the machine's own whenever there has been no lease for `patience_`.
  task<void> stand_in(io::cancel_token stop) {
    while (!stop.requested()) {
      if (client_.leased()) {
        (void)co_await this->changed().wait(stop);
        continue;
      }
      const std::uint32_t before = client_.leases();
      {
        io::linked_cancel_source enough(stop);
        const exec::executor::deadline limit(this->loop(), enough.source(),
                                             this->loop().now() + patience_);
        co_await wait_for_lease(before, enough.token());
      }
      if (client_.leases() != before)
        continue;
      io::linked_cancel_source over(stop);
      co_await exec::when_all(over.source(), agent_.run(over.token()),
                              end_with_lease(before, over.source()));
    }
  }
  // Until a server has given an address since the `before`th, or `stop`.
  task<void> wait_for_lease(std::uint32_t before, io::cancel_token stop) {
    while (client_.leases() == before && !stop.requested())
      (void)co_await this->changed().wait(stop);
  }
  task<void> end_with_lease(std::uint32_t before, io::cancel_source& agent_run) {
    co_await wait_for_lease(before, agent_run.token());
    agent_run.request_cancel();
  }

  stack* machine_;
  time::duration patience_;
  part client_;
  own_host own_;
  linklocal::agent<exec::executor, own_host> agent_;
  loss whose_{this};
  address_loss_report loss_;
};
using any_address = basic_any_address<>;

} // namespace vtr::net
