// Messages of other hosts for the tests of mdns::browse_table and of what is made of it: what a
// printer says, and what is in a question that the table wrote. For tests alone: a name that is
// too long, or a message over 9000 bytes, is the test's mistake and is not looked for.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>

namespace vtr::mdns::testing {

inline dns::name named(const char* dotted) {
  dns::name n;
  n.assign(dotted);
  return n;
}
// One label of any bytes, then `type`.
inline dns::name instance(std::string_view label, const char* type = "_ipp._tcp.local") {
  const dns::name t = named(type);
  dns::name n;
  n.bytes[0] = static_cast<std::uint8_t>(label.size());
  std::memcpy(n.bytes + 1, label.data(), label.size());
  std::memcpy(n.bytes + 1 + label.size(), t.bytes, t.size);
  n.size = 1 + label.size() + t.size;
  return n;
}

inline constexpr std::uint16_t shared = dns::class_in, unique = 0x8000 | dns::class_in;

// Writes one message, record by record; `bytes()` finishes it.
class message {
public:
  explicit message(std::uint16_t flags = 0x8400) { h_.flags = flags; }
  message& question(const dns::name& about, std::uint16_t type, std::uint16_t cls = shared) {
    dns::writer w(room());
    w.write_question(about, type, cls);
    return take(w.size(), h_.qdcount);
  }
  message& record(const dns::name& about, std::uint16_t type, std::uint16_t cls, std::uint32_t ttl,
                  std::span<const std::byte> data) {
    dns::writer w(room());
    w.write_record(about, type, cls, ttl, data);
    return take(w.size(), proposes_ ? h_.nscount : h_.ancount);
  }
  // The records from here on are what a probe proposes (the authority section).
  message& proposes() {
    proposes_ = true;
    return *this;
  }
  message& ptr(const dns::name& instance_name, std::uint32_t ttl = 4500,
               const char* type = "_ipp._tcp.local") {
    return record(named(type), dns::type_ptr, shared, ttl,
                  std::as_bytes(std::span(instance_name.bytes, instance_name.size)));
  }
  message& srv(const dns::name& instance_name, const char* host, std::uint16_t port,
               std::uint32_t ttl = 120, std::uint16_t cls = unique) {
    const dns::name target = named(host);
    std::vector<std::byte> data(6 + target.size);
    store_be16(data.data() + 4, port);
    std::memcpy(data.data() + 6, target.bytes, target.size);
    return record(instance_name, dns::type_srv, cls, ttl, data);
  }
  message& a(const char* host, io::ipv4_address address, std::uint32_t ttl = 120,
             std::uint16_t cls = unique) {
    std::byte data[4];
    store_be32(data, address.value);
    return record(named(host), dns::type_a, cls, ttl, data);
  }
  message& aaaa(const char* host, const io::ipv6_address& address, std::uint32_t ttl = 120,
                std::uint16_t cls = unique) {
    return record(named(host), dns::type_aaaa, cls, ttl, std::as_bytes(std::span(address.bytes)));
  }
  // TXT data as it is on the wire: each string after its length.
  message& txt(const dns::name& instance_name, std::string_view data, std::uint32_t ttl = 4500,
               std::uint16_t cls = unique) {
    return record(instance_name, dns::type_txt, cls, ttl, std::as_bytes(std::span(data)));
  }
  // The owner of `about` has records of these types, below 256, and no others (NSEC, 6.1).
  message& has_only(const dns::name& about, std::initializer_list<std::uint16_t> types,
                    std::uint32_t ttl = 120) {
    std::vector<std::byte> data(about.size + 2 + 32);
    std::memcpy(data.data(), about.bytes, about.size);
    data[about.size + 1] = std::byte{32};
    for (const std::uint16_t type : types)
      data[about.size + 2 + type / 8] |= std::byte(0x80 >> type % 8);
    return record(about, dns::type_nsec, unique, ttl, data);
  }
  // Everything that a printer says about itself.
  message& printer(std::string_view label, const char* host, io::ipv4_address address,
                   std::uint16_t port = 631) {
    return ptr(instance(label)).srv(instance(label), host, port).a(host, address);
  }
  [[nodiscard]] std::span<const std::byte> bytes() {
    dns::writer(std::span(data_)).write_header(h_);
    return {data_.data(), size_};
  }

private:
  std::span<std::byte> room() { return std::span(data_).subspan(size_); }
  message& take(std::size_t n, std::uint16_t& count) {
    size_ += n;
    ++count;
    return *this;
  }
  dns::header h_{};
  std::vector<std::byte> data_ = std::vector<std::byte>(9000);
  std::size_t size_ = 12;
  bool proposes_ = false;
};

// A message that the table wrote.
struct asked {
  dns::header head{};
  std::vector<dns::reader::question> questions;
  // What the asker has already, so that nobody says it again.
  struct known_answer {
    dns::name rname;
    std::uint16_t rclass = 0;
    std::uint32_t ttl = 0;
    std::vector<std::byte> rdata;
  };
  std::vector<known_answer> known;
  [[nodiscard]] int count(const dns::name& about, std::uint16_t type) const {
    int c = 0;
    for (const auto& q : questions)
      c += equal(q.qname, about) && q.type == type ? 1 : 0;
    return c;
  }
};
// `out_ok`: the message reads to its end.
inline asked read(std::span<const std::byte> written, bool& out_ok) {
  asked out;
  dns::reader r(written);
  if (const auto h = r.read_header())
    out.head = *h;
  for (unsigned i = 0; i < out.head.qdcount; ++i) {
    dns::reader::question q;
    if (r.read_question(q))
      out.questions.push_back(q);
  }
  for (unsigned i = 0; i < out.head.ancount; ++i) {
    dns::reader::record rr;
    if (r.read_record(rr))
      out.known.push_back({rr.rname, rr.rclass, rr.ttl, {rr.rdata.begin(), rr.rdata.end()}});
  }
  out_ok = r.ok() && r.offset() == written.size();
  return out;
}

} // namespace vtr::mdns::testing
