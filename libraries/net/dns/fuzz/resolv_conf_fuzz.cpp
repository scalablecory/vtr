// Fuzzes the resolver configuration parser on arbitrary text: it returns at most the
// span's size, and parsing the same text into a larger span gives the same first servers;
// so does the IPv6 form, whose servers hold the IPv4 form's, mapped, in order.
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/search_list.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  std::array<vtr::io::ipv4_address, 3> few{};
  std::array<vtr::io::ipv4_address, 16> many{};
  const std::size_t n = vtr::dns::parse_resolv_conf(text, few);
  const std::size_t m = vtr::dns::parse_resolv_conf(text, many);
  if (n > few.size() || m < n)
    __builtin_trap();
  for (std::size_t i = 0; i < n; ++i)
    if (few[i] != many[i])
      __builtin_trap();
  // Into IPv6 addresses: the same bound and prefix, and every IPv4 server is among them,
  // mapped, in the same order (none link-local).
  std::array<vtr::io::ipv6_address, 3> few6{};
  std::array<vtr::io::ipv6_address, 48> many6{};
  const std::size_t n6 = vtr::dns::parse_resolv_conf(text, few6);
  const std::size_t m6 = vtr::dns::parse_resolv_conf(text, many6);
  if (n6 > few6.size() || m6 < n6)
    __builtin_trap();
  for (std::size_t i = 0; i < n6; ++i)
    if (few6[i] != many6[i] || few6[i].is_link_local())
      __builtin_trap();
  std::size_t next = 0;
  for (std::size_t i = 0; i < m6 && next < m && m6 < many6.size() && m < many.size(); ++i)
    if (many6[i] == vtr::io::ipv6_address::mapped(many[next]))
      ++next;
  if (m6 < many6.size() && m < many.size() && next != m)
    __builtin_trap();
  // The search line: views into the text, the same first ones whatever the room, none empty; and
  // a list made of them completes a name with each to one that begins and ends as it should.
  std::array<std::string_view, 2> few_suffixes;
  std::array<std::string_view, 16> many_suffixes;
  const std::size_t s = vtr::dns::parse_search_line(text, few_suffixes);
  const std::size_t all = vtr::dns::parse_search_line(text, many_suffixes);
  if (s > few_suffixes.size() || all > many_suffixes.size() || all < s)
    __builtin_trap();
  for (std::size_t i = 0; i < all; ++i)
    if (many_suffixes[i].empty() || many_suffixes[i].data() < text.data() ||
        many_suffixes[i].data() + many_suffixes[i].size() > text.data() + text.size() ||
        (i < s && many_suffixes[i].data() != few_suffixes[i].data()))
      __builtin_trap();
  const std::uint8_t ndots = vtr::dns::parse_ndots(text);
  if (ndots > 15)
    __builtin_trap();
  static vtr::dns::search_list list;
  list.set(std::span<const std::string_view>(many_suffixes).first(all), ndots);
  if (list.size() > all)
    __builtin_trap();
  for (std::size_t i = 0; i < list.size(); ++i) {
    const vtr::dns::host_text whole = list.complete("printer", i);
    if (whole.c_str() &&
        (!whole.view().starts_with("printer.") || !whole.view().ends_with(list[i])))
      __builtin_trap();
  }
  return 0;
}
