// system_neighborhood: which links this system has, by the IP Helper API, when that changes, and
// the sockets of multicast DNS on one of them.
#include <vtr/net/system_neighborhood.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

#include <iphlpapi.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vtr/core/failure.hpp>

namespace vtr::net {

namespace {

struct free_table {
  void operator()(void* table) const noexcept { ::FreeMibTable(table); }
};
template <class Table>
using table = std::unique_ptr<Table, free_table>;

// The interface with this index; false when there is none.
bool read_row(unsigned number, ::MIB_IF_ROW2& row) noexcept {
  row = {};
  row.InterfaceIndex = number;
  return ::GetIfEntry2(&row) == NO_ERROR;
}
bool is_loopback(const ::MIB_IF_ROW2& row) noexcept {
  return row.Type == IF_TYPE_SOFTWARE_LOOPBACK;
}

// The interfaces by which packets to the Internet leave; 0 for none.
struct ways_out {
  std::uint32_t four = 0, six = 0;
};
ways_out read_ways_out() noexcept {
  try {
    return {iphelper::default_interface(), iphelper::default_interface6()};
  } catch (...) { // Windows does not say: then only hardware counts
    return {};
  }
}

// Whether the interface leads out of this computer (the header comment).
bool is_real(const ::MIB_IF_ROW2& row, const ways_out& out) noexcept {
  if (row.InterfaceAndOperStatusFlags.HardwareInterface != 0)
    return true;
  const bool looks_real = row.Type == IF_TYPE_ETHERNET_CSMACD || row.Type == IF_TYPE_IEEE80211;
  return looks_real && (row.InterfaceIndex == out.four || row.InterfaceIndex == out.six);
}

// What place an address takes among those of its link; the last ones are left out first.
enum class rank : std::uint8_t { link_local, lasting, passing, unusable };
constexpr rank ranks[] = {rank::link_local, rank::lasting, rank::passing};

rank rank_of(const ::MIB_UNICASTIPADDRESS_ROW& row) noexcept {
  // Not one that Windows still asks the others about, or that another has.
  if (row.DadState != IpDadStatePreferred && row.DadState != IpDadStateDeprecated)
    return rank::unusable;
  if (row.Address.si_family == AF_INET) {
    const ULONG address = ::ntohl(row.Address.Ipv4.sin_addr.s_addr);
    // One that the machine gave itself (169.254.0.0/16) is only for want of another.
    return address >> 16 == 0xa9fe ? rank::passing : rank::lasting;
  }
  if (IN6_IS_ADDR_LINKLOCAL(&row.Address.Ipv6.sin6_addr))
    return rank::link_local;
  // Those that change by themselves (RFC 8981), and those on their way out.
  return row.SuffixOrigin == IpSuffixOriginRandom || row.DadState == IpDadStateDeprecated
             ? rank::passing
             : rank::lasting;
}

// The addresses that the link has now, and `returns`. Windows makes all of a link's addresses
// anew when its cable was out, so the time at which the oldest was made is another one then.
void take_addresses(const ::MIB_UNICASTIPADDRESS_TABLE& all, bool ipv4_alone, link_info& link) {
  constexpr unsigned stamp_shift = 20; // of 100 ns: a tenth of a second
  LONGLONG oldest = 0;
  for (const rank place : ranks) {
    for (ULONG i = 0; i < all.NumEntries; ++i) {
      const ::MIB_UNICASTIPADDRESS_ROW& row = all.Table[i];
      if (row.InterfaceIndex != link.number || rank_of(row) != place)
        continue;
      if (row.Address.si_family == AF_INET) {
        if (link.ipv4.is_any()) {
          link.ipv4 = {::ntohl(row.Address.Ipv4.sin_addr.s_addr)};
          link.ipv4_prefix = row.OnLinkPrefixLength;
        }
      } else if (!ipv4_alone && link.ipv6_count < link_info::max_ipv6) {
        std::memcpy(link.ipv6[link.ipv6_count].bytes.data(), &row.Address.Ipv6.sin6_addr, 16);
        link.ipv6_prefix[link.ipv6_count++] = row.OnLinkPrefixLength;
      }
      const LONGLONG made = row.CreationTimeStamp.QuadPart;
      oldest = oldest == 0 ? made : std::min(oldest, made);
    }
  }
  link.returns = static_cast<std::uint32_t>(oldest >> stamp_shift);
}

// The time since Windows started, without and with the time asleep, from its last tick.
time::duration time_awake() noexcept {
  ULONGLONG hundreds = 0; // of ns
  ::QueryUnbiasedInterruptTime(&hundreds);
  return time::nanoseconds(100) * static_cast<std::int64_t>(hundreds);
}
time::duration time_in_all() noexcept {
  ULONGLONG hundreds = 0;
  ::QueryInterruptTime(&hundreds);
  return time::nanoseconds(100) * static_cast<std::int64_t>(hundreds);
}
clocks_now read_clocks() noexcept { // in this order, which a list in braces keeps
  return {time_awake(), time_in_all(), time_awake()};
}

void ring(void* bell) noexcept { static_cast<iocp::doorbell*>(bell)->ring(); }

template <class T>
bool set(iocp::native_socket socket, int level, int name, const T& value) noexcept {
  return ::setsockopt(static_cast<SOCKET>(socket), level, name,
                      reinterpret_cast<const char*>(&value), sizeof value) == 0;
}

// What a family's options on a link came to: 0, or Windows' error.
int last_unless(bool done) noexcept { return done ? 0 : ::WSAGetLastError(); }

// Whether the error says that the link has no such family, or that there is no such link.
bool is_absent(int why) noexcept { return why == WSAEADDRNOTAVAIL || why == WSAEINVAL; }

[[noreturn]] void refuse(int why) {
  if (is_absent(why))
    raise<state_conflict>(errc::not_found);
  if (why == WSAENOBUFS || why == WSA_NOT_ENOUGH_MEMORY)
    raise<out_of_space>(errc::no_buffer_space);
  raise<io_failure>(neighborhood_error::not_allowed);
}

// A socket on the link, of port 5353 and in its groups, or with a port of its own.
iocp::udp6_socket open_socket(iocp::port& on, unsigned number, bool in_the_group) {
  ::MIB_IF_ROW2 row;
  if (!read_row(number, row))
    raise<state_conflict>(errc::not_found);
  constexpr std::uint16_t mdns_port = 5353;
  const bool own = is_loopback(row);
  const io::ipv6_address here =
      own ? io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1))
          : io::ipv6_address::any();
  auto made = iocp::udp6_socket::bind(on, {here, in_the_group ? mdns_port : std::uint16_t{0}},
                                      {.reuse_address = in_the_group});
  const int four = detail::use_ipv4(made.socket(), number, in_the_group);
  const int six = own ? four : detail::use_ipv6(made.socket(), number, in_the_group);
  // One family may be switched off on a link. The other is enough, but not for want of memory.
  for (const int why : {four, six})
    if (why != 0 && (!is_absent(why) || (four != 0 && six != 0)))
      refuse(why);
  return made;
}

} // namespace

