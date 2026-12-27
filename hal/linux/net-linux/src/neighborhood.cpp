// system_neighborhood: which links this system has, by rtnetlink(7), and when that changes.
#include <vtr/net/system_neighborhood.hpp>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <linux/if_addr.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>

namespace vtr::net {

namespace {

// A link that may count, once it has an address.
struct candidate {
  link_info info;
  std::size_t lasting = 0; // how many of the IPv6 addresses, the first ones, are there to stay
};
// More than this many links at once, containers' included, are not looked at.
constexpr std::size_t most_candidates = 64;

struct candidates {
  std::array<candidate, most_candidates> all{};
  std::size_t count = 0;
  [[nodiscard]] candidate* of(unsigned number) noexcept {
    const auto end = all.begin() + count;
    const auto found = std::find_if(
        all.begin(), end, [&](const candidate& each) { return each.info.number == number; });
    return found != end ? &*found : nullptr;
  }
};

// The bytes of an attribute, and what a number in it says.
template <class T>
T value_of(const ::rtattr& attribute) noexcept {
  T value{};
  std::memcpy(&value, RTA_DATA(&attribute),
              std::min(sizeof value, std::size_t{RTA_PAYLOAD(&attribute)}));
  return value;
}
// Calls `each(attribute)` for those behind a message's fixed part of type Fixed.
template <class Fixed>
void for_attributes(const ::nlmsghdr& message, auto each) {
  auto left = static_cast<int>(message.nlmsg_len - NLMSG_LENGTH(sizeof(Fixed)));
  const auto* at = reinterpret_cast<const ::rtattr*>(
      static_cast<const char*>(NLMSG_DATA(&message)) + NLMSG_ALIGN(sizeof(Fixed)));
  for (; RTA_OK(at, left); at = RTA_NEXT(at, left))
    each(*at);
}

void take_link(const ::nlmsghdr& message, const link_choice& which, candidates& found) noexcept {
  ::ifinfomsg link{};
  std::memcpy(&link, NLMSG_DATA(&message), sizeof link);
  constexpr unsigned works = IFF_UP | IFF_RUNNING;
  if ((link.ifi_flags & works) != works || found.count == found.all.size())
    return;
  const char* name = nullptr;
  std::uint32_t returns = 0;
  for_attributes<::ifinfomsg>(message, [&](const ::rtattr& each) {
    if (each.rta_type == IFLA_IFNAME)
      name = static_cast<const char*>(RTA_DATA(&each));
    else if (each.rta_type == IFLA_CARRIER_UP_COUNT)
      returns = value_of<std::uint32_t>(each);
  });
  if (name == nullptr)
    return;
  if (which.only != nullptr) {
    if (std::string_view(which.only) != name)
      return;
  } else if ((link.ifi_flags & IFF_LOOPBACK) != 0 || (link.ifi_flags & IFF_MULTICAST) == 0 ||
             (!which.virtual_links && !detail::has_device(name))) {
    return;
  }
  candidate& next = found.all[found.count++];
  next.info.number = static_cast<unsigned>(link.ifi_index);
  next.info.returns = returns;
}

void take_ipv4(link_info& link, io::ipv4_address address, std::uint8_t prefix) noexcept {
  // One that the machine gave itself (169.254.0.0/16) is only for want of another.
  const auto own = [](io::ipv4_address a) { return a.octet(0) == 169 && a.octet(1) == 254; };
  if (!link.ipv4.is_any() && !(own(link.ipv4) && !own(address)))
    return;
  link.ipv4 = address;
  link.ipv4_prefix = prefix;
}
// The link-local one is first and those that change by themselves (RFC 8981) are last, so that
// what is left out is of the latter.
void take_ipv6(candidate& at, const io::ipv6_address& address, std::uint8_t prefix,
               bool temporary) noexcept {
  link_info& link = at.info;
  const std::size_t place = address.is_link_local() ? 0 : temporary ? link.ipv6_count : at.lasting;
  if (place >= link_info::max_ipv6)
    return;
  const std::size_t kept = std::min<std::size_t>(link.ipv6_count, link_info::max_ipv6 - 1);
  std::copy_backward(link.ipv6.begin() + place, link.ipv6.begin() + kept,
                     link.ipv6.begin() + kept + 1);
  std::copy_backward(link.ipv6_prefix.begin() + place, link.ipv6_prefix.begin() + kept,
                     link.ipv6_prefix.begin() + kept + 1);
  link.ipv6[place] = address;
  link.ipv6_prefix[place] = prefix;
  link.ipv6_count = static_cast<std::uint8_t>(kept + 1);
  if (!temporary && at.lasting < link_info::max_ipv6)
    ++at.lasting;
}

void take_address(const ::nlmsghdr& message, candidates& found) noexcept {
  ::ifaddrmsg head{};
  std::memcpy(&head, NLMSG_DATA(&message), sizeof head);
  candidate* const at = found.of(head.ifa_index);
  if (at == nullptr)
    return;
  std::uint32_t flags = head.ifa_flags;
  const ::rtattr *local = nullptr, *other = nullptr;
  for_attributes<::ifaddrmsg>(message, [&](const ::rtattr& each) {
    if (each.rta_type == IFA_LOCAL)
      local = &each;
    else if (each.rta_type == IFA_ADDRESS)
      other = &each; // the same, or the other end of a line
    else if (each.rta_type == IFA_FLAGS)
      flags = value_of<std::uint32_t>(each);
  });
  const ::rtattr* const own = local != nullptr ? local : other;
  // Not one that the system still asks the others about, or that another has.
  if (own == nullptr || (flags & IFA_F_DADFAILED) != 0 ||
      ((flags & IFA_F_TENTATIVE) != 0 && (flags & IFA_F_OPTIMISTIC) == 0))
    return;
  if (head.ifa_family == AF_INET)
    take_ipv4(at->info, {ntohl(value_of<std::uint32_t>(*own))}, head.ifa_prefixlen);
  else if (head.ifa_family == AF_INET6)
    take_ipv6(*at, {value_of<std::array<std::uint8_t, 16>>(*own)}, head.ifa_prefixlen,
              (flags & (IFA_F_TEMPORARY | IFA_F_DEPRECATED)) != 0);
}

// Asks for all links or all addresses, and calls `each(message)`. False when the system does not
// say all of it: then it is asked again, at the next change.
bool ask_all(int fd, std::uint16_t what, std::uint32_t number, auto each) noexcept {
  struct {
    ::nlmsghdr head;
    ::rtgenmsg family;
  } question{};
  question.head.nlmsg_len = NLMSG_LENGTH(sizeof question.family);
  question.head.nlmsg_type = what;
  question.head.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
  question.head.nlmsg_seq = number;
  question.family.rtgen_family = AF_UNSPEC;
  if (::send(fd, &question, question.head.nlmsg_len, 0) < 0)
    return false;
  // As large as a part of the answer can be (rtnetlink(7) gives a page or 32 KiB).
  alignas(::nlmsghdr) std::array<char, 32768> room;
  while (true) {
    const ::ssize_t got = ::recv(fd, room.data(), room.size(), MSG_DONTWAIT | MSG_TRUNC);
    if (got <= 0 || got > static_cast<::ssize_t>(room.size()))
      return false;
    auto left = static_cast<unsigned>(got);
    for (auto* at = reinterpret_cast<const ::nlmsghdr*>(room.data()); NLMSG_OK(at, left);
         at = NLMSG_NEXT(at, left)) {
      if (at->nlmsg_seq != number)
        continue; // the rest of an answer that was given up
      if (at->nlmsg_type == NLMSG_DONE)
        return true;
      if (at->nlmsg_type == NLMSG_ERROR)
        return false;
      each(*at);
    }
  }
}

[[noreturn]] void refuse(int why) {
  if (why == EMFILE || why == ENFILE)
    raise<out_of_space>(errc::no_descriptors);
  if (why == ENOBUFS || why == ENOMEM)
    raise<out_of_space>(errc::no_buffer_space);
  raise<io_failure>(neighborhood_error::not_allowed);
}

// A socket to rtnetlink that hears of changes in `groups`.
uring::fd_handle open_netlink(uring::ring& on, std::uint32_t groups) {
  uring::fd_handle made(
      on, ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE));
  ::sockaddr_nl here{};
  here.nl_family = AF_NETLINK;
  here.nl_groups = groups;
  if (!made.valid() ||
      ::bind(made.fd(), reinterpret_cast<const ::sockaddr*>(&here), sizeof here) != 0)
    refuse(errno);
  return made;
}

// Links that stand on others: a bridge on a bond on a card, and no further.
bool leads_to_device(const char* link, const char* root, int deeper) noexcept {
  std::array<char, PATH_MAX> path;
  const auto written = [&](int size) { return size > 0 && size < static_cast<int>(path.size()); };
  if (!written(std::snprintf(path.data(), path.size(), "%s/%s/device", root, link)))
    return false;
  if (::access(path.data(), F_OK) == 0)
    return true;
  if (deeper == 0 || !written(std::snprintf(path.data(), path.size(), "%s/%s", root, link)))
    return false;
  ::DIR* const all = ::opendir(path.data());
  if (all == nullptr)
    return false;
  constexpr std::string_view lower = "lower_";
  bool leads = false;
  while (const ::dirent* const each = leads ? nullptr : ::readdir(all))
    if (std::string_view(each->d_name).starts_with(lower))
      leads = leads_to_device(each->d_name + lower.size(), root, deeper - 1);
  ::closedir(all);
  return leads;
}

time::duration read_clock(::clockid_t which) noexcept {
  ::timespec now{};
  ::clock_gettime(which, &now);
  return time::seconds(now.tv_sec) + time::nanoseconds(now.tv_nsec);
}
clocks_now read_clocks() noexcept { // in this order, which a list in braces keeps
  return {read_clock(CLOCK_MONOTONIC), read_clock(CLOCK_BOOTTIME), read_clock(CLOCK_MONOTONIC)};
}

} // namespace

