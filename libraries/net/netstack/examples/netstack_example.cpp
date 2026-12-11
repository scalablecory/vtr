// netstack: the native IPv4 stack as a frame-in, frame-out machine. A composition attaches
// a packet device (virtio-net, TAP, the simulator) and runs it on the executor; here the
// frames are built by hand and the replies are captured, so nothing else is needed: an ARP
// request and a ping go in, the ARP reply and the echo reply come out.
#include <cstdio>
#include <cstring>
#include <vector>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {
struct still_clock {
  time::instant now() const noexcept { return time::instant{1'000'000'000}; }
};

std::vector<std::vector<std::byte>> sent;
io::result<void> transmit(void*, vtr::lease frame, std::uint32_t) noexcept {
  auto b = frame.bytes();
  sent.emplace_back(b.begin(), b.end());
  return {};
}

const io::mac_address us{{0x02, 0, 0, 0, 0, 2}}, peer{{0x02, 0, 0, 0, 0, 9}};
const auto our_ip = io::ipv4_address::from_octets(10, 0, 0, 2);
const auto peer_ip = io::ipv4_address::from_octets(10, 0, 0, 9);

std::size_t arp_request(std::byte* f) {
  ethernet::write({f, ethernet::header_size},
                  {io::mac_address::broadcast(), peer, ethernet::type_arp});
  ethernet::write_arp({f + ethernet::header_size, ethernet::arp_size},
                      {ethernet::arp_op::request, peer, peer_ip, {}, our_ip});
  return ethernet::header_size + ethernet::arp_size;
}

std::size_t ping(std::byte* f) {
  std::byte* icmp = f + ethernet::header_size + ip::header_size;
  std::memset(icmp, 0, 8 + 4);
  icmp[0] = std::byte{ip::icmp::echo_request};
  icmp[5] = std::byte{1}; // identifier 1
  icmp[7] = std::byte{1}; // sequence 1
  std::memcpy(icmp + 8, "ping", 4);
  const auto sum = ip::checksum({icmp, 12});
  icmp[2] = std::byte(sum >> 8);
  icmp[3] = std::byte(sum & 0xff);
  ip::header h;
  h.total_length = ip::header_size + 12;
  h.protocol = ip::proto::icmp;
  h.source = peer_ip;
  h.destination = our_ip;
  ip::write({f + ethernet::header_size, ip::header_size}, h);
  ethernet::write({f, ethernet::header_size}, {us, peer, ethernet::type_ipv4});
  return ethernet::header_size + h.total_length;
}

// A TCP segment (its contents do not matter: this stack has no TCP).
std::size_t tcp_segment(std::byte* f) {
  std::memset(f + ethernet::header_size + ip::header_size, 0, 20);
  ip::header h;
  h.total_length = ip::header_size + 20;
  h.protocol = ip::proto::tcp;
  h.source = peer_ip;
  h.destination = our_ip;
  ip::write({f + ethernet::header_size, ip::header_size}, h);
  ethernet::write({f, ethernet::header_size}, {us, peer, ethernet::type_ipv4});
  return ethernet::header_size + h.total_length;
}

// The first fragment of a UDP datagram (no reassembly here: dropped and counted).
std::size_t fragment(std::byte* f) {
  std::memset(f + ethernet::header_size + ip::header_size, 0, 16);
  ip::header h;
  h.total_length = ip::header_size + 16;
  h.id = 7;
  h.more_fragments = true;
  h.protocol = ip::proto::udp;
  h.source = peer_ip;
  h.destination = our_ip;
  ip::write({f + ethernet::header_size, ip::header_size}, h);
  ethernet::write({f, ethernet::header_size}, {us, peer, ethernet::type_ipv4});
  return ethernet::header_size + h.total_length;
}
} // namespace

int main() {
  // The secret keys ISNs, ephemeral ports and table hashing; a composition draws it from
  // the platform entropy source (there is no default).
  net::stack_config cfg{.secret = random::key{0x0123456789abcdef, 0xfedcba9876543210}};
  cfg.mac = us;
  cfg.ip = {our_ip, 24, {}};
  // No TCP here: a stack without connection or listener slots needs no TCP memory, and
  // its tables hold only what the example uses. Nor reassembly or multicast groups: the
  // limits leave the three protocols' code out of the program (netstack_udp_only gate).
  using stack_type = net::sized_stack<net::stack_limits{.connections = 0,
                                                        .listeners = 0,
                                                        .udp_sockets = 2,
                                                        .arp_pending = 4,
                                                        .reassembly = 0,
                                                        .path_mtus = 2,
                                                        .groups = 0}>;
  static_assert(stack_type::tcp_memory_needed() == 0);
  static fixed_buffer_pool<2048, 8> tx, rx;
  still_clock clock;
  stack_type st(cfg, time::clock_ref(clock), tx, {});
  st.attach(&transmit, nullptr, {});

  std::byte frame[128];
  for (auto build : {&arp_request, &ping, &tcp_segment, &fragment}) {
    vtr::lease l = rx.try_acquire();
    const std::size_t n = build(frame);
    std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), frame, n);
    st.input(std::move(l));
    st.poll();
  }

  bool arp_reply = false, echo_reply = false, unreachable = false;
  for (auto& f : sent) {
    auto h = ethernet::parse(f);
    if (h && h->type == ethernet::type_arp)
      arp_reply |= ethernet::parse_arp(std::span(f).subspan(ethernet::header_size))->op ==
                   ethernet::arp_op::reply;
    if (h && h->type == ethernet::type_ipv4) {
      auto p = ip::parse(std::span(f).subspan(ethernet::header_size), true);
      const bool icmp = p && p->h.protocol == ip::proto::icmp && p->payload.size() >= 2;
      echo_reply |= icmp && p->payload[0] == std::byte{ip::icmp::echo_reply};
      unreachable |= icmp && p->payload[0] == std::byte{ip::icmp::dest_unreachable} &&
                     p->payload[1] == std::byte{ip::icmp::protocol_unreachable};
    }
  }
  const auto& s = st.stats();
  std::printf("%zu frames sent: ARP reply %s, echo reply %s, TCP protocol unreachable %s; %llu "
              "frames received, %llu fragment dropped\n",
              sent.size(), arp_reply ? "yes" : "no", echo_reply ? "yes" : "no",
              unreachable ? "yes" : "no", static_cast<unsigned long long>(s.rx_frames),
              static_cast<unsigned long long>(s.fragments_dropped));
  return arp_reply && echo_reply && unreachable && s.fragments_dropped == 1 ? 0 : 1;
}