int detail::use_ipv4(iocp::native_socket socket, unsigned link, bool joins) noexcept {
  const DWORD index = ::htonl(link); // an address of 0.0.0.0/8 is an index, here and in ip_mreq
  constexpr DWORD ttl = 255;
  ::ip_mreq group{};
  group.imr_multiaddr.s_addr = ::htonl(0xe00000fb); // 224.0.0.251
  group.imr_interface.s_addr = index;
  return last_unless(set(socket, IPPROTO_IP, IP_MULTICAST_IF, index) &&
                     set(socket, IPPROTO_IP, IP_UNICAST_IF, index) &&
                     set(socket, IPPROTO_IP, IP_MULTICAST_TTL, ttl) &&
                     set(socket, IPPROTO_IP, IP_TTL, ttl) &&
                     (!joins || set(socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, group)));
}
int detail::use_ipv6(iocp::native_socket socket, unsigned link, bool joins) noexcept {
  const DWORD index = link;
  constexpr DWORD hops = 255;
  ::ipv6_mreq group{};
  group.ipv6mr_multiaddr.u.Byte[0] = 0xff; // ff02::fb
  group.ipv6mr_multiaddr.u.Byte[1] = 0x02;
  group.ipv6mr_multiaddr.u.Byte[15] = 0xfb;
  group.ipv6mr_interface = index;
  // IPV6_UNICAST_IF is what makes a link-local address reach this link.
  return last_unless(set(socket, IPPROTO_IPV6, IPV6_MULTICAST_IF, index) &&
                     set(socket, IPPROTO_IPV6, IPV6_UNICAST_IF, index) &&
                     set(socket, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, hops) &&
                     set(socket, IPPROTO_IPV6, IPV6_UNICAST_HOPS, hops) &&
                     (!joins || set(socket, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, group)));
}

