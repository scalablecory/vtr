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
  // `text` lives as long as the list. The first is the connection's own suffix.
  void suffix(::IP_ADAPTER_ADDRESSES& of, std::wstring_view text) {
    if (of.DnsSuffix == nullptr) {
      of.DnsSuffix = texts_.emplace_back(text).data();
      return;
    }
    auto& made = suffixes_.emplace_back();
    std::ranges::copy(text, made.String);
    auto** at = &of.FirstDnsSuffix;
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
  std::deque<::IP_ADAPTER_DNS_SUFFIX> suffixes_;
  std::deque<std::wstring> texts_;
};

using texts = std::vector<std::string>;
texts suffixes_of(const adapter_list& list, std::wstring_view domain = {},
                  std::wstring_view machine_list = {}) {
  return iphelper::detail::select_name_settings(list.first(), domain, machine_list).suffixes;
}

template <class Address, std::size_t N>
std::vector<Address> servers_of(const adapter_list& list) {
  std::array<Address, N> out{};
  const std::size_t count =
      iphelper::detail::select_name_servers(list.first(), std::span<Address>(out));
  return {out.begin(), out.begin() + static_cast<std::ptrdiff_t>(count)};
}

::MIB_IPFORWARD_ROW2 route(std::uint32_t index, ::ULONG metric, io::ipv4_address to = {},
                           std::uint8_t prefix = 0) {
  ::MIB_IPFORWARD_ROW2 made{};
  made.InterfaceIndex = index;
  made.Metric = metric;
  made.DestinationPrefix.Prefix.Ipv4.sin_family = AF_INET;
  made.DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr = ::htonl(to.value);
  made.DestinationPrefix.PrefixLength = prefix;
  return made;
}
::MIB_IPFORWARD_ROW2 route6(std::uint32_t index, ::ULONG metric, const io::ipv6_address& to = {},
                            std::uint8_t prefix = 0) {
  ::MIB_IPFORWARD_ROW2 made{};
  made.InterfaceIndex = index;
  made.Metric = metric;
  made.DestinationPrefix.Prefix.Ipv6.sin6_family = AF_INET6;
  std::memcpy(&made.DestinationPrefix.Prefix.Ipv6.sin6_addr, to.bytes.data(), to.bytes.size());
  made.DestinationPrefix.PrefixLength = prefix;
  return made;
}
constexpr io::ipv4_address net4(std::uint8_t first, std::uint8_t second = 0) {
  return io::ipv4_address::from_octets(first, second, 0, 0);
}
constexpr io::ipv6_address net6(std::uint16_t first, std::uint16_t second = 0) {
  return io::ipv6_address::from_groups(first, second, 0, 0, 0, 0, 0, 0);
}

using routes = std::vector<::MIB_IPFORWARD_ROW2>;

