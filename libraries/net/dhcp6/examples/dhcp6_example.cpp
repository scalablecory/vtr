// dhcp6: the message codec the client uses. Builds a Solicit as the client sends it, then
// parses an Advertise a server might answer with. The client state machine itself
// (dhcp6::client) runs over any io::datagram_socket with IPv6 endpoints and a timer
// service; the tests run it on the native stack.
#include <cstdio>
#include <vtr/dhcp6/dhcp6.hpp>

using namespace vtr;

int main() {
  const auto me = dhcp6::duid::from_mac(io::mac_address{{0x02, 0x76, 0x74, 0x72, 0, 1}});
  dhcp6::request_fields f;
  f.type = dhcp6::message_type::solicit;
  f.xid = 0x12abcd; // from the entropy-keyed generator in a real client
  f.client = &me;
  f.ia = true;
  f.iaid = 1;
  std::byte buf[dhcp6::max_request_size];
  const std::size_t n = dhcp6::build(buf, f);

  // An Advertise: the server's answer, with an address in the client's IA_NA.
  // clang-format off
  const std::uint8_t adv[] = {
      2, 0x12, 0xab, 0xcd,                                    // Advertise, xid
      0, 1, 0, 10, 0, 3, 0, 1, 0x02, 0x76, 0x74, 0x72, 0, 1,  // client id (ours)
      0, 2, 0, 4, 0, 4, 0xaa, 0xbb,                           // server id
      0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,        // IA_NA 1, T1 and T2 0
      0, 5, 0, 24,                                            // its address:
      0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x50,
      0, 0, 0x0e, 0x10, 0, 0, 0x1c, 0x20,                     // preferred 3600, valid 7200
  };
  // clang-format on
  auto m = dhcp6::parse(std::as_bytes(std::span(adv)), 1);
  if (!m || !m->has_address || m->xid != f.xid || !(m->client_id == me))
    return 1;
  char a[48];
  a[io::format(m->address, a)] = 0;
  std::printf("%zu-byte Solicit; Advertise offers %s for %u s\n", n, a, m->valid);
  return 0;
}