system_neighborhood::system_neighborhood(iocp::port& on, exec::executor& loop,
                                         const link_choice& which)
    : port_(&on), loop_(&loop), which_(which), asleep_(read_clocks()),
      bell_(iocp::doorbell::open(on)), watch_(&ring, &bell_) {}

void system_neighborhood::look(seen& out) const noexcept {
  ::MIB_IF_TABLE2* rows = nullptr;
  ::MIB_UNICASTIPADDRESS_TABLE* addresses = nullptr;
  if (::GetIfTable2(&rows) != NO_ERROR)
    return;
  const table<::MIB_IF_TABLE2> of_rows(rows);
  if (::GetUnicastIpAddressTable(AF_UNSPEC, &addresses) != NO_ERROR)
    return;
  const table<::MIB_UNICASTIPADDRESS_TABLE> of_addresses(addresses);
  const unsigned only = which_.only != nullptr ? iphelper::find_interface(which_.only) : 0;
  const ways_out leaving = read_ways_out();

  out = {};
  for (ULONG i = 0; i < rows->NumEntries; ++i) {
    const ::MIB_IF_ROW2& row = rows->Table[i];
    if (row.OperStatus != IfOperStatusUp)
      continue;
    if (which_.only != nullptr
            ? row.InterfaceIndex != only
            : is_loopback(row) || (!which_.virtual_links && !is_real(row, leaving)))
      continue;
    link_info link;
    link.number = row.InterfaceIndex;
    take_addresses(*addresses, is_loopback(row), link);
    if (link.ipv4.is_any() && link.ipv6_count == 0)
      continue;
    if (out.count < out.links.size())
      out.links[out.count] = link;
    ++out.count;
  }
}

std::size_t system_neighborhood::links(std::span<link_info> out) noexcept {
  look(last_);
  (void)sleeps();
  std::copy_n(last_.links.begin(), std::min({last_.count, out.size(), last_.links.size()}),
              out.begin());
  return last_.count;
}

std::uint32_t system_neighborhood::sleeps() noexcept {
  return sleeps_ = asleep_.sleeps(read_clocks());
}

own_name system_neighborhood::called() const noexcept {
  // In the program's code page: a name with other letters than ASCII's is none that a program can
  // ask for here.
  char name[256]{};
  ::DWORD size = sizeof name;
  const bool known = ::GetComputerNameExA(::ComputerNameDnsHostname, name, &size) != 0;
  return known ? own_name({name, size}) : own_name();
}

task<bool> system_neighborhood::changed(io::cancel_token stop) {
  bool rung = true;
  while (!stop.requested()) {
    if (asleep_.sleeps(read_clocks()) != sleeps_)
      co_return true;
    // Windows rings for more than what links() says: for a route, and when the watch begins.
    if (rung) {
      seen now = last_;
      look(now);
      if (now != last_)
        co_return true;
    }
    io::linked_cancel_source awake(stop);
    const exec::executor::deadline timer(*loop_, awake.source(),
                                         loop_->now() + sleep_watch::seen_within);
    rung = co_await bell_.wait(awake.token());
  }
  co_return false;
}

system_group_socket system_neighborhood::join(unsigned number) {
  return system_group_socket(open_socket(*port_, number, true));
}
system_group_socket system_neighborhood::ask(unsigned number) {
  return system_group_socket(open_socket(*port_, number, false));
}

} // namespace vtr::net
