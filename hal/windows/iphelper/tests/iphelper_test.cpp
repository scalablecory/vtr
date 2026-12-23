// What is taken from Windows' lists, over lists made here, and the calls themselves over the
// loopback interface, which is the same on every machine. Nothing changes a setting, so no
// real change is seen: the watch's calls are those Windows makes when it starts.
#include "../src/select.hpp"

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <string>
#include <vtr/coro/detached.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iphelper/network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using iphelper::address6;
using iphelper::interface_state;

namespace {
constexpr io::ipv4_address v4(std::uint8_t last) {
  return io::ipv4_address::from_octets(192, 0, 2, last);
}
constexpr io::ipv6_address v6(std::uint16_t last) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, last);
}
constexpr io::ipv6_address link_local(std::uint16_t last) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, last);
}
constexpr io::ipv6_address placeholder(std::uint16_t last) {
  return io::ipv6_address::from_groups(0xfec0, 0, 0, 0xffff, 0, 0, 0, last);
}

// A list of adapters as GetAdaptersAddresses gives it.
class adapter_list {
public:
  ::IP_ADAPTER_ADDRESSES& add(std::uint32_t index, ::ULONG metric) {
    ::IP_ADAPTER_ADDRESSES& made = adapters_.emplace_back();
    made.IfIndex = made.Ipv6IfIndex = index;
    made.Ipv4Metric = made.Ipv6Metric = metric;
    made.OperStatus = IfOperStatusUp;
    made.IfType = IF_TYPE_ETHERNET_CSMACD;
    if (adapters_.size() > 1)
      adapters_[adapters_.size() - 2].Next = &made;
    return made;
  }
  template <class Address>
  void server(::IP_ADAPTER_ADDRESSES& of, const Address& address) {
    auto& made = servers_.emplace_back();
    made.Address = socket_address(address);
    auto** at = &of.FirstDnsServerAddress;
    while (*at != nullptr)
      at = &(*at)->Next;
    *at = &made;
  }
  template <class Address>
  void unicast(::IP_ADAPTER_ADDRESSES& of, const Address& address, std::uint8_t prefix,
               ::IP_DAD_STATE state = IpDadStatePreferred) {
    auto& made = unicasts_.emplace_back();
    made.Address = socket_address(address);
    made.OnLinkPrefixLength = prefix;
    made.DadState = state;
    auto** at = &of.FirstUnicastAddress;
    while (*at != nullptr)
      at = &(*at)->Next;
    *at = &made;
  }
  [[nodiscard]] const ::IP_ADAPTER_ADDRESSES* first() const { return &adapters_.front(); }

private:
  ::SOCKET_ADDRESS socket_address(io::ipv4_address address) {
    auto& made = sockets_.emplace_back();
    auto& in = reinterpret_cast<::sockaddr_in&>(made);
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = ::htonl(address.value);
    return {reinterpret_cast<::sockaddr*>(&made), sizeof in};
  }
  ::SOCKET_ADDRESS socket_address(const io::ipv6_address& address) {
    auto& made = sockets_.emplace_back();
    auto& in = reinterpret_cast<::sockaddr_in6&>(made);
    in.sin6_family = AF_INET6;
    std::memcpy(&in.sin6_addr, address.bytes.data(), address.bytes.size());
    return {reinterpret_cast<::sockaddr*>(&made), sizeof in};
  }

  std::deque<::IP_ADAPTER_ADDRESSES> adapters_;
  std::deque<::IP_ADAPTER_DNS_SERVER_ADDRESS> servers_;
  std::deque<::IP_ADAPTER_UNICAST_ADDRESS> unicasts_;
  std::deque<::sockaddr_storage> sockets_;
};

template <class Address, std::size_t N>
std::vector<Address> servers_of(const adapter_list& list) {
  std::array<Address, N> out{};
  const std::size_t count =
      iphelper::detail::select_name_servers(list.first(), std::span<Address>(out));
  return {out.begin(), out.begin() + static_cast<std::ptrdiff_t>(count)};
}