// The default interface by `table`, where the interfaces cost the same but for number 5, and
// number 9 is not connected.
std::uint32_t chosen(const routes& table, bool v6 = false) {
  return iphelper::detail::select_default(std::span<const ::MIB_IPFORWARD_ROW2>(table), v6,
                                          [](std::uint32_t index) -> std::optional<::ULONG> {
                                            if (index == 9)
                                              return std::nullopt;
                                            return index == 5 ? 100u : 10u;
                                          });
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

TEST_CASE(
    "iphelper: suffixes come as their interfaces' servers do, the connection's own one before "
    "its list, each once") {
  adapter_list list;
  auto& slow = list.add(4, 50);
  list.server(slow, v4(1));
  list.suffix(slow, L"slow.example");
  list.suffix(slow, L"both.example");
  auto& fast = list.add(5, 10);
  list.server(fast, v4(2));
  list.suffix(fast, L"");
  list.suffix(fast, L"first.example");
  list.suffix(fast, L"both.example");
  auto& bare = list.add(6, 5); // servers, and no suffix
  list.server(bare, v4(3));
  auto& down = list.add(7, 1);
  down.OperStatus = IfOperStatusDown;
  list.suffix(down, L"unplugged.example");
  CHECK((suffixes_of(list) == texts{"first.example", "both.example", "slow.example"}));
  // The machine's own domain comes first.
  CHECK((suffixes_of(list, L"slow.example") ==
         texts{"slow.example", "first.example", "both.example"}));
  const auto all = iphelper::detail::select_name_settings(list.first(), {}, {});
  using mapped = io::ipv6_address;
  CHECK((all.servers ==
         std::vector{mapped::mapped(v4(3)), mapped::mapped(v4(2)), mapped::mapped(v4(1))}));
}

TEST_CASE("iphelper: a list of suffixes for the whole machine stands for every other") {
  adapter_list list;
  list.suffix(list.add(4, 50), L"wire.example");
  CHECK((suffixes_of(list, L"home.example", L"b.example,a.example, c.example") ==
         texts{"b.example", "a.example", "c.example"}));
  // One with nothing in it is none.
  CHECK((suffixes_of(list, L"home.example", L" ,") == texts{"home.example", "wire.example"}));
}

TEST_CASE("iphelper: a suffix comes in UTF-8, and one that is not text is left out") {
  adapter_list list;
  auto& only = list.add(4, 50);
  list.suffix(only, L"b\u00fcro.example");
  list.suffix(only, L"\xd800.example"); // half a character
  CHECK((suffixes_of(list) == texts{"b\xc3\xbcro.example"}));
}

TEST_CASE("iphelper: the machine's own settings have the servers that name_servers gives") {
  const auto now = iphelper::read_name_settings();
  std::array<io::ipv6_address, 32> servers;
  const std::size_t count = iphelper::name_servers(std::span<io::ipv6_address>(servers));
  // Without the values: they are this machine's.
  CHECK(std::ranges::equal(now.servers, std::span(servers).first(count)));
  for (const std::string& each : now.suffixes)
    CHECK(!each.empty());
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
  CHECK_EQ(chosen({}), 0u);
  CHECK_EQ(chosen({route(9, 0)}), 0u);
  CHECK_EQ(chosen({route(9, 0), route(5, 0), route(4, 50)}), 4u);
  CHECK_EQ(chosen({route(4, 91), route(5, 0)}), 5u);
  CHECK_EQ(chosen({route(4, 0xffffffff), route(5, 0)}), 5u); // no sum wraps
  auto loopback = route(4, 0);
  loopback.Loopback = TRUE;
  CHECK_EQ(chosen({loopback, route(5, 0)}), 5u);
}

// As OpenVPN's redirect-gateway def1 does. Interface 4 is the cable and 5, though it costs
// more, the VPN.
TEST_CASE("iphelper: a VPN's two half routes win over the default route they leave in place") {
  const routes def1{route(4, 0), route(5, 1, net4(0), 1), route(5, 1, net4(128), 1)};
  CHECK_EQ(chosen(def1), 5u);
  CHECK_EQ(chosen({def1[2], def1[1], def1[0]}), 5u); // in any order
  // One that leaves the local networks out lays many pieces, of different lengths.
  CHECK_EQ(chosen({route(4, 0), route(5, 1, net4(128), 3), route(5, 1, net4(192), 9),
                   route(4, 0, net4(192, 168), 16)}),
           5u);
  // The VPN's own default route, by a lower metric.
  CHECK_EQ(chosen({route(4, 200), route(5, 0)}), 5u);
}

TEST_CASE("iphelper: a VPN's two IPv6 half routes win over the default route") {
  const routes halves{route6(4, 0), route6(5, 1, net6(0), 1), route6(5, 1, net6(0x8000), 1)};
  CHECK_EQ(chosen(halves, true), 5u);
  // The addresses in use today are all in 2000::/3.
  CHECK_EQ(chosen({route6(4, 0), route6(5, 1, net6(0x2000), 3)}, true), 5u);
  CHECK_EQ(chosen({route6(4, 0), route6(5, 1, net6(0x8000), 1)}, true), 4u);
}

TEST_CASE("iphelper: after a VPN has gone the default route's interface is the answer again") {
  CHECK_EQ(chosen({route(4, 0), route(5, 1, net4(0), 1), route(5, 1, net4(128), 1)}), 5u);
  CHECK_EQ(chosen({route(4, 0)}), 4u);
  // Its routes may outlast its connection.
  CHECK_EQ(chosen({route(4, 0), route(9, 1, net4(0), 1), route(9, 1, net4(128), 1)}), 4u);
  CHECK_EQ(chosen({route6(4, 0), route6(9, 1, net6(0), 1), route6(9, 1, net6(0x8000), 1)}, true),
           4u);
}

TEST_CASE("iphelper: a route to one host or to one company's network is not the default one") {
  // A VPN's server, reached by the cable while the VPN has the rest.
  CHECK_EQ(chosen({route(4, 0, net4(198, 51), 32), route(5, 1, net4(128), 1)}), 5u);
  CHECK_EQ(chosen({route(4, 0), route(5, 0, net4(10), 8)}), 4u);
  CHECK_EQ(chosen({route(5, 0, net4(10), 8)}), 0u);
  // Not even one that holds the address which stands for the Internet.
  const io::ipv4_address there = v4(1);
  CHECK_EQ(chosen({route(4, 0), route(5, 0, there, 32)}), 4u);
  CHECK_EQ(chosen({route(4, 0), route(5, 0, there, 25)}), 4u);
  CHECK_EQ(chosen({route(4, 0), route(5, 0, there, 24)}), 5u);
  const io::ipv6_address there6 = v6(1);
  CHECK_EQ(chosen({route6(4, 0), route6(5, 0, there6, 128)}, true), 4u);
  CHECK_EQ(chosen({route6(4, 0), route6(5, 0, there6, 49)}, true), 4u);
  CHECK_EQ(chosen({route6(4, 0), route6(5, 0, there6, 48)}, true), 5u);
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
  ::sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = ::htonl(v4(1).value);
  ::DWORD best = 0;
  // A question to the routing table: no packet leaves.
  if (::GetBestInterfaceEx(reinterpret_cast<::sockaddr*>(&to), &best) != NO_ERROR)
    SKIP("this machine has no IPv4 route out");
  const std::uint32_t index = iphelper::default_interface();
  CHECK_EQ(index, best);
  CHECK(iphelper::read_interface(index, {}).running);
}

TEST_CASE("iphelper: the default IPv6 interface is the one Windows sends to a distant address by") {
  ::sockaddr_in6 to{};
  to.sin6_family = AF_INET6;
  std::memcpy(&to.sin6_addr, v6(1).bytes.data(), sizeof to.sin6_addr);
  ::DWORD best = 0;
  const ::DWORD code = ::GetBestInterfaceEx(reinterpret_cast<::sockaddr*>(&to), &best);
  // Many machines have no IPv6 route out: both have to say so then.
  REQUIRE(code == NO_ERROR || code == ERROR_NETWORK_UNREACHABLE);
  CHECK_EQ(iphelper::default_interface6(), code == NO_ERROR ? best : 0);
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
  // Two each: all are watched in both families.
  CHECK(rings >= 6);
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
