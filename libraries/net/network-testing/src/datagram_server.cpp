// UDP between the program's machine and the others of a made_up_network.
#include <vtr/net/testing/datagram_server.hpp>

#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/net/testing/detail/network_state.hpp>

namespace vtr::net::testing {

namespace {

// Says it from the simulator's socket that stands for the other machine's.
task<void> pass_on(sim::datagram_socket& stands_for, std::vector<std::byte> bytes,
                   io::ipv4_endpoint to) {
  vtr::lease data = vtr::lease::borrow(bytes);
  data.commit(static_cast<std::uint32_t>(bytes.size()));
  (void)co_await stands_for.send_to(std::move(data), to);
}

} // namespace

// --- the way there and back -------------------------------------------------------------------

const detail::datagram_door*
detail::network_state::datagram_door_at(const io::ipv6_endpoint& to) const noexcept {
  const host* const of = host_at(to.address());
  if (of == nullptr || of->silent || !cable_in)
    return nullptr;
  for (const datagram_door* each : datagram_doors)
    if (each->of == of && each->port == to.port())
      return each;
  return nullptr;
}

void detail::network_state::datagram_leaves(const io::ipv6_endpoint& from,
                                            const io::ipv6_endpoint& to,
                                            std::span<const std::byte> bytes) {
  if (datagram_door_at(to) == nullptr)
    return;
  world.after(how.one_way, [this, from, to, kept = std::vector(bytes.begin(), bytes.end())] {
    if (const datagram_door* const there = datagram_door_at(to)) // it may have gone meanwhile
      there->hears({kept, from, to});
  });
}

void detail::network_state::datagram_comes(const io::ipv6_endpoint& from,
                                           const io::ipv6_endpoint& to,
                                           std::vector<std::byte> bytes, time::duration late) {
  world.after(late, [this, from, to, kept = std::move(bytes)]() mutable {
    if (datagram_door_at(from) == nullptr)
      return;
    world.after(how.one_way, [this, from, to, there = std::move(kept)]() mutable {
      if (!cable_in)
        return;
      const io::ipv4_endpoint number(udp_number(from.address()), from.port());
      auto found = other_sockets.find(number);
      if (found == other_sockets.end())
        found = other_sockets.emplace(number, sim::datagram_socket::bind(datagrams, number)).first;
      (void)server_loop.spawn(
          pass_on(found->second, std::move(there), {udp_number(to.address()), to.port()}),
          "net::testing::datagram_server");
    });
  });
}

// --- the server -------------------------------------------------------------------------------

struct datagram_server::state {
  detail::network_state& net;
  detail::datagram_door door;
};

datagram_server::datagram_server(made_up_network& net, std::string_view host, std::uint16_t port,
                                 answer hears) {
  detail::network_state& on = net.state();
  const detail::host& machine = on.add(host);
  for (const detail::datagram_door* each : on.datagram_doors)
    if (each->of == &machine && each->port == port)
      vtr::raise<vtr::state_conflict>(vtr::errc::address_in_use);
  state_ = new state{on, {}};
  state_->door = {
      .of = &machine,
      .port = port,
      .hears = [this, tells = std::move(hears)](const heard_datagram& got) { tells(*this, got); }};
  on.datagram_doors.push_back(&state_->door);
}
datagram_server::~datagram_server() {
  std::erase(state_->net.datagram_doors, &state_->door);
  delete state_;
}

void datagram_server::says(const heard_datagram& to, std::span<const std::byte> bytes,
                           time::duration late) {
  state_->net.datagram_comes(to.to, to.from, {bytes.begin(), bytes.end()}, late);
}

} // namespace vtr::net::testing
