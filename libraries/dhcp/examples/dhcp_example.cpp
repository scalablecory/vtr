// dhcp: the message codec the client uses. Builds a DISCOVER as the client sends it, and
// parses it the way a server (or the client, for an OFFER) does. The client state machine
// itself (dhcp::client) runs over any io::datagram_socket and timer service; see
// examples/web-app for it on the native stack.
#include <cstdio>
#include <vtr/dhcp/dhcp.hpp>

using namespace vtr;

int main() {
  dhcp::request_fields f;
  f.type = dhcp::message_type::discover;
  f.xid = 0x1234abcd; // from the entropy-keyed generator in a real client
  f.mac = io::mac_address{{0x02, 0x76, 0x74, 0x72, 0, 1}};
  f.hostname = "vtr";
  f.requested = io::ipv4_address::from_octets(192, 168, 1, 50); // the address it had before
  std::byte buf[576];
  const std::size_t n = dhcp::build(buf, f);

  auto m = dhcp::parse(std::span(buf, n));
  if (!m || !m->type || *m->type != dhcp::message_type::discover)
    return 1;
  char req[16];
  req[io::format(*m->requested, req)] = 0;
  std::printf("%zu-byte DISCOVER, xid %08x, requests %s, broadcast reply %s\n", n, m->xid, req,
              m->flags & 0x8000 ? "yes" : "no");
  return m->xid == f.xid ? 0 : 1;
}
