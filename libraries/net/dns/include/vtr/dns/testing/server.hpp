// A scripted recursive DNS server for tests and simulated twins, over any
// io::datagram_socket bound to port 53: an A or AAAA query for a name in its table gets the
// name's addresses of that family (one record per table entry with the name and such an
// address, in table order, or rotated and capped as a round-robin pool's:
// server_script::rotate), or an answer with no records (no data) when it has none of them,
// any other name NXDOMAIN; or, by its mode, no reply
// at all, a truncated reply (TC, no records) or SERVFAIL. It answers from the socket it was asked
// on, so a resolver that checks the source (RFC 5452 9.1) takes the answer only when the socket is
// bound where the resolver sends. The resolver's own tests have a fuller server (forgeries, CNAMEs,
// TCP): `libraries/net/dns/tests/dns_test.cpp`.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::dns::testing {

// One name the server knows, with its addresses and TTL (seconds): an A record of
// `address`, unless only `address6` is set; an AAAA record of `address6` when it is set.
struct host_record {
  const char* name = nullptr; // a host name, as dns::name::assign takes it; nullptr: unused
  io::ipv4_address address{};
  std::uint32_t ttl = 300;
  io::ipv6_address address6{}; // unspecified: no AAAA record

  // Whether the entry answers a query of `type` (type_a or type_aaaa).
  [[nodiscard]] bool has(std::uint16_t type) const noexcept {
    if (type == type_aaaa)
      return address6 != io::ipv6_address{};
    return type == type_a && (address != io::ipv4_address{} || address6 == io::ipv6_address{});
  }
};

// What the server answers, and what it saw. A test may change it between queries.
struct server_script {
  static constexpr std::size_t max_hosts = 8;
  // How the server replies to every query.
  enum class reply : std::uint8_t {
    answer,         // from the table, NXDOMAIN for a name not in it
    silent,         // nothing: the resolver times out
    truncated,      // TC set and no records: over UDP alone, a server failure
    server_failure, // SERVFAIL
    refused,        // REFUSED, as dnsmasq says while it knows no server to ask itself
  };
  std::array<host_record, max_hosts> hosts{};
  reply mode = reply::answer;
  const char* broken = nullptr; // a name for which it says SERVFAIL, whatever its mode
  // Unless unspecified: the IPv4 address of each name that is not in the table, as a server
  // says it that sends every program to a page of its own.
  io::ipv4_address any_other{};
  // A round-robin pool (pool.ntp.org's servers answer so): at most `answer_max` records an
  // answer, and with `rotate` each answer for a name starts one entry later than the last.
  unsigned answer_max = max_hosts;
  bool rotate = false;
  // How long a resolver may remember that there is no such name, or no address of the family,
  // in seconds: such an answer then has an SOA (RFC 2308 5). 0: it has none, and a resolver
  // asks again each time.
  std::uint32_t negative_ttl = 0;
  unsigned turn = 0;    // answers with records sent so far: where a rotated answer starts
  unsigned queries = 0; // queries read (well-formed ones)
  unsigned replies = 0; // replies sent

  // Whether entry `index` is for `asked`.
  [[nodiscard]] bool names(std::size_t index, const name& asked) const noexcept {
    name n;
    return hosts[index].name != nullptr && n.assign(hosts[index].name) && equal(n, asked);
  }
  // How many entries are for `asked`.
  [[nodiscard]] unsigned count(const name& asked) const noexcept {
    unsigned n = 0;
    for (std::size_t i = 0; i < max_hosts; ++i)
      n += names(i, asked) ? 1 : 0;
    return n;
  }
  // How many entries for `asked` answer a query of `type`.
  [[nodiscard]] unsigned count(const name& asked, std::uint16_t type) const noexcept {
    unsigned n = 0;
    for (std::size_t i = 0; i < max_hosts; ++i)
      n += names(i, asked) && hosts[i].has(type) ? 1 : 0;
    return n;
  }
  // How it replies to a query for `asked`.
  [[nodiscard]] reply reply_for(const name& asked) const noexcept {
    name n;
    const bool is_broken = broken != nullptr && n.assign(broken) && equal(n, asked);
    return is_broken ? reply::server_failure : mode;
  }
};

