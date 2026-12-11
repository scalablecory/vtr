// DNS codec costs on mDNS-sized messages: writing a query, reading a query (what the
// responder does for every packet on 224.0.0.251:5353), and writing and reading an answer.
#include <vtr/bench/bench.hpp>
#include <vtr/dns/message.hpp>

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

VTR_BENCH_MAIN
