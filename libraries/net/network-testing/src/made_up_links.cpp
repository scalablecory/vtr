// The links of a made_up_network, the sockets on them, and who hears what.
#include <vtr/net/testing/made_up_links.hpp>

#include <algorithm>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/testing/detail/links_state.hpp>
#include <vtr/net/testing/detail/network_state.hpp>

namespace vtr::net::testing {

using io::ipv4_address;
using io::ipv6_address;
using io::ipv6_endpoint;

namespace {
constexpr const char* names[] = {"cable", "wireless"};
constexpr std::array both = {made_up_link::cable, made_up_link::wireless};
constexpr bool is_group(const ipv6_address& at) {
  return at == mdns::group6 || at == ipv6_address::mapped(mdns::group);
}
// Between two programs on one machine.
constexpr time::duration to_itself = time::microseconds(50);
} // namespace

namespace detail {

// --- the sockets' operations ------------------------------------------------------------------

io::result<bool> group_receive_ops::submit(backend_type& b, table_type::slot& s,
                                           group_port* const& at) {
  if (at == nullptr)
    return std::unexpected(io::error::closed);
  s.payload = {.object = at, .peer = {}, .since = b.w().now()};
  if (at->readers.empty() && !at->arrived.empty()) {
    s.result = 0;
    return true;
  }
  at->readers.push_back(b.table().id_of(s));
  return false;
}
void group_receive_ops::cancel(backend_type& b, table_type::slot& s) {
  const io::op_id id = b.table().id_of(s);
  std::erase_if(static_cast<group_port*>(s.payload.object)->readers,
                [&](const io::op_id& each) { return each.pack() == id.pack(); });
  b.complete_later(id, sim::encode(io::error::canceled));
}
group_receive_ops::result_type group_receive_ops::finish(backend_type&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(sim::decode(s.result)), std::move(s.buffer)};
  auto& arrived = static_cast<group_port*>(s.payload.object)->arrived;
  const group_datagram next = std::move(arrived.front());
  arrived.pop_front();
  const std::span<std::byte> room = s.buffer.spare();
  io::datagram_info<ipv6_endpoint> info;
  info.size = std::min(next.bytes.size(), room.size());
  info.source = next.from;
  info.destination = next.to.address();
  info.truncated = next.bytes.size() > room.size();
  std::ranges::copy(std::span(next.bytes).first(info.size), room.begin());
  s.buffer.commit(static_cast<std::uint32_t>(info.size));
  return {info, std::move(s.buffer)};
}

io::result<bool> group_send_ops::submit(backend_type&, table_type::slot& s, const params_type& to) {
  if (to.first == nullptr)
    return std::unexpected(io::error::closed);
  links_state& links = to.first->net->links;
  if (to.first->of == nullptr && !links.at(to.first->on).joined)
    return std::unexpected(io::error::network_unreachable);
  links.send(*to.first, to.second, s.buffer.bytes());
  s.result = static_cast<std::int64_t>(s.buffer.size());
  return true;
}
group_send_ops::result_type group_send_ops::finish(backend_type&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(sim::decode(s.result)), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

void close_group_port(group_port*& at) noexcept {
  if (at == nullptr)
    return;
  group_port& closing = *std::exchange(at, nullptr);
  std::erase(closing.net->links.ports, &closing);
  closing.arrived.clear();
  for (const io::op_id& each : closing.readers)
    closing.net->devices.complete_later(each, sim::encode(io::error::closed));
  closing.readers.clear();
}
ipv6_endpoint place_of(const group_port* at) noexcept {
  return at != nullptr ? ipv6_endpoint({}, at->port) : ipv6_endpoint{};
}

// --- the links --------------------------------------------------------------------------------

links_state::links_state(network_state& of) noexcept : net(&of), changed(of.program_loop) {
  // Of the documentation prefixes (RFC 5737).
  at(made_up_link::cable).info = {.number = 1,
                                  .ipv4 = ipv4_address::from_octets(192, 0, 2, 2),
                                  .ipv4_prefix = 24,
                                  .ipv6_count = 1,
                                  .ipv6_prefix = {64},
                                  .ipv6 = {ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2)}};
  at(made_up_link::wireless).info = {
      .number = 2,
      .ipv4 = ipv4_address::from_octets(198, 51, 100, 2),
      .ipv4_prefix = 24,
      .ipv6_count = 1,
      .ipv6_prefix = {64},
      .ipv6 = {ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 1, 2)}};
  at(made_up_link::cable).joined = true;
}

