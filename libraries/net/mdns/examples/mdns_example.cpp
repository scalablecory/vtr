// mdns: the DNS message codec the responder is built on. Writes the A query a resolver
// sends for vtr.local and the answer the responder gives (cache-flush bit set, RFC 6762
// 10.2), then reads both back. The responder itself (mdns::responder) runs over any
// io::datagram_socket and timer service; see examples/web-app.
#include <cstdio>
#include <vtr/dns/message.hpp>

using namespace vtr;

int main() {
  dns::name host;
  host.assign("vtr.local");
  std::byte q[512], a[512];

  dns::writer wq(q);
  wq.write_header({0, 0, 1, 0, 0, 0});
  wq.write_question(host, dns::type_a, dns::class_in);

  dns::writer wa(a);
  wa.write_header({0, 0x8400, 0, 1, 0, 0}); // response, authoritative
  const std::byte addr[4]{std::byte{192}, std::byte{168}, std::byte{1}, std::byte{50}};
  wa.write_record(host, dns::type_a, 0x8001, 120, addr);

  dns::reader rq(std::span(q, wq.size()));
  dns::reader::question question;
  if (!rq.read_header() || !rq.read_question(question))
    return 1;
  dns::reader ra(std::span(a, wa.size()));
  dns::reader::record rr;
  if (!ra.read_header() || !ra.read_record(rr) || rr.rdata.size() != 4)
    return 1;
  std::printf("query %zu bytes, type %u; answer %zu bytes: %u.%u.%u.%u ttl %u\n", wq.size(),
              question.type, wa.size(), static_cast<unsigned>(rr.rdata[0]),
              static_cast<unsigned>(rr.rdata[1]), static_cast<unsigned>(rr.rdata[2]),
              static_cast<unsigned>(rr.rdata[3]), rr.ttl);
  return 0;
}
