#include <vtr/bench/bench.hpp>
#include <vtr/dns/resolver.hpp>

using namespace vtr;

BENCHMARK("dns: build query", n) {
  dns::name q;
  (void)q.assign("www.example.com");
  std::byte buf[512];
  for (std::uint64_t i = 0; i < n; ++i) {
    auto len = dns::build_query(buf, static_cast<std::uint16_t>(i), q, dns::type_a);
    bench::do_not_optimize(len);
    bench::do_not_optimize(buf);
  }
}

BENCHMARK("dns: parse response (CNAME and two addresses)", n) {
  dns::name q, target;
  (void)q.assign("www.example.com");
  (void)target.assign("web.example.com");
  std::byte msg[512];
  dns::writer w(msg);
  w.write_header({7, dns::flag_qr | dns::flag_rd, 1, 3, 0, 0});
  w.write_question(q, dns::type_a, dns::class_in);
  w.write_record(q, dns::type_cname, dns::class_in, 300,
                 std::as_bytes(std::span(target.bytes, target.size)));
  const std::byte a1[4]{std::byte{192}, std::byte{0}, std::byte{2}, std::byte{10}};
  const std::byte a2[4]{std::byte{192}, std::byte{0}, std::byte{2}, std::byte{11}};
  w.write_record(target, dns::type_a, dns::class_in, 60, a1);
  w.write_record(target, dns::type_a, dns::class_in, 60, a2);
  const std::size_t len = w.size();
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(msg);
    auto r = dns::parse_response(std::span(msg, len), 7, q, dns::type_a);
    bench::do_not_optimize(r);
  }
}

VTR_BENCH_MAIN
