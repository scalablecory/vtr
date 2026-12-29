// Fuzzes the DNS message reader (header, compressed names, questions, records) on arbitrary
// input, and checks that names it decodes re-encode and decode to the same name; and the
// resolver's response parser (CNAME chains, SOA minimums), with the question taken from
// the input so that it matches.
#include <cstdint>
#include <cstring>
#include <vtr/dns/edns.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static std::byte buf[9000];
  if (size > sizeof buf)
    return 0;
  std::memcpy(buf, data, size);
  {
    vtr::dns::reader qr(std::span<const std::byte>(buf, size));
    auto qh = qr.read_header();
    vtr::dns::reader::question q;
    if (qh && qr.read_question(q)) {
      auto resp =
          vtr::dns::parse_response(std::span<const std::byte>(buf, size), qh->id, q.qname, q.type);
      if (resp && (resp->count > vtr::dns::max_addresses || (resp->count == 0 && resp->ttl != 0) ||
                   (resp->ttl & 0x80000000u)))
        __builtin_trap();
      // With the OPT record read too: never an answer where there was none, and none of an
      // error's addresses.
      const auto more = vtr::dns::parse_edns_response(std::span<const std::byte>(buf, size), qh->id,
                                                      q.qname, q.type);
      if (more && (!resp || (more->code != resp->code &&
                             (static_cast<unsigned>(more->code) < 16 || more->count != 0))))
        __builtin_trap();
    }
  }
  vtr::dns::reader r(std::span<const std::byte>(buf, size));
  auto h = r.read_header();
  if (!h)
    return 0;
  const unsigned records = unsigned{h->ancount} + h->nscount + h->arcount;
  for (unsigned i = 0; i < h->qdcount && r.ok(); ++i) {
    vtr::dns::reader::question q;
    if (!r.read_question(q))
      break;
    if (q.qname.size == 0 || q.qname.size > vtr::dns::max_name || r.offset() > size)
      __builtin_trap();
    // Round trip the decoded name through the writer.
    std::byte out[300];
    vtr::dns::writer w(out);
    w.write_header({});
    w.write_question(q.qname, q.type, q.qclass);
    if (!w.ok())
      __builtin_trap();
    vtr::dns::reader back(std::span<const std::byte>(out, w.size()));
    back.read_header();
    vtr::dns::reader::question q2;
    if (!back.read_question(q2) || !equal(q.qname, q2.qname) || q2.type != q.type)
      __builtin_trap();
  }
  for (unsigned i = 0; i < records && r.ok(); ++i) {
    vtr::dns::reader::record rr;
    if (!r.read_record(rr))
      break;
    if (rr.rdata.data() < buf || rr.rdata.data() + rr.rdata.size() > buf + size)
      __builtin_trap();
  }
  return 0;
}
