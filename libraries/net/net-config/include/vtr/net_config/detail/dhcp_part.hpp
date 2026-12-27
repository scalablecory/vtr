// The DHCP client with its port, its buffers and its host: the part that leased_address and
// any_address have in common.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vtr/allocators/pages.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/net_config/detail/question_log.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::net::detail {

// What became of the question that a client asked in the state `asked_in`; nothing when it
// brought the client forward.
[[nodiscard]] inline std::optional<address_trouble> judge_dhcp(const dhcp::client_stats& before,
                                                               const dhcp::client_stats& after,
                                                               dhcp::state asked_in) noexcept {
  using stats = dhcp::client_stats;
  const auto more = [&](auto counter) { return after.*counter != before.*counter; };
  if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
    return address_trouble::no_buffer;
  if (more(&stats::declines) || more(&stats::addresses_lost))
    return address_trouble::taken;
  if (more(&stats::naks)) // an address that it had is asked for in every other state
    return asked_in == dhcp::state::requesting ? address_trouble::refused
                                               : address_trouble::taken_back;
  if (more(&stats::unusable_acks))
    return address_trouble::unusable;
  if (more(&stats::expirations))
    return address_trouble::lease_over;
  if (more(&stats::send_errors) || more(&stats::receive_errors) || more(&stats::send_short_buffer))
    return address_trouble::not_sent;
  if (more(&stats::offers) || more(&stats::acks))
    return std::nullopt;
  if (asked_in == dhcp::state::requesting)
    return address_trouble::unconfirmed;
  if (more(&stats::ignored))
    return address_trouble::strange_messages;
  return address_trouble::silence;
}

// Can the machine be called that (RFC 2132 3.14)? Null, for no name, is fine.
[[nodiscard]] constexpr bool valid_host_name(const char* name) noexcept {
  if (name == nullptr)
    return true;
  std::size_t size = 0;
  for (; name[size] != '\0'; ++size) {
    const char c = name[size];
    if (size == 63 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '.'))
      return false;
  }
  return size != 0;
}

// A copy of the machine's name for the server, which valid_host_name has found good.
class host_name_copy {
public:
  explicit host_name_copy(const char* name) noexcept {
    if (name != nullptr)
      std::memcpy(text_, name, std::min(std::strlen(name), sizeof text_ - 1));
  }
  // Null without a name.
  [[nodiscard]] const char* get() const noexcept { return text_[0] != '\0' ? text_ : nullptr; }

private:
  char text_[64] = {};
};

// `Adapter` gives the stack what the client says: net::dhcp_host_adapter, or one made of it.
template <class Adapter, alloc::allocator Pages>
class dhcp_part {
public:
  // Throws: `state_conflict` (`address_in_use`) when the client's port is taken,
  // `out_of_space` when the stack has no place for a socket.
  dhcp_part(stack& machine, exec::executor& loop, sync::event& changed, const random::key& seed,
            const char* hostname, bool release_on_stop, Pages pages)
      : machine_(&machine), changed_(&changed), hostname_(hostname),
        buffers_(2048, telling_pages<Pages, dhcp_part>(pages, *this)),
        socket_(legacy_socket(machine.udp_bind(dhcp::client_port)), *this), host_(machine, *this),
        client_(socket_, loop, host_, machine.mac(), buffers_,
                {.seed = seed, .hostname = hostname_.get(), .release_on_stop = release_on_stop}) {}
  dhcp_part(const dhcp_part&) = delete;
  dhcp_part& operator=(const dhcp_part&) = delete;

  // The client's own run(), once start() has been called.
  [[nodiscard]] task<void> run(io::cancel_token stop) { return client_.run(stop); }
  void start() noexcept { log_.start(client_.stats()); }

  // The machine is in another network: forgets the address and asks as at the start.
  void start_over() noexcept {
    log_.start(client_.stats());
    client_.start_over();
    wake_all(*changed_);
  }
  // The client is another one, by its hardware address.
  void new_mac(io::mac_address mac) noexcept {
    log_.start(client_.stats());
    client_.set_mac(mac);
    wake_all(*changed_);
  }
  // The machine is most likely in the same network: asks whether the address still holds.
  void confirm() noexcept { client_.link_changed(true); }
  // Another machine has taken the address.
  void address_lost() noexcept {
    client_.address_lost();
    wake_all(*changed_);
  }

  // Does the machine have an address from a server? How often it has got or renewed one.
  [[nodiscard]] bool leased() const noexcept { return leased_; }
  [[nodiscard]] std::uint32_t leases() const noexcept { return leases_; }
  // The answer of now() while run() is running, for a machine with no address of its own.
  [[nodiscard]] address_state state() const noexcept {
    address_state now;
    const dhcp::lease_info& lease = client_.lease();
    // Another machine may have taken it, and the client not know yet.
    if (!leased_ || machine_->interface().address != lease.address) {
      now.trouble = log_.trouble();
      return now;
    }
    now.address = lease.address;
    now.from_server = true;
    now.trouble = address_trouble::none;
    if (!lease.dns.is_any())
      now.name_servers.add(lease.dns);
    return now;
  }

  // For asking_socket: a message goes out.
  void question() noexcept {
    const dhcp::client_stats& counted = client_.stats();
    // The client counts a DECLINE before it sends it, and nobody answers one.
    const bool declines = counted.declines != declined_;
    declined_ = counted.declines;
    log_.question(counted, client_.current(), !declines);
    wake_all(*changed_);
  }
  // For telling_pages.
  void out_of_pages() noexcept {
    log_.no_buffer();
    wake_all(*changed_);
  }

private:
  using legacy_socket = legacy::udp_socket;
  using socket_type = asking_socket<legacy_socket, dhcp_part>;

  class host : public Adapter {
  public:
    host(stack& machine, dhcp_part& part) noexcept : Adapter(machine), part_(&part) {}
    void bind(const dhcp::lease_info& lease) noexcept {
      Adapter::bind(lease);
      part_->bound();
    }
    void unbind() noexcept {
      Adapter::unbind();
      part_->unbound();
    }

  private:
    dhcp_part* part_;
  };
  void bound() noexcept {
    ++leases_;
    leased_ = true;
    log_.given();
    wake_all(*changed_);
  }
  void unbound() noexcept {
    leased_ = false; // why, the next question tells: the client asks it in the same turn
    wake_all(*changed_);
  }

  stack* machine_;
  sync::event* changed_;
  host_name_copy hostname_;
  paged_buffer_pool<telling_pages<Pages, dhcp_part>> buffers_;
  socket_type socket_;
  host host_;
  dhcp::client<socket_type, exec::executor, host> client_;
  question_log<dhcp::client_stats, dhcp::state, judge_dhcp> log_;
  std::uint64_t declined_ = 0; // the DECLINEs counted at the last question
  std::uint32_t leases_ = 0;
  bool leased_ = false; // between the host's bind and unbind
};

} // namespace vtr::net::detail
