// dns: the resolver's codec. Builds the query a stub resolver sends for an A record, then
// parses a server's answer that reaches the address through a CNAME. The resolver itself
// (dns::resolver) runs over any source of datagram sockets and a timer service; the tests
// run it on the native stack.
#include <cstdio>
#include <vtr/dns/resolver.hpp>

using namespace vtr;

int main() {
  dns::name q;
  if (!q.assign("www.example"))
    return 1;
  std::byte query[512];
  const std::size_t n = dns::build_query(query, 0x1234, q, dns::type_a);

  // The answer: the query with QR set, a CNAME to web.example, and web.example's address.
  std::byte answer[512];
  dns::writer w(answer);
  w.write_header({0x1234, dns::flag_qr | dns::flag_rd, 1, 2, 0, 0});
  w.write_question(q, dns::type_a, dns::class_in);
  dns::name target;
  if (!target.assign("web.example"))
    return 1;
  w.write_record(q, dns::type_cname, dns::class_in, 300,
                 std::as_bytes(std::span(target.bytes, target.size)));
  const std::byte addr[4]{std::byte{192}, std::byte{0}, std::byte{2}, std::byte{10}};
  w.write_record(target, dns::type_a, dns::class_in, 60, addr);
  auto r = dns::parse_response(std::span(answer, w.size()), 0x1234, q, dns::type_a);
  if (!r || r->count != 1)
    return 1;
  char text[16];
  text[io::format(io::ipv4_address{load_be32(r->addresses[0].data())}, text)] = 0;
  std::printf("%zu-byte query; www.example is %s for %u s\n", n, text, r->ttl);
  return 0;
}