const links_state::place* links_state::of_number(unsigned number) const noexcept {
  const auto found = std::ranges::find_if(
      places, [&](const place& each) { return each.joined && each.info.number == number; });
  return found != places.end() ? &*found : nullptr;
}
void links_state::join(made_up_link which) {
  place& here = at(which);
  if (std::exchange(here.joined, true))
    return;
  ++here.info.returns;
  tell_change();
}
void links_state::leave(made_up_link which) noexcept {
  if (std::exchange(at(which).joined, false))
    tell_change();
}
void links_state::tell_change() noexcept {
  ++changes;
  changed.set();
  changed.reset();
}

made_up_group_socket links_state::open(made_up_link on, const station* of, std::uint16_t port) {
  if (of == nullptr && port == mdns::port && port_kept)
    vtr::raise<vtr::state_conflict>(vtr::errc::address_in_use);
  group_port* const made =
      net->devices.make<group_port>(net, on, of, port != 0 ? port : next_port++);
  ports.push_back(made);
  return {net->devices, made};
}

ipv4_address links_state::next_address(made_up_link on) noexcept {
  const std::size_t which = bridged ? 0 : static_cast<std::size_t>(on);
  const ipv4_address own = places[which].info.ipv4;
  return {own.value + 8 + ++given[which]};
}

bool links_state::hears(const group_port& at, made_up_link sent_on) const noexcept {
  return (at.on == sent_on || bridged) &&
         (at.of != nullptr || places[static_cast<std::size_t>(at.on)].joined);
}

void links_state::send(const group_port& from, const ipv6_endpoint& to,
                       std::span<const std::byte> bytes) {
  const link_info& own = at(from.on).info;
  const ipv6_address source = from.of != nullptr            ? ipv6_address::mapped(from.of->address)
                              : to.address().is_v4_mapped() ? ipv6_address::mapped(own.ipv4)
                                                            : own.ipv6[0];
  const group_datagram what{{source, from.port}, to, {bytes.begin(), bytes.end()}};
  // Each machine in an event of its own; what it is then, it was not when this went out.
  const made_up_link on = from.on;
  net->world.after(from.of == nullptr ? to_itself : net->how.one_way,
                   [this, on, what] { arrive(on, nullptr, what); });
  for (const station* each : stations)
    net->world.after(each == from.of ? to_itself : net->how.one_way,
                     [this, on, each, what] { arrive(on, each, what); });
}

void links_state::arrive(made_up_link on, const station* at, const group_datagram& what) {
  const bool from_here = std::ranges::any_of(
      places, [&](const place& each) { return each.info.has(what.from.address()); });
  if (at != nullptr) {
    if (std::ranges::find(stations, at) == stations.end() || (at->on != on && !bridged))
      return;
    const bool for_it = is_group(what.to.address())
                            ? what.to.address().is_v4_mapped()
                            : what.to.address() == ipv6_address::mapped(at->address);
    if (!for_it || (from_here && on == made_up_link::cable && !net->cable_in))
      return;
    if (at->hears && what.from.address() != ipv6_address::mapped(at->address))
      at->hears(what);
  } else if (!from_here && on == made_up_link::cable && !net->cable_in) {
    return;
  }
  const bool group = is_group(what.to.address());
  // From the last: it is the one that gets what goes to one machine.
  const std::vector<group_port*> now(ports.rbegin(), ports.rend());
  for (group_port* const each : now) {
    if (each->of != at || each->port != what.to.port() || !hears(*each, on) ||
        std::ranges::find(ports, each) == ports.end())
      continue;
    if (!group && at == nullptr &&
        !places[static_cast<std::size_t>(each->on)].info.has(what.to.address()))
      continue;
    each->arrived.push_back(what);
    if (!each->readers.empty()) {
      const io::op_id next = each->readers.front();
      each->readers.pop_front();
      net->devices.complete_now(next, 0); // takes the datagram out of `arrived`
    }
    if (!group)
      return;
  }
}

} // namespace detail