// Builds the reply to query `id` asking `question`, by `sc`, into `out`: its size, 0 when
// it does not fit.
inline std::size_t build_reply(const server_script& sc, std::uint16_t id,
                               const reader::question& question,
                               std::span<std::byte> out) noexcept {
  const name& asked = question.qname;
  const unsigned named = sc.count(asked); // any type: NXDOMAIN without one
  const unsigned known = sc.count(asked, question.type);
  const auto how = sc.reply_for(asked);
  const bool hit = known > 0 && how == server_script::reply::answer;
  const bool other = named == 0 && sc.any_other != io::ipv4_address{};
  const bool other_hit = other && question.type == type_a && how == server_script::reply::answer;
  std::uint16_t flags = flag_qr | flag_rd | flag_ra;
  if (how == server_script::reply::truncated)
    flags |= flag_tc;
  else if (how == server_script::reply::server_failure)
    flags |= static_cast<std::uint16_t>(rcode::server_failure);
  else if (how == server_script::reply::refused)
    flags |= static_cast<std::uint16_t>(rcode::refused);
  else if (named == 0 && !other)
    flags |= static_cast<std::uint16_t>(rcode::name_error);
  const unsigned records = known < sc.answer_max ? known : sc.answer_max;
  const bool soa =
      known == 0 && !other_hit && how == server_script::reply::answer && sc.negative_ttl != 0;
  writer w(out);
  w.write_header({id, flags, 1,
                  static_cast<std::uint16_t>(hit         ? records
                                             : other_hit ? 1
                                                         : 0),
                  static_cast<std::uint16_t>(soa ? 1 : 0), 0});
  w.write_question(asked, question.type, class_in);
  // The matches in table order, from the `first`-th, wrapping.
  const unsigned first = sc.rotate && known > 0 ? sc.turn % known : 0;
  if (other_hit) {
    std::byte a[4];
    store_be32(a, sc.any_other.value);
    w.write_record(asked, type_a, class_in, host_record{}.ttl, a);
  }
  for (unsigned k = 0; hit && k < records; ++k) {
    unsigned want = (first + k) % known;
    for (std::size_t i = 0; i < server_script::max_hosts; ++i) {
      if (!sc.names(i, asked) || !sc.hosts[i].has(question.type) || want-- != 0)
        continue;
      if (question.type == type_aaaa) {
        w.write_record(asked, type_aaaa, class_in, sc.hosts[i].ttl,
                       std::as_bytes(std::span(sc.hosts[i].address6.bytes)));
      } else {
        std::byte a[4];
        store_be32(a, sc.hosts[i].address.value);
        w.write_record(asked, type_a, class_in, sc.hosts[i].ttl, a);
      }
      break;
    }
  }
  if (soa) {
    name root;
    (void)root.assign("");
    std::byte rdata[2 + 5 * 4]{}; // two root names and five numbers, of which MINIMUM is last
    store_be32(rdata + 2 + 4 * 4, sc.negative_ttl);
    w.write_record(root, type_soa, class_in, sc.negative_ttl, rdata);
  }
  return w.ok() ? w.size() : 0;
}

// Serves `sc` on `sock` until `stop`, with buffers from `pool` (two at a time). Throws
// what the socket throws.
template <io::datagram_socket Socket>
vtr::task<void> serve(Socket& sock, buffer_pool& pool, server_script& sc, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!c.status) {
      if (c.status.error() == io::error::canceled)
        break;
      continue; // an ICMP report for an earlier reply: the next query
    }
    reader r(c.buffer.bytes());
    const auto h = r.read_header();
    reader::question q;
    if (!h || h->is_response() || !r.read_question(q))
      continue;
    ++sc.queries;
    if (sc.mode == server_script::reply::silent)
      continue;
    vtr::lease out = pool.try_acquire();
    if (out.empty())
      continue;
    const std::size_t n = build_reply(sc, h->id, q, out.spare());
    if (n == 0)
      continue;
    out.commit(static_cast<std::uint32_t>(n));
    if (sc.reply_for(q.qname) == server_script::reply::answer && sc.count(q.qname, q.type) > 0)
      ++sc.turn;
    const auto to = c.status->source;
    c.buffer = {};
    auto sent = co_await sock.send_to(std::move(out), to, stop);
    if (sent.status)
      ++sc.replies;
  }
}

} // namespace vtr::dns::testing
