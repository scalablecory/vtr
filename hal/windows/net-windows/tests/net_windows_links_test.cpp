// The links of a Windows system and the sockets in the group of multicast DNS there, and a name on
// them. What has a socket is on the loopback interface, and nothing leaves it. Which links count is
// asked of tables that stand in for Windows', by the import pointers of the calls that read them:
// a test changes no setting of the computer.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/neighbors/find_services.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/neighborhood_contract.hpp>
#include <vtr/testing/testing.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

#include <iphlpapi.h>

using namespace vtr;
using namespace vtr::literals;
using net::system_network;
using net::testing::network_cases::holding;

namespace vtr::iocp::testing { // hal/windows/iocp/tests/iocp_loopback_only.cpp
int refuse_binds(int count, int error, int after = 0) noexcept;
} // namespace vtr::iocp::testing

namespace {

template <class F>
F imported(const wchar_t* library, const char* name) {
  return reinterpret_cast<F>(
      reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(library), name)));
}

// A table as Windows gives it, with room for several rows.
template <class Table, class Row>
struct rows_of {
  static constexpr std::size_t most = 24;
  alignas(Table) std::array<std::byte, sizeof(Table) + most * sizeof(Row)> room{};
  Table* set(std::span<const Row> rows) {
    auto* const made = reinterpret_cast<Table*>(room.data());
    made->NumEntries = static_cast<ULONG>(rows.size());
    std::copy(rows.begin(), rows.end(), made->Table);
    return made;
  }
};

// What Windows is made to say while one of these lives.
struct computer {
  std::array<::MIB_IF_ROW2, 24> links{};
  std::size_t link_count = 0;
  std::array<::MIB_UNICASTIPADDRESS_ROW, 24> addresses{};
  std::size_t address_count = 0;
  unsigned way_out = 0, way_out6 = 0; // the links of the default routes
  bool silent = false;                // Windows does not tell

  rows_of<::MIB_IF_TABLE2, ::MIB_IF_ROW2> of_links;
  rows_of<::MIB_UNICASTIPADDRESS_TABLE, ::MIB_UNICASTIPADDRESS_ROW> of_addresses;
  rows_of<::MIB_IPFORWARD_TABLE2, ::MIB_IPFORWARD_ROW2> of_routes;

  computer() { now = this; }
  ~computer() { now = nullptr; }
  computer(const computer&) = delete;
  computer& operator=(const computer&) = delete;
  static inline computer* now = nullptr;

  // An interface that is up.
  ::MIB_IF_ROW2& link(unsigned number, ::IFTYPE type, bool hardware) {
    ::MIB_IF_ROW2& row = links[link_count++];
    row = {};
    row.InterfaceIndex = number;
    row.Type = type;
    row.OperStatus = IfOperStatusUp;
    row.InterfaceAndOperStatusFlags.HardwareInterface = hardware ? 1 : 0;
    return row;
  }
  ::MIB_UNICASTIPADDRESS_ROW& address(unsigned link, const char* text, std::uint8_t prefix) {
    ::MIB_UNICASTIPADDRESS_ROW& row = addresses[address_count++];
    row = {};
    row.InterfaceIndex = link;
    row.OnLinkPrefixLength = prefix;
    row.DadState = IpDadStatePreferred;
    row.SuffixOrigin = IpSuffixOriginLinkLayerAddress;
    row.CreationTimeStamp.QuadPart = 100ll << 20;
    if (std::string_view(text).contains(':')) {
      row.Address.si_family = AF_INET6;
      CHECK(::inet_pton(AF_INET6, text, &row.Address.Ipv6.sin6_addr) == 1);
    } else {
      row.Address.si_family = AF_INET;
      CHECK(::inet_pton(AF_INET, text, &row.Address.Ipv4.sin_addr) == 1);
    }
    return row;
  }
};

