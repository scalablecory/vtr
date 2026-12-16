// hello_web_interface: the Linux host's reading of rtnetlink datagrams for its mDNS part
// (platforms/web-host/linux/include/vtr/web_host/detail/interface.hpp's link_went_down),
// on datagrams built here: a carrier lost and found between two reads of the socket shows
// only in the messages, which the network-namespace tests cannot time.
#include <cstddef>
#include <cstring>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <span>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/detail/interface.hpp>

namespace {

namespace detail = vtr::web::linux_host::detail;

// Appends an RTM_NEWLINK message (or `type`) for interface `index` with `flags` to `out`,
// padded to NLMSG_ALIGNTO as the kernel pads it.
void add_link(std::vector<std::byte>& out, int index, unsigned flags,
              unsigned short type = RTM_NEWLINK) {
  ::nlmsghdr header{};
  header.nlmsg_len = NLMSG_LENGTH(sizeof(::ifinfomsg));
  header.nlmsg_type = type;
  ::ifinfomsg link{};
  link.ifi_index = index;
  link.ifi_flags = flags;
  const std::size_t at = out.size();
  out.resize(at + NLMSG_ALIGN(header.nlmsg_len));
  std::memcpy(out.data() + at, &header, sizeof header);
  std::memcpy(out.data() + at + NLMSG_HDRLEN, &link, sizeof link);
}

constexpr unsigned up = IFF_UP | IFF_RUNNING;
constexpr unsigned down = 0;

} // namespace

TEST_CASE("a link message saying the interface is not running is a link gone down") {
  std::vector<std::byte> data;
  add_link(data, 3, down);
  CHECK(detail::link_went_down(data, 3));
}

TEST_CASE("a link message saying it runs, or about another interface, is not") {
  std::vector<std::byte> running;
  add_link(running, 3, up);
  CHECK(!detail::link_went_down(running, 3));
  std::vector<std::byte> other;
  add_link(other, 4, down);
  CHECK(!detail::link_went_down(other, 3));
}

TEST_CASE("an address or route message is not a link message") {
  std::vector<std::byte> data;
  add_link(data, 3, down, RTM_NEWADDR);
  CHECK(!detail::link_went_down(data, 3));
}

TEST_CASE("every message of a datagram is read: the second one says it went down") {
  std::vector<std::byte> data;
  add_link(data, 4, down);
  add_link(data, 3, up);
  add_link(data, 3, down);
  CHECK(detail::link_went_down(data, 3));
}

TEST_CASE("a cut datagram is read up to its last whole message") {
  std::vector<std::byte> data;
  add_link(data, 3, up);
  add_link(data, 3, down);
  const std::span<const std::byte> whole(data);
  CHECK(detail::link_went_down(whole, 3));
  CHECK(!detail::link_went_down(whole.first(whole.size() - 1), 3));
  CHECK(!detail::link_went_down(whole.first(NLMSG_HDRLEN - 1), 3));
}

TEST_CASE("a message whose length is shorter than its header ends the read") {
  std::vector<std::byte> data;
  add_link(data, 3, down);
  ::nlmsghdr header{};
  std::memcpy(&header, data.data(), sizeof header);
  header.nlmsg_len = sizeof header - 1;
  std::memcpy(data.data(), &header, sizeof header);
  CHECK(!detail::link_went_down(data, 3));
}