::MIB_IPFORWARD_ROW2 route(std::uint32_t index, ::ULONG metric, std::uint8_t prefix = 0) {
  ::MIB_IPFORWARD_ROW2 made{};
  made.InterfaceIndex = index;
  made.Metric = metric;
  made.DestinationPrefix.PrefixLength = prefix;
  return made;
}

// Interface 1 of every Windows machine.
constexpr std::uint32_t loopback_index = 1;
constexpr std::string_view loopback_name = "Loopback Pseudo-Interface 1";
} // namespace

TEST_CASE("iphelper: name servers come by their interface's metric, each once") {
  adapter_list list;
  auto& slow = list.add(4, 50);
  list.server(slow, v4(1));
  list.server(slow, v4(2));
  auto& fast = list.add(5, 10);
  list.server(fast, v4(3));
  list.server(fast, v4(1));
  CHECK((servers_of<io::ipv4_address, 4>(list) == std::vector{v4(3), v4(1), v4(2)}));
  // The lower of the two families' metrics is the interface's.
  slow.Ipv6Metric = 5;
  CHECK((servers_of<io::ipv4_address, 4>(list) == std::vector{v4(1), v4(2), v4(3)}));
}

TEST_CASE("iphelper: name servers past the room given are dropped") {
  adapter_list list;
  auto& only = list.add(4, 50);
  for (std::uint8_t last = 1; last <= 3; ++last)
    list.server(only, v4(last));
  CHECK((servers_of<io::ipv4_address, 2>(list) == std::vector{v4(1), v4(2)}));
  CHECK((servers_of<io::ipv4_address, 0>(list).empty()));
}

TEST_CASE("iphelper: an interface that is down, and the loopback one, give no name server") {
  adapter_list list;
  auto& down = list.add(4, 10);
  down.OperStatus = IfOperStatusDown;
  list.server(down, v4(1));
  auto& loopback = list.add(1, 10);
  loopback.IfType = IF_TYPE_SOFTWARE_LOOPBACK;
  list.server(loopback, v4(2));
  list.server(list.add(6, 90), v4(3));
  CHECK((servers_of<io::ipv4_address, 4>(list) == std::vector{v4(3)}));
}

TEST_CASE("iphelper: a dual-stack list maps IPv4 servers and skips those with no interface") {
  adapter_list list;
  auto& only = list.add(4, 10);
  list.server(only, link_local(1));
  list.server(only, v4(1));
  list.server(only, v6(1));
  CHECK((servers_of<io::ipv6_address, 4>(list) ==
         std::vector{io::ipv6_address::mapped(v4(1)), v6(1)}));
  CHECK((servers_of<io::ipv4_address, 4>(list) == std::vector{v4(1)}));
}

TEST_CASE("iphelper: the servers Windows makes up for an interface without any are skipped") {
  adapter_list list;
  auto& only = list.add(4, 10);
  for (std::uint16_t last = 1; last <= 4; ++last)
    list.server(only, placeholder(last));
  // The fourth is not one of them: somebody set it.
  CHECK((servers_of<io::ipv6_address, 4>(list) == std::vector{placeholder(4)}));
}

TEST_CASE("iphelper: the default route is the connected one with the lowest metrics' sum") {
  const auto metric_of = [](std::uint32_t index) -> std::optional<::ULONG> {
    if (index == 9)
      return std::nullopt; // not connected
    return index == 5 ? 100u : 10u;
  };
  const auto chosen = [&](std::vector<::MIB_IPFORWARD_ROW2> routes) {
    return iphelper::detail::select_default(std::span<const ::MIB_IPFORWARD_ROW2>(routes),
                                            metric_of);
  };
  CHECK_EQ(chosen({}), 0u);
  CHECK_EQ(chosen({route(9, 0)}), 0u);
  CHECK_EQ(chosen({route(4, 0, 24), route(5, 0)}), 5u); // the first is no default route
  CHECK_EQ(chosen({route(9, 0), route(5, 0), route(4, 50)}), 4u);
  CHECK_EQ(chosen({route(4, 91), route(5, 0)}), 5u);
  CHECK_EQ(chosen({route(4, 0xffffffff), route(5, 0)}), 5u); // no sum wraps
  auto loopback = route(4, 0);
  loopback.Loopback = TRUE;
  CHECK_EQ(chosen({loopback, route(5, 0)}), 5u);
}