DWORD WINAPI told_links(::MIB_IF_TABLE2** out) {
  static const auto real = imported<decltype(&::GetIfTable2)>(L"iphlpapi.dll", "GetIfTable2");
  computer* const now = computer::now;
  if (now == nullptr)
    return real(out);
  if (now->silent)
    return ERROR_ACCESS_DENIED;
  *out = now->of_links.set(std::span(now->links).first(now->link_count));
  return NO_ERROR;
}
DWORD WINAPI told_addresses(::ADDRESS_FAMILY family, ::MIB_UNICASTIPADDRESS_TABLE** out) {
  static const auto real =
      imported<decltype(&::GetUnicastIpAddressTable)>(L"iphlpapi.dll", "GetUnicastIpAddressTable");
  computer* const now = computer::now;
  if (now == nullptr)
    return real(family, out);
  *out = now->of_addresses.set(std::span(now->addresses).first(now->address_count));
  return NO_ERROR;
}
DWORD WINAPI told_routes(::ADDRESS_FAMILY family, ::MIB_IPFORWARD_TABLE2** out) {
  static const auto real =
      imported<decltype(&::GetIpForwardTable2)>(L"iphlpapi.dll", "GetIpForwardTable2");
  computer* const now = computer::now;
  if (now == nullptr)
    return real(family, out);
  ::MIB_IPFORWARD_ROW2 route{};
  route.InterfaceIndex = family == AF_INET ? now->way_out : now->way_out6;
  route.DestinationPrefix.Prefix.si_family = family;
  if (route.InterfaceIndex == 0)
    return ERROR_NOT_FOUND;
  *out = now->of_routes.set(std::span(&route, 1));
  return NO_ERROR;
}
DWORD WINAPI told_interface(::MIB_IPINTERFACE_ROW* row) {
  static const auto real =
      imported<decltype(&::GetIpInterfaceEntry)>(L"iphlpapi.dll", "GetIpInterfaceEntry");
  if (computer::now == nullptr)
    return real(row);
  row->Connected = TRUE;
  return NO_ERROR;
}
void WINAPI freed(void* table) {
  static const auto real = imported<decltype(&::FreeMibTable)>(L"iphlpapi.dll", "FreeMibTable");
  computer* const now = computer::now;
  if (now != nullptr &&
      (table == now->of_links.room.data() || table == now->of_addresses.room.data() ||
       table == now->of_routes.room.data()))
    return;
  real(table);
}

// The last watch of the addresses, so that a test can say that one has changed.
::PUNICAST_IPADDRESS_CHANGE_CALLBACK watcher = nullptr;
void* watched_for = nullptr;
DWORD WINAPI watched(::ADDRESS_FAMILY family, ::PUNICAST_IPADDRESS_CHANGE_CALLBACK call, void* with,
                     BOOLEAN at_once, HANDLE* handle) {
  static const auto real = imported<decltype(&::NotifyUnicastIpAddressChange)>(
      L"iphlpapi.dll", "NotifyUnicastIpAddressChange");
  watcher = call;
  watched_for = with;
  return real(family, call, with, at_once, handle);
}

// For so long the computer is made to have slept, in 100 ns.
::ULONGLONG slept = 0;
void WINAPI time_in_all(::PULONGLONG out) {
  static const auto real =
      imported<decltype(&::QueryInterruptTime)>(L"kernelbase.dll", "QueryInterruptTime");
  real(out);
  *out += slept;
}

// The option that Windows is made to refuse, and with what.
struct refused_option {
  int level = -1, name = 0, error = 0;
};
refused_option no_option;
int WSAAPI checked_option(SOCKET socket, int level, int name, const char* value, int size) {
  static const auto real = imported<decltype(&::setsockopt)>(L"ws2_32.dll", "setsockopt");
  if (level == no_option.level && name == no_option.name) {
    ::WSASetLastError(no_option.error);
    return SOCKET_ERROR;
  }
  return real(socket, level, name, value, size);
}

} // namespace

extern "C" {
// The import pointers that the libraries' calls go through.
extern decltype(&::GetIfTable2) const vtr_import_links __asm__("__imp_GetIfTable2");
decltype(&::GetIfTable2) const vtr_import_links = &told_links;
extern decltype(&::GetUnicastIpAddressTable)
    const vtr_import_addresses __asm__("__imp_GetUnicastIpAddressTable");
decltype(&::GetUnicastIpAddressTable) const vtr_import_addresses = &told_addresses;
extern decltype(&::GetIpForwardTable2) const vtr_import_routes __asm__("__imp_GetIpForwardTable2");
decltype(&::GetIpForwardTable2) const vtr_import_routes = &told_routes;
extern decltype(&::GetIpInterfaceEntry)
    const vtr_import_interface __asm__("__imp_GetIpInterfaceEntry");
decltype(&::GetIpInterfaceEntry) const vtr_import_interface = &told_interface;
extern decltype(&::FreeMibTable) const vtr_import_free __asm__("__imp_FreeMibTable");
decltype(&::FreeMibTable) const vtr_import_free = &freed;
extern decltype(&::NotifyUnicastIpAddressChange)
    const vtr_import_watch __asm__("__imp_NotifyUnicastIpAddressChange");
decltype(&::NotifyUnicastIpAddressChange) const vtr_import_watch = &watched;
extern decltype(&::QueryInterruptTime) const vtr_import_time __asm__("__imp_QueryInterruptTime");
decltype(&::QueryInterruptTime) const vtr_import_time = &time_in_all;
extern decltype(&::setsockopt) const vtr_import_setsockopt __asm__("__imp_setsockopt");
decltype(&::setsockopt) const vtr_import_setsockopt = &checked_option;
}

