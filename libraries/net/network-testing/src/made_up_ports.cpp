// Addresses, listeners, UDP sockets and names of a made_up_network.
#include <vtr/net/testing/made_up_ports.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/net/testing/detail/network_state.hpp>

namespace vtr::net::testing {

using io::ipv4_address;
using io::ipv4_endpoint;
using io::ipv6_address;
using io::ipv6_endpoint;

namespace {
// Of the documentation prefixes (RFC 5737, RFC 3849), but for the numbers of further machines,
// which are of the block for tests of devices (RFC 2544).
constexpr ipv6_address own_six = ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2);
constexpr ipv6_address own_four = ipv6_address::mapped(ipv4_address::from_octets(192, 0, 2, 2));
constexpr ipv6_address loopback4 = ipv6_address::mapped(ipv4_address::from_octets(127, 0, 0, 1));
constexpr ipv6_address any4 = ipv6_address::mapped(ipv4_address{});
constexpr ipv6_address none{};

constexpr bool is_any(const ipv6_address& at) { return at == none || at == any4; }
constexpr bool is_loopback(const ipv6_address& at) {
  return at.is_loopback() || (at.is_v4_mapped() && at.v4().is_loopback());
}
// An address that means "every one of mine", as the loopback one of its family.
constexpr ipv6_address reachable(const ipv6_address& at) {
  return at == none ? ipv6_address::loopback() : at == any4 ? loopback4 : at;
}
// Whether who listens at `bound` hears what comes to `at`.
constexpr bool covers(const ipv6_address& bound, const ipv6_address& at) {
  return bound == at || bound == none || (bound == any4 && at.is_v4_mapped());
}
constexpr ipv4_address nowhere = ipv4_address::from_octets(240, 255, 255, 255);
} // namespace

namespace detail {

// --- accepts ----------------------------------------------------------------------------------

io::result<bool> accept_ops::submit(backend_type& b, table_type::slot& s, door* const& at) {
  if (at == nullptr)
    return std::unexpected(io::error::closed);
  s.payload = {.object = at, .peer = {}, .since = b.w().now()};
  if (at->waiting.empty() && !at->arrived.empty()) {
    s.result = 0;
    return true;
  }
  at->waiting.push_back(b.table().id_of(s));
  return false;
}
void accept_ops::cancel(backend_type& b, table_type::slot& s) {
  const io::op_id id = b.table().id_of(s);
  std::erase_if(static_cast<door*>(s.payload.object)->waiting,
                [&](const io::op_id& each) { return each.pack() == id.pack(); });
  b.complete_later(id, sim::encode(io::error::canceled));
}
accept_ops::result_type accept_ops::finish(backend_type&, table_type::slot& s) {
  if (s.result < 0)
    return std::unexpected(sim::decode(s.result));
  auto& arrived = static_cast<door*>(s.payload.object)->arrived;
  made_up_stream next = std::move(arrived.front());
  arrived.pop_front();
  return next;
}

void close_door(door*& at) noexcept {
  if (at == nullptr)
    return;
  door& closing = *std::exchange(at, nullptr);
  std::erase(closing.net->doors, &closing);
  for (made_up_stream& each : closing.arrived)
    each.abort();
  closing.arrived.clear();
  for (const io::op_id& each : closing.waiting)
    closing.net->devices.complete_later(each, sim::encode(io::error::closed));
  closing.waiting.clear();
}
ipv6_endpoint place_of(const door* at) noexcept { return at != nullptr ? at->at : ipv6_endpoint{}; }

// --- addresses --------------------------------------------------------------------------------

const host* network_state::host_at(const ipv6_address& at) const noexcept {
  const auto found = std::ranges::find_if(
      hosts, [&](const host& each) { return each.six == at || each.four == at; });
  return found != hosts.end() && at != none ? &*found : nullptr;
}
side network_state::side_of(const ipv6_address& at) const noexcept {
  if (is_any(at) || is_loopback(at) || at == own_six || at == own_four)
    return side::here;
  return host_at(at) != nullptr ? side::there : side::nowhere;
}
ipv6_address network_state::own_towards(const ipv6_address& other) noexcept {
  if (is_loopback(other))
    return other;
  return other.is_v4_mapped() ? own_four : own_six;
}
const host* network_state::find(std::string_view name) const noexcept {
  const auto found = std::ranges::find_if(hosts, [&](const host& each) {
    return dns::detail::same_letters(each.name, dns::detail::without_root(name));
  });
  return found != hosts.end() ? &*found : nullptr;
}
host& network_state::add(std::string_view name) {
  if (const host* known = find(name))
    return const_cast<host&>(*known);
  host made{.name = std::string(dns::detail::without_root(name))};
  dns::name checked;
  if (const auto four = io::parse_ipv4(name)) {
    made.four = ipv6_address::mapped(*four);
  } else if (const auto six = io::parse_ipv6(name)) {
    (six->is_v4_mapped() ? made.four : made.six) = *six;
  } else if (const dns::host_text copy(name);
             copy.c_str() == nullptr || !checked.assign(copy.c_str()) ||
             name.find_first_of(" /?#@:") != std::string_view::npos) { // DNS would take these
    vtr::raise<vtr::invalid_argument>();
  } else {
    const auto number = static_cast<std::uint16_t>(hosts.size() + 1);
    made.six = ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, number);
    made.four = ipv6_address::mapped(ipv4_address::from_octets(
        198, 18, static_cast<std::uint8_t>(number >> 8), static_cast<std::uint8_t>(number)));
  }
  if (side_of(made.six) == side::here && made.six != none)
    vtr::raise<vtr::invalid_argument>(); // this machine itself
  if (side_of(made.four) == side::here && made.four != none)
    vtr::raise<vtr::invalid_argument>();
  return hosts.emplace_back(std::move(made));
}