// --- what a test says of them -----------------------------------------------------------------

made_up_neighborhood made_up_network::neighborhood(const link_choice& which) noexcept {
  return {*state_, which};
}
void made_up_network::join(made_up_link which) { state_->links.join(which); }
void made_up_network::leave(made_up_link which) noexcept { state_->links.leave(which); }
ipv4_address made_up_network::address_on(made_up_link which) const noexcept {
  return state_->links.at(which).info.ipv4;
}
void made_up_network::give_address(made_up_link which, ipv4_address address) noexcept {
  state_->links.at(which).info.ipv4 = address;
  state_->links.tell_change();
}
void made_up_network::bridge() noexcept {
  state_->links.bridged = true;
  give_address(made_up_link::wireless, ipv4_address::from_octets(192, 0, 2, 3));
}
void made_up_network::call_machine(std::string_view name) noexcept {
  state_->links.called = own_name(name);
}
void made_up_network::keep_mdns_port(bool kept) noexcept { state_->links.port_kept = kept; }
void made_up_network::has_slept(time::duration so_long) noexcept {
  state_->links.asleep += so_long;
}

// --- what a program has of them ---------------------------------------------------------------

namespace {
clocks_now read_clocks(const detail::network_state& net) noexcept {
  const time::duration awake = net.world.now() - time::instant{};
  return {awake, awake + net.links.asleep, awake};
}
} // namespace

made_up_neighborhood::made_up_neighborhood(detail::network_state& net,
                                           const link_choice& which) noexcept
    : net_(&net), which_(which), watch_(read_clocks(net)) {}

std::uint32_t made_up_neighborhood::sleeps() noexcept {
  return sleeps_ = watch_.sleeps(read_clocks(*net_));
}

own_name made_up_neighborhood::called() const noexcept { return net_->links.called; }

std::size_t made_up_neighborhood::links(std::span<link_info> out) noexcept {
  detail::links_state& all = net_->links;
  seen_ = all.changes;
  (void)sleeps();
  std::size_t count = 0;
  for (const made_up_link each : both) {
    const detail::links_state::place& here = all.at(each);
    if (!here.joined || (which_.only != nullptr &&
                         std::string_view(which_.only) != names[static_cast<std::size_t>(each)]))
      continue;
    if (count < out.size())
      out[count] = here.info;
    ++count;
  }
  return count;
}
task<bool> made_up_neighborhood::changed(io::cancel_token stop) {
  detail::links_state& all = net_->links;
  // Nothing tells of a sleep, as on a system: it is seen a moment later.
  while (all.changes == seen_ && watch_.sleeps(read_clocks(*net_)) == sleeps_ &&
         !stop.requested()) {
    io::linked_cancel_source awake(stop);
    const exec::executor::deadline timer(net_->program_loop, awake.source(),
                                         net_->program_loop.now() + sleep_watch::seen_within);
    (void)co_await all.changed.wait(awake.token());
  }
  co_return !stop.requested();
}
made_up_group_socket made_up_neighborhood::join(unsigned number) {
  detail::links_state& all = net_->links;
  if (all.of_number(number) == nullptr)
    vtr::raise<vtr::state_conflict>(vtr::errc::not_found);
  return all.open(both[number - 1], nullptr, mdns::port);
}
made_up_group_socket made_up_neighborhood::ask(unsigned number) {
  detail::links_state& all = net_->links;
  if (all.of_number(number) == nullptr)
    vtr::raise<vtr::state_conflict>(vtr::errc::not_found);
  return all.open(both[number - 1], nullptr, 0);
}

} // namespace vtr::net::testing