namespace {

constexpr net::link_choice this_computer{.only = "Loopback Pseudo-Interface 1"};
constexpr net::link_choice virtual_too{.virtual_links = true};
constexpr unsigned loopback_number = 1;
constexpr auto here = io::ipv4_address::from_octets(127, 0, 0, 1);
constexpr ::IFTYPE ethernet = IF_TYPE_ETHERNET_CSMACD, wireless = IF_TYPE_IEEE80211;

struct contract_fixture {
  auto& network() noexcept { return net; }
  static net::link_choice choice() noexcept { return this_computer; }
  bool run(task<void> work) {
    net::run(net, [&](auto&) { return std::move(work); });
    return true;
  }
  system_network net;
};

struct seen_links {
  std::array<net::link_info, net::max_links> all{};
  std::size_t count = 0;
  explicit seen_links(net::system_neighborhood& around) : count(around.links(all)) {}
  // Their numbers, a digit each.
  [[nodiscard]] unsigned numbers() const {
    unsigned said = 0;
    for (std::size_t i = 0; i < std::min(count, all.size()); ++i)
      said = said * 10 + all[i].number;
    return said;
  }
};

io::ipv6_address six(const char* text) {
  io::ipv6_address address;
  CHECK(::inet_pton(AF_INET6, text, address.bytes.data()) == 1);
  return address;
}

// Whether a change is told within 200 ms.
task<bool> told(auto& net, net::system_neighborhood& around) {
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 200_ms);
  co_return co_await around.changed(late.token());
}

DWORD option_of(iocp::native_socket socket, int level, int name) {
  DWORD value = 0;
  int size = sizeof value;
  CHECK(::getsockopt(static_cast<SOCKET>(socket), level, name, reinterpret_cast<char*>(&value),
                     &size) == 0);
  return value;
}

// The code that `call` threw a Kind with, if it did.
template <class Kind>
bool throws(auto call, auto code) {
  try {
    call();
  } catch (const Kind& e) {
    return e.is(code);
  }
  return false;
}

task<void> tells_changes(auto& net) {
  computer windows;
  windows.link(2, ethernet, true);
  ::MIB_UNICASTIPADDRESS_ROW& address = windows.address(2, "192.0.2.2", 24);
  auto around = net.neighborhood();
  CHECK_EQ(seen_links(around).count, 1u);
  // What Windows says when a watch begins, and of a route, is no change.
  bool news = co_await told(net, around);
  CHECK(!news);

  const auto change = [](auto& on, computer& of) -> task<void> {
    co_await on.loop().sleep_for(20_ms);
    (void)of.address(2, "fe80::2", 64);
    watcher(watched_for, nullptr, MibAddInstance);
  };
  net.loop().spawn(change(net, windows));
  news = co_await told(net, around);
  CHECK(news);
  news = co_await told(net, around); // links() has not been asked yet
  CHECK(news);
  CHECK_EQ(seen_links(around).all[0].ipv6_count, 1);
  news = co_await told(net, around);
  CHECK(!news);

  // The cable was out for a moment: the same addresses, made anew.
  const std::uint32_t before = seen_links(around).all[0].returns;
  address.CreationTimeStamp.QuadPart += 5ll << 20;
  CHECK(seen_links(around).all[0].returns == before); // the other one is as old as it was
  windows.addresses[1].CreationTimeStamp.QuadPart += 5ll << 20;
  news = co_await told(net, around);
  CHECK(news);
  CHECK(seen_links(around).all[0].returns != before);

  // Windows does not say: it is as it was.
  windows.silent = true;
  CHECK_EQ(seen_links(around).count, 1u);
}