TEST_CASE("iphelper: an interface has its first IPv4 address and what fits of its IPv6 ones") {
  adapter_list list;
  list.unicast(list.add(4, 10), v4(9), 24);
  auto& wanted = list.add(5, 10);
  list.unicast(wanted, v6(1), 64);
  list.unicast(wanted, v4(1), 20);
  list.unicast(wanted, v4(2), 24);
  list.unicast(wanted, link_local(1), 200); // no IPv6 prefix is longer than 128
  list.unicast(wanted, v6(2), 64);
  std::array<address6, 2> out;
  const interface_state state = iphelper::detail::select_interface(list.first(), 5, out);
  CHECK((state == interface_state{.index = 5,
                                  .running = true,
                                  .address = v4(1),
                                  .mask = io::ipv4_address::from_octets(255, 255, 240, 0),
                                  .count6 = 2}));
  CHECK((out[0] == address6{v6(1), 64}));
  CHECK((out[1] == address6{link_local(1), 128}));
}

TEST_CASE("iphelper: an IPv4 mask holds at both ends of its length") {
  for (const std::uint8_t prefix : std::array<std::uint8_t, 4>{0, 1, 32, 255}) {
    adapter_list list;
    list.unicast(list.add(4, 10), v4(1), prefix);
    const auto state = iphelper::detail::select_interface(list.first(), 4, {});
    CHECK_EQ(state.mask.value, prefix == 0 ? 0u : prefix == 1 ? 0x80000000u : 0xffffffffu);
  }
}

TEST_CASE("iphelper: an address not yet checked, or found twice on the link, is left out") {
  adapter_list list;
  auto& only = list.add(4, 10);
  for (const auto state : {IpDadStateInvalid, IpDadStateTentative, IpDadStateDuplicate}) {
    list.unicast(only, v4(7), 24, state);
    list.unicast(only, v6(7), 64, state);
  }
  list.unicast(only, v4(1), 24, IpDadStateDeprecated);
  list.unicast(only, v6(1), 64, IpDadStateDeprecated);
  std::array<address6, 4> out;
  const auto state = iphelper::detail::select_interface(list.first(), 4, out);
  CHECK((state.address == v4(1)));
  CHECK_EQ(state.count6, 1u);
  CHECK((out[0].address == v6(1)));
}

TEST_CASE("iphelper: an interface that is missing is index 0, one that is down is not running") {
  adapter_list list;
  list.add(5, 10).IfIndex = 0; // up, but without IPv4
  auto& down = list.add(4, 10);
  down.OperStatus = IfOperStatusDown;
  down.IfIndex = 0;
  CHECK((iphelper::detail::select_interface(list.first(), 7, {}) == interface_state{}));
  CHECK((iphelper::detail::select_interface(list.first(), 0, {}) == interface_state{}));
  CHECK((iphelper::detail::select_interface(list.first(), 4, {}) == interface_state{.index = 4}));
}

TEST_CASE("iphelper: Windows' loopback interface has 127.0.0.1/8 and ::1/128") {
  std::array<address6, 2> out;
  const interface_state state = iphelper::read_interface(loopback_index, out);
  CHECK((state == interface_state{.index = loopback_index,
                                  .running = true,
                                  .address = io::ipv4_address::from_octets(127, 0, 0, 1),
                                  .mask = io::ipv4_address::from_octets(255, 0, 0, 0),
                                  .count6 = 1}));
  CHECK((out[0] == address6{io::ipv6_address::loopback(), 128}));
  CHECK((iphelper::read_interface(0x7fffffff, out) == interface_state{}));
}