bool detail::has_device(const char* link, const char* root) noexcept {
  return leads_to_device(link, root, 3);
}

system_neighborhood::system_neighborhood(uring::ring& on, exec::executor& loop,
                                         const link_choice& which)
    : ring_(&on), loop_(&loop), which_(which), watch_(read_clocks()),
      questions_(open_netlink(on, 0)),
      news_(open_netlink(on, RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR)) {}

bool system_neighborhood::empty_news() noexcept {
  std::array<char, 1024> room; // what is said does not matter, but that something is
  bool some = false;
  // One that says "too many" (ENOBUFS) is news as well.
  while (::recv(news_.fd(), room.data(), room.size(), MSG_DONTWAIT) >= 0 || errno == ENOBUFS)
    some = true;
  return some;
}

bool system_neighborhood::look() noexcept {
  candidates found;
  const bool all = ask_all(questions_.fd(), RTM_GETLINK, ++asked_,
                           [&](const ::nlmsghdr& message) {
                             if (message.nlmsg_type == RTM_NEWLINK)
                               take_link(message, which_, found);
                           }) &&
                   ask_all(questions_.fd(), RTM_GETADDR, ++asked_, [&](const ::nlmsghdr& message) {
                     if (message.nlmsg_type == RTM_NEWADDR)
                       take_address(message, found);
                   });
  if (!all)
    return false;
  count_ = 0;
  last_ = {};
  for (std::size_t i = 0; i < found.count; ++i) {
    const link_info& each = found.all[i].info;
    if (each.ipv4.is_any() && each.ipv6_count == 0)
      continue;
    if (count_ < last_.size())
      last_[count_] = each;
    ++count_;
  }
  return true;
}