// IPv6 on a socket of ::1, which hears the group on the loopback interface.
task<void> group_of_ipv6(auto& net) {
  using net::testing::neighborhood_cases::hears;
  const io::ipv6_endpoint at(six("::1"), 45353), group(six("ff02::fb"), 45353);
  auto joined = iocp::udp6_socket::bind(net.port(), at, {.reuse_address = true});
  auto beside = iocp::udp6_socket::bind(net.port(), at, {.reuse_address = true});
  CHECK_EQ(net::detail::use_ipv6(joined.socket(), loopback_number, true), 0);
  CHECK_EQ(net::detail::use_ipv6(beside.socket(), loopback_number, false), 0);
  std::array<std::byte, 16> sent;
  const auto out = co_await beside.send_to(holding(sent, "one"), group);
  CHECK(out.status.has_value());
  const auto heard = co_await hears(net.loop(), joined, "one");
  CHECK(heard && *heard == at);
  const auto not_joined = co_await hears(net.loop(), beside, "one");
  CHECK(!not_joined);
}

// A family that the link has not: a value, as when an address has just gone.
task<void> sends_no_ipv6(auto& net) {
  auto around = net.neighborhood(this_computer);
  auto group = around.join(loopback_number);
  std::array<std::byte, 16> sent;
  const auto out = co_await group.send_to(holding(sent, "one"), {six("ff02::fb"), 5353});
  CHECK(!out.status && out.status.error() == io::error::network_unreachable);
}

// Whether somebody on this computer's own link answers within 300 ms that coffee.local is here.
// (`find` takes no answer of 127.0.0.1: no neighbor is there.)
task<bool> coffee_is_here(auto& net) {
  constexpr std::string_view question("\0\0\0\0\0\1\0\0\0\0\0\0\6coffee\5local\0\0\1\0\1", 30);
  constexpr std::string_view address("\0\4\x7f\0\0\1", 6); // four bytes: 127.0.0.1
  auto around = net.neighborhood(this_computer);
  auto asker = around.ask(loopback_number);
  std::array<std::byte, 512> room;
  (void)co_await asker.send_to(holding(room, question), {six("::ffff:224.0.0.251"), 5353});
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 300_ms);
  const auto got = co_await asker.receive_from(lease::borrow(room), late.token());
  co_return got.status&& got.status->source.port() == 5353 &&
      net::testing::network_cases::text_of(got.buffer).contains(address);
}

// The whole of it, a name for a program and a service of its own.
task<void> has_a_name(auto& net) {
  constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};
  net::machine_name name(net, {.hostname = "coffee", .links = this_computer}, page);
  net::machine_name laptop(net, {.hostname = "laptop", .links = this_computer});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  REQUIRE(named.has_value());
  CHECK(std::string_view(*named) == "coffee");
  CHECK(name.now().trouble == mdns::trouble::none);
  bool answered = co_await coffee_is_here(net);
  CHECK(answered);
  const auto found = co_await laptop.find("coffee.local", 100_ms);
  CHECK(!found && found.error() == io::error::timed_out);
  end.request_cancel();
  co_await net.loop().sleep_for(100_ms);
  answered = co_await coffee_is_here(net);
  CHECK(!answered);
}

// Answers each question for printers that comes on this computer's own link. No service is at a
// loopback address (mdns/answer.hpp), so it names one of a network for documents.
task<void> printer_at_work(auto& net, io::cancel_token stop) {
  namespace say = mdns::testing;
  constexpr auto address = io::ipv4_address::from_octets(192, 0, 2, 9);
  auto around = net.neighborhood(this_computer);
  auto group = around.join(loopback_number);
  std::array<std::byte, 1500> room, sent;
  while (true) {
    const auto got = co_await group.receive_from(lease::borrow(room), stop);
    if (!got.status)
      co_return;
    bool whole = false;
    const say::asked question = say::read(got.buffer.bytes(), whole);
    if (question.count(say::named("_ipp._tcp.local"), dns::type_ptr) == 0)
      continue;
    say::message answer;
    answer.printer("Hall printer", "hall.local", address);
    answer.txt(say::instance("Hall printer"), "\x0aty=Model 5");
    const auto bytes = answer.bytes();
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    (void)co_await group.send_to(holding(sent, text), {six("::ffff:224.0.0.251"), 5353}, stop);
  }
}

task<void> finds_a_printer(auto& net) {
  io::cancel_source end;
  net.loop().spawn(printer_at_work(net, end.token()));
  const auto printers = co_await net::find_services(net, net::kind::printers,
                                                    {.within = 1_s, .links = this_computer});
  end.request_cancel();
  co_await net.loop().sleep_for(100_ms);
  REQUIRE(printers.size() == 1u);
  const net::service& printer = printers.front();
  CHECK(std::string_view(printer.name) == "Hall printer");
  CHECK(std::string_view(io::text(printer.address).c_str()) == "192.0.2.9:631");
  CHECK(printer.text["ty"] == "Model 5");
}