TEST_CASE("iphelper: an interface is found by its name, then by its index") {
  CHECK_EQ(iphelper::find_interface(loopback_name), loopback_index);
  CHECK_EQ(iphelper::find_interface("1"), loopback_index);
  // A view into a longer text ends where it says.
  CHECK_EQ(iphelper::find_interface(std::string_view("1234").substr(0, 1)), loopback_index);
  using std::string_view_literals::operator""sv;
  const std::string long_name(4000, 'x');
  for (const std::string_view none :
       {""sv, "no such interface"sv, "1x"sv, "-1"sv, "0"sv, "2147483647"sv, "99999999999"sv,
        "Loopback Pseudo-Interface 1\0x"sv, "\xff\xfe"sv, std::string_view(long_name)})
    CHECK_EQ(iphelper::find_interface(none), 0u);
}

TEST_CASE("iphelper: the default interface is the one Windows sends to a distant address by") {
  ::DWORD best = 0;
  // A question to the routing table: no packet leaves.
  if (::GetBestInterface(::htonl(v4(1).value), &best) != NO_ERROR)
    SKIP("this machine has no default route");
  const std::uint32_t index = iphelper::default_interface();
  CHECK_EQ(index, best);
  CHECK(iphelper::read_interface(index, {}).running);
}

TEST_CASE("iphelper: the IPv4 name servers are among those of the whole machine") {
  std::array<io::ipv4_address, 8> servers;
  const std::size_t count = iphelper::name_servers(std::span<io::ipv4_address>(servers));
  if (count == 0)
    SKIP("this machine has no IPv4 name server");
  // The older call that lists them, as text.
  ::ULONG size = 0;
  REQUIRE(::GetNetworkParams(nullptr, &size) == ERROR_BUFFER_OVERFLOW);
  const auto room = std::make_unique<std::byte[]>(size);
  auto* const machine = reinterpret_cast<::FIXED_INFO*>(room.get());
  REQUIRE(::GetNetworkParams(machine, &size) == NO_ERROR);
  std::vector<io::ipv4_address> listed;
  for (const auto* each = &machine->DnsServerList; each != nullptr; each = each->Next)
    if (const auto address = io::parse_ipv4(each->IpAddress.String))
      listed.push_back(*address);
  for (const io::ipv4_address& server : std::span(servers).first(count))
    CHECK(std::ranges::contains(listed, server));
  std::array<io::ipv6_address, 8> both;
  const std::size_t count6 = iphelper::name_servers(std::span<io::ipv6_address>(both));
  CHECK(std::ranges::contains(std::span(both).first(count6), io::ipv6_address::mapped(servers[0])));
}

TEST_CASE("iphelper: a watch rings a doorbell for addresses, interfaces and routes at its start") {
  iocp::port port;
  iocp::doorbell bell = iocp::doorbell::open(port);
  struct waiter {
    static task<void> wait(iocp::doorbell& on, std::uint64_t* rings) {
      if (co_await on.wait())
        *rings = on.rings();
    }
  };
  std::uint64_t rings = 0;
  start_detached(waiter::wait(bell, &rings));
  {
    const iphelper::change_watch watch(
        [](void* on) noexcept { static_cast<iocp::doorbell*>(on)->ring(); }, &bell);
    const auto end = iocp::monotonic_clock{}.now() + time::seconds(5);
    while (rings == 0 && iocp::monotonic_clock{}.now() < end)
      port.wait(iocp::monotonic_clock{}.now() + time::milliseconds(10));
  }
  // One for the routes; two each for the others, which are watched in both families.
  CHECK(rings >= 5);
}

TEST_CASE("iphelper: watches start and end without waiting for a change") {
  std::atomic<unsigned> calls = 0;
  const auto count = [](void* on) noexcept { ++*static_cast<std::atomic<unsigned>*>(on); };
  for (int i = 0; i < 50; ++i)
    const iphelper::change_watch watch(count, &calls);
  const unsigned before = calls;
  CHECK(before >= 250);
  ::Sleep(50);
  CHECK_EQ(calls.load(), before);
}