ipv4_address network_state::udp_number(const ipv6_address& at) {
  if (at.is_v4_mapped())
    return at.v4();
  if (at == none)
    return {};
  const auto next =
      ipv4_address::from_octets(240, 0, 0, static_cast<std::uint8_t>(udp_numbers.size() + 1));
  return udp_numbers.try_emplace(at, next).first->second;
}
ipv6_address network_state::from_udp_number(ipv4_address number,
                                            const ipv6_address& receiver) const {
  if (number == ipv4_address{}) // bound to every address: the one that the receiver sees
    return reachable(receiver);
  for (const auto& [address, known] : udp_numbers)
    if (known == number)
      return address;
  return ipv6_address::mapped(number);
}
ipv4_endpoint network_state::udp_nowhere(std::uint16_t port) {
  const ipv4_endpoint sink{nowhere, port};
  if (std::ranges::none_of(udp_sinks,
                           [&](const auto& each) { return each.local_endpoint() == sink; }))
    udp_sinks.push_back(sim::datagram_socket::bind(datagrams, sink));
  return sink;
}

// --- doors ------------------------------------------------------------------------------------

door* network_state::door_at(const ipv6_endpoint& to) noexcept {
  const ipv6_address at = reachable(to.address());
  const host* const of = host_at(at);
  for (door* each : doors)
    if (each->at.port() == to.port() && each->of == of &&
        (of != nullptr || covers(each->at.address(), at)))
      return each;
  return nullptr;
}
std::uint16_t network_state::free_port() noexcept {
  while (true) {
    const std::uint16_t port = next_port++;
    if (next_port == 0)
      next_port = 49152;
    if (std::ranges::none_of(doors, [&](const door* each) { return each->at.port() == port; }))
      return port;
  }
}
made_up_listener network_state::open(ipv6_endpoint at, const host* of) {
  if (at.port() == 0)
    at = {at.address(), free_port()};
  for (const door* each : doors)
    if (each->of == of && each->at.port() == at.port() &&
        (covers(each->at.address(), at.address()) || covers(at.address(), each->at.address())))
      vtr::raise<vtr::state_conflict>(vtr::errc::address_in_use);
  door* const made = devices.make<door>(this, at, of);
  doors.push_back(made);
  return {devices, made};
}

} // namespace detail