// Another program has port 5353 for itself: the name says so, and its run ends with its stop.
task<void> port_is_taken(auto& net) {
  net::machine_name name(net, {.hostname = "coffee", .links = this_computer});
  io::cancel_source end;
  (void)iocp::testing::refuse_binds(1, WSAEACCES);
  net.loop().spawn(name.run(end.token()));
  co_await net.loop().sleep_for(100_ms);
  CHECK(name.now().trouble == mdns::trouble::port_taken);
  CHECK_EQ(iocp::testing::refuse_binds(0, 0), 0);
  end.request_cancel();
}

} // namespace

TEST_CASE("net windows links: the system's neighborhood passes the contract suite") {
  for (const char* const name : net::testing::neighborhood_case_names) {
    contract_fixture fixture;
    const auto report = net::testing::run_neighborhood_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}

TEST_CASE("net windows links: hardware counts, and the virtual card that the Internet is behind") {
  computer windows;
  windows.link(1, IF_TYPE_SOFTWARE_LOOPBACK, false);
  windows.link(2, wireless, true);
  windows.link(3, ethernet, false); // a virtual machine's switch
  windows.link(4, ethernet, false); // the switch that Windows' own address is on
  windows.link(5, IF_TYPE_PPP, false);
  windows.link(6, ethernet, true).OperStatus = IfOperStatusDown;
  windows.link(7, ethernet, true); // without an address
  for (const unsigned number : {1u, 2u, 3u, 4u, 5u, 6u})
    windows.address(number, "192.0.2.7", 24);
  system_network net;
  auto real = net.neighborhood();
  CHECK_EQ(seen_links(real).numbers(), 2u);
  windows.way_out = 4;
  CHECK_EQ(seen_links(real).numbers(), 24u);
  windows.way_out = 0;
  windows.way_out6 = 3;
  CHECK_EQ(seen_links(real).numbers(), 23u);
  windows.way_out = 5; // a VPN that all packets go through
  CHECK_EQ(seen_links(real).numbers(), 23u);
  auto all = net.neighborhood(virtual_too);
  CHECK_EQ(seen_links(all).numbers(), 2345u);
  auto one = net.neighborhood(this_computer);
  CHECK_EQ(seen_links(one).numbers(), 1u);
  auto none = net.neighborhood({.only = "No such link"});
  CHECK_EQ(seen_links(none).count, 0u);
}

TEST_CASE("net windows links: the addresses to be used, the link-local one first") {
  computer windows;
  windows.link(2, ethernet, true);
  windows.address(2, "169.254.7.7", 16);
  windows.address(2, "192.0.2.6", 24).DadState = IpDadStateDuplicate;
  windows.address(2, "192.0.2.7", 25);
  windows.address(2, "192.0.2.8", 24);
  windows.address(3, "192.0.2.9", 24); // of another link
  windows.address(2, "2001:db8::1", 64).SuffixOrigin = IpSuffixOriginRandom;
  windows.address(2, "2001:db8::2", 64).DadState = IpDadStateDeprecated;
  windows.address(2, "2001:db8::3", 64).DadState = IpDadStateTentative;
  windows.address(2, "2001:db8::4", 60);
  windows.address(2, "fe80::7", 64).SuffixOrigin = IpSuffixOriginRandom;
  system_network net;
  auto around = net.neighborhood();
  const net::link_info link = seen_links(around).all[0];
  CHECK(link.ipv4 == io::ipv4_address::from_octets(192, 0, 2, 7));
  CHECK_EQ(link.ipv4_prefix, 25);
  REQUIRE(link.ipv6_count == 4);
  CHECK(link.ipv6[0] == six("fe80::7"));
  CHECK(link.ipv6[1] == six("2001:db8::4"));
  CHECK_EQ(link.ipv6_prefix[1], 60);
  CHECK(link.ipv6[2] == six("2001:db8::1"));
  CHECK(link.ipv6[3] == six("2001:db8::2"));
  // More than there is room for: one that changes by itself is left out.
  for (const char* const more : {"2001:db8::11", "2001:db8::12", "2001:db8::13", "2001:db8::14",
                                 "2001:db8::15", "2001:db8::16"})
    windows.address(2, more, 64);
  const net::link_info full = seen_links(around).all[0];
  REQUIRE(full.ipv6_count == net::link_info::max_ipv6);
  CHECK(full.ipv6[7] == six("2001:db8::16"));
}

TEST_CASE("net windows links: more links than are used are counted") {
  computer windows;
  for (unsigned number = 2; number < 2 + net::max_links + 1; ++number) {
    windows.link(number, ethernet, true);
    windows.address(number, "192.0.2.7", 24);
  }
  system_network net;
  auto around = net.neighborhood();
  const seen_links links(around);
  CHECK_EQ(links.count, net::max_links + 1);
  CHECK_EQ(links.all[net::max_links - 1].number, unsigned{net::max_links} + 1);
}

TEST_CASE("net windows links: a change of an address or a cable is told, and nothing else") {
  net::run([](auto& net) { return tells_changes(net); });
}

TEST_CASE("net windows links: a computer that slept is told of, by its clocks") {
  const char* const wrong = net::run([](auto& net) {
    return net::testing::neighborhood_cases::tells_of_a_sleep(net, this_computer, [] { ++slept; });
  });
  CHECK_EQ(std::string_view(wrong != nullptr ? wrong : ""), "");
}

TEST_CASE("net windows links: an IPv6 group is heard on its link by who joined") {
  net::run([](auto& net) { return group_of_ipv6(net); });
}

TEST_CASE("net windows links: a send in a family that the link has not is a value") {
  net::run([](auto& net) { return sends_no_ipv6(net); });
}

TEST_CASE("net windows links: a socket sends on its link alone, with 255 hops") {
  system_network net;
  auto around = net.neighborhood(this_computer);
  for (const bool in_the_group : {true, false}) {
    const auto made = in_the_group ? around.join(loopback_number) : around.ask(loopback_number);
    CHECK((made.local_endpoint().port() == 5353) == in_the_group);
    CHECK(made.local_endpoint().address() == io::ipv6_address::mapped(here));
    CHECK_EQ(option_of(made.socket(), IPPROTO_IP, IP_MULTICAST_IF), ::htonl(loopback_number));
    CHECK_EQ(option_of(made.socket(), IPPROTO_IP, IP_UNICAST_IF), loopback_number);
    CHECK_EQ(option_of(made.socket(), IPPROTO_IP, IP_MULTICAST_TTL), 255u);
    CHECK_EQ(option_of(made.socket(), IPPROTO_IP, IP_TTL), 255u);
  }
  const auto v6 = iocp::udp6_socket::bind(net.port(), {six("::1"), 0});
  CHECK_EQ(net::detail::use_ipv6(v6.socket(), loopback_number, false), 0);
  CHECK_EQ(option_of(v6.socket(), IPPROTO_IPV6, IPV6_MULTICAST_IF), loopback_number);
  CHECK_EQ(option_of(v6.socket(), IPPROTO_IPV6, IPV6_UNICAST_IF), loopback_number);
  CHECK_EQ(option_of(v6.socket(), IPPROTO_IPV6, IPV6_MULTICAST_HOPS), 255u);
  CHECK_EQ(option_of(v6.socket(), IPPROTO_IPV6, IPV6_UNICAST_HOPS), 255u);
}

TEST_CASE("net windows links: why there is no socket") {
  system_network net;
  auto around = net.neighborhood(this_computer);
  const auto join = [&] { (void)around.join(loopback_number); };
  (void)iocp::testing::refuse_binds(1, WSAEACCES); // one that keeps the port to itself
  CHECK(throws<state_conflict>(join, errc::address_in_use));
  no_option = {IPPROTO_IP, IP_ADD_MEMBERSHIP, WSAEADDRNOTAVAIL}; // it went meanwhile
  CHECK(throws<state_conflict>(join, errc::not_found));
  no_option.error = WSAENOBUFS;
  CHECK(throws<out_of_space>(join, errc::no_buffer_space));
  no_option.error = WSAEACCES;
  CHECK(throws<io_failure>(join, net::neighborhood_error::not_allowed));
  CHECK(around.ask(loopback_number).local_endpoint().port() != 0); // who asks is in no group
  no_option = {};
  join();
}

TEST_CASE("net windows links: a name on this computer's own link is answered for, until the end") {
  net::run([](auto& net) { return has_a_name(net); });
}

TEST_CASE("net windows links: a printer that answers on this computer's own link is found") {
  net::run([](auto& net) { return finds_a_printer(net); });
}

TEST_CASE("net windows links: a port that somebody keeps is said by the name") {
  net::run([](auto& net) { return port_is_taken(net); });
}
