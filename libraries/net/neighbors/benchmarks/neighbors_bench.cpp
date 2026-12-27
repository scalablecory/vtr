// neighbors: what one look at a name costs, which each waiter takes whenever something changes and
// a program's page may take for each visitor; and what a list of printers costs for each message.
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <vtr/allocators/pool.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/neighbors/service_browser.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;

namespace {
// A computer on two links that has its name: `n` looks at it.
task<void> look(net::testing::made_up_network& net, std::uint64_t n) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source stop;
  net.loop().spawn(name.run(stop.token()));
  const auto named = co_await name.wait_for_name();
  VTR_ASSERT(named.has_value());
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::clobber();
    bench::do_not_optimize(name.now());
  }
  stop.request_cancel();
}
} // namespace

BENCHMARK("machine_name: now(), on two links", n) {
  net::testing::made_up_network net;
  net.join(net::testing::made_up_link::wireless);
  net::run(net, [&](auto& on) { return look(on, n); });
}

namespace {
// A printer's announcement, as heard by a list of printers.
struct announced {
  std::byte bytes[512];
  std::size_t size = 0;

  // `label` with `address` at the end of 10.0.0; `ttl` 0 is a goodbye.
  void says(const char* label, std::uint8_t address, std::uint32_t ttl, bool complete = true) {
    dns::name type, name, host;
    type.assign("_ipp._tcp.local");
    name.assign((std::string(label) + "._ipp._tcp.local").c_str());
    host.assign((std::string(label) + ".local").c_str());
    std::array<std::byte, 64> place{};
    place[4] = std::byte{2}; // port 631
    place[5] = std::byte{0x77};
    std::memcpy(place.data() + 6, host.bytes, host.size);
    const std::array at{std::byte{10}, std::byte{0}, std::byte{0}, std::byte{address}};
    const std::array text{std::byte{3}, std::byte{'a'}, std::byte{'='}, std::byte{'1'}};
    dns::writer w(bytes);
    w.write_header({0, 0x8400, 0, static_cast<std::uint16_t>(complete ? 4 : 1), 0, 0});
    w.write_record(type, dns::type_ptr, dns::class_in, ttl,
                   std::as_bytes(std::span(name.bytes, name.size)));
    if (complete) {
      w.write_record(name, dns::type_srv, 0x8000 | dns::class_in, ttl,
                     std::span(place).first(6 + host.size));
      w.write_record(name, dns::type_txt, 0x8000 | dns::class_in, ttl, text);
      w.write_record(host, dns::type_a, 0x8000 | dns::class_in, ttl, at);
    }
    size = w.size();
  }
};
struct listening {
  time::instant now = time::instant{} + time::seconds(1000);
  net::detail::service_book<alloc::default_pool> book;
  std::size_t at;

  explicit listening(std::uint32_t most)
      : book("_ipp._tcp", most, {1, 2}, {}),
        at(book.open(
            {.number = 1, .ipv4 = io::ipv4_address::from_octets(10, 0, 0, 1), .ipv4_prefix = 24},
            now)) {}
  void hears(const announced& what, std::uint8_t from) {
    book.heard(at, std::span(what.bytes, what.size),
               io::ipv6_address::mapped(io::ipv4_address::from_octets(10, 0, 0, from)), now);
    while (!book.work(now, 64)) {
    }
    bench::do_not_optimize(book.take_news(true));
  }
};
} // namespace

BENCHMARK("service_book: one of 32 printers says again what it is", n) {
  static announced all[32];
  listening to(mdns::no_limit);
  for (std::uint8_t i = 0; i < 32; ++i) {
    const char label[] = {'P', static_cast<char>('A' + i % 26), static_cast<char>('0' + i / 26), 0};
    all[i].says(label, static_cast<std::uint8_t>(10 + i), 4500);
    to.hears(all[i], static_cast<std::uint8_t>(10 + i));
  }
  for (std::uint64_t i = 0; i < n; ++i)
    to.hears(all[i % 32], static_cast<std::uint8_t>(10 + i % 32));
}

BENCHMARK("service_book: a printer comes, is told, and says goodbye", n) {
  static announced comes, goes;
  comes.says("Laser", 9, 4500);
  goes.says("Laser", 9, 0);
  listening to(mdns::no_limit);
  std::byte question[1440];
  for (std::uint64_t i = 0; i < n; ++i) {
    to.hears(comes, 9);
    while (to.book.write_question(to.at, question, to.now).size != 0) {
    }
    to.hears(goes, 9);
    to.now = to.now + time::seconds(2); // a goodbye counts after one
    while (!to.book.work(to.now, 64)) {
    }
    bench::do_not_optimize(to.book.take_news(true));
  }
}

VTR_BENCH_MAIN