std::size_t system_neighborhood::links(std::span<link_info> out) noexcept {
  (void)empty_news(); // before: what changes from now on is news
  (void)look();
  (void)sleeps();
  std::copy_n(last_.begin(), std::min({count_, out.size(), last_.size()}), out.begin());
  return count_;
}

std::uint32_t system_neighborhood::sleeps() noexcept {
  return sleeps_ = watch_.sleeps(read_clocks());
}

own_name system_neighborhood::called() const noexcept {
  char name[HOST_NAME_MAX + 1]{};
  return ::gethostname(name, sizeof name) == 0 ? own_name(name) : own_name();
}

task<bool> system_neighborhood::changed(io::cancel_token stop) {
  while (!stop.requested()) {
    if (empty_news() || watch_.sleeps(read_clocks()) != sleeps_)
      co_return true;
    io::linked_cancel_source look(stop);
    const exec::executor::deadline timer(*loop_, look.source(),
                                         loop_->now() + sleep_watch::seen_within);
    const auto ready = co_await io::slot_awaiter<detail::readable_ops>{*ring_, vtr::lease{},
                                                                       news_.fd(), look.token()};
    if (!ready.status && ready.status.error() != io::error::canceled)
      io::raise_failure(ready.status.error());
  }
  co_return false;
}

system_group_socket system_neighborhood::join(unsigned number) {
  constexpr std::uint16_t mdns_port = 5353;
  return {*ring_, number, mdns_port};
}
system_group_socket system_neighborhood::ask(unsigned number) { return {*ring_, number, 0}; }

} // namespace vtr::net