// --- UDP --------------------------------------------------------------------------------------

io::completion<io::datagram_info<ipv6_endpoint>> made_up_socket::receive_awaiter::await_resume() {
  auto got = inner_.await_resume();
  if (!got.status)
    return {std::unexpected(got.status.error()), std::move(got.buffer)};
  const ipv6_address own = of_->at_.address();
  io::datagram_info<ipv6_endpoint> info;
  info.size = got.status->size;
  info.source = {of_->net_->from_udp_number(got.status->source.address(), own),
                 got.status->source.port()};
  info.destination = reachable(own);
  info.truncated = got.status->truncated;
  return {info, std::move(got.buffer)};
}
io::slot_awaiter<sim::datagram_socket::send_ops>
made_up_socket::send_to(vtr::lease data, const ipv6_endpoint& to, io::cancel_token stop) {
  const ipv6_address at = reachable(to.address());
  const bool here = net_->side_of(at) == detail::side::here;
  if (!here) {
    const ipv6_address own = is_any(at_.address()) ? net_->own_towards(at) : at_.address();
    net_->datagram_leaves({own, at_.port()}, {at, to.port()}, data.bytes());
  }
  // The simulator's part takes what goes to another machine too, and nobody gets it there.
  const ipv4_endpoint number =
      here ? ipv4_endpoint{net_->udp_number(at), to.port()} : net_->udp_nowhere(to.port());
  return socket_.send_to(std::move(data), number, stop);
}

// --- names ------------------------------------------------------------------------------------

task<dns::result> detail::network_state::look_up(std::string name, std::uint16_t type,
                                                 io::cancel_token stop) {
  dns::result found;
  found.type = type;
  found.code = dns::status::bad_name;
  if (type != dns::type_a && type != dns::type_aaaa)
    co_return found;
  const auto kind = type == dns::type_a ? dns::family::ipv4 : dns::family::ipv6;
  const auto gives = [&](const ipv6_address& at) {
    found.code = dns::status::no_data;
    if (at == none || at.is_v4_mapped() != (kind == dns::family::ipv4))
      return;
    const std::size_t skip = at.is_v4_mapped() ? 12 : 0; // the mapped form's first bytes
    std::memcpy(found.addresses[0].data(), at.bytes.data() + skip, at.bytes.size() - skip);
    found.count = 1;
    found.code = dns::status::ok;
    found.expires = program_loop.now() + dns::given_here_for;
  };
  if (const auto four = io::parse_ipv4(name)) {
    gives(ipv6_address::mapped(*four));
    co_return found;
  }
  if (const auto six = io::parse_ipv6(name)) {
    gives(*six);
    co_return found;
  }
  dns::name checked;
  if (const dns::host_text copy(name); copy.c_str() == nullptr || !checked.assign(copy.c_str()))
    co_return found;
  const host* const of = find(name);
  if (const auto known =
          of == nullptr ? dns::known_here(name, kind, {}, program_loop.now()) : std::nullopt)
    co_return *known;
  // As a system asks: twice, for five seconds each.
  for (int attempt = 0; attempt < 2; ++attempt) {
    const bool answered = !names_silent && cable_in;
    const auto slept =
        co_await program_loop.sleep_for(answered ? how.one_way * 2 : time::seconds(5), stop);
    if (!slept) {
      found.code = dns::status::canceled;
      co_return found;
    }
    if (!answered)
      continue;
    found.code = dns::status::no_such_name;
    if (of != nullptr)
      gives(kind == dns::family::ipv4 ? of->four : of->six);
    co_return found;
  }
  found.code = dns::status::timed_out;
  co_return found;
}

task<dns::result> made_up_resolver::resolve(std::string_view host, dns::family kind,
                                            io::cancel_token stop) {
  return net_->look_up(std::string(host), dns::record_type(kind), stop);
}
task<dns::result> made_up_resolver::resolve(const char* host, std::uint16_t type,
                                            io::cancel_token stop) {
  return net_->look_up(host != nullptr ? host : "", type, stop);
}

} // namespace vtr::net::testing
