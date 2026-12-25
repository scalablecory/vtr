// DNS codec costs on mDNS-sized messages: writing a query, reading a query (what the
// responder does for every packet on 224.0.0.251:5353), and writing and reading an answer;
// and what a flood costs a browse_table for each message.
#include <vtr/bench/bench.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/mdns/browse.hpp>

using namespace vtr;

namespace {
std::size_t query(std::span<std::byte> out, const dns::name& n) {
  dns::writer w(out);
  w.write_header({0, 0, 1, 0, 0, 0});
  w.write_question(n, dns::type_a, dns::class_in);
  return w.size();
}
std::size_t answer(std::span<std::byte> out, const dns::name& n) {
  dns::writer w(out);
  w.write_header({0, 0x8400, 0, 1, 0, 0});
  const std::byte a[4]{std::byte{10}, std::byte{0}, std::byte{0}, std::byte{50}};
  w.write_record(n, dns::type_a, 0x8001, 120, a);
  return w.size();
}
} // namespace

BENCHMARK("dns: write an A query for vtr.local", n) {
  dns::name nm;
  nm.assign("vtr.local");
  std::byte buf[512];
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(query(buf, nm));
}

BENCHMARK("dns: read a query (header, question)", n) {
  dns::name nm;
  nm.assign("some-device-name.local");
  std::byte buf[512];
  const std::size_t len = query(buf, nm);
  for (std::uint64_t i = 0; i < n; ++i) {
    dns::reader r(std::span(buf, len));
    auto h = r.read_header();
    dns::reader::question q;
    bench::do_not_optimize(h && r.read_question(q));
    bench::do_not_optimize(q);
  }
}

BENCHMARK("dns: write and read an A answer", n) {
  dns::name nm;
  nm.assign("vtr.local");
  std::byte buf[512];
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t len = answer(buf, nm);
    dns::reader r(std::span(buf, len));
    auto h = r.read_header();
    dns::reader::record rr;
    bench::do_not_optimize(h && r.read_record(rr));
    bench::do_not_optimize(rr);
  }
}

// A browser's worst day: a full table, and a stranger who announces one invented service after
// another. Each message costs the walk through the known services, and one place changes hands.
BENCHMARK("browse_table: a stranger's invented service, 32 known", n) {
  mdns::browse_table<> table{{.seed = {1, 2}, .type = "_ipp._tcp"}, time::instant{}};
  dns::name type, name;
  type.assign("_ipp._tcp.local");
  std::byte buf[512];
  const auto announce = [&](std::uint64_t i, std::uint32_t from) {
    char text[] = "aaaaaaaa._ipp._tcp.local";
    for (std::size_t at = 0; at < 8; ++at, i /= 26)
      text[at] = static_cast<char>('a' + i % 26);
    name.assign(text);
    dns::writer w(buf);
    w.write_header({0, 0x8400, 0, 1, 0, 0});
    w.write_record(type, dns::type_ptr, dns::class_in, 4500,
                   std::as_bytes(std::span(name.bytes, name.size)));
    table.heard(std::span(buf, w.size()), io::ipv6_address::mapped(io::ipv4_address{from}),
                time::instant{});
  };
  for (std::uint32_t i = 0; i < 32; ++i)
    announce(i, i);
  for (std::uint64_t i = 0; i < n; ++i)
    announce(32 + i, 99);
  bench::do_not_optimize(table.known());
}

VTR_BENCH_MAIN
