// The names contract (vtr/neighbors/testing/names_contract.hpp) on a computer without an operating
// system: machine_name on net::machine, on the office's cable.
#include <vtr/neighbors/testing/names_contract.hpp>
#include <vtr/net_config/name_on_machine.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/pools/buffer_pool.hpp>

#include "machine_lab.hpp"

namespace {

// Another machine on the cable, that keeps what it hears about names, and says what a test wants.
class listener {
public:
  explicit listener(net::testing::office& in)
      : in_(&in), loop_(&in.loop), at_(&in.add_machine(60)), socket_(at_->udp_bind(mdns::port)) {
    CHECK(at_->join_group(mdns::group));
    socket_.set_ttl(255); // RFC 6762 11
    loop_->spawn(listen());
  }
  ~listener() {
    stop_.request_cancel();
    in_->run_for(1_s); // its task ends before what it uses goes
  }
  listener(const listener&) = delete;
  listener& operator=(const listener&) = delete;

  struct heard {
    time::instant at;
    dns::name name;
    io::ipv4_address address;
    std::uint32_t ttl;
  };
  std::vector<heard> records, probes;

  static dns::name read(const char* text) {
    dns::name name;
    REQUIRE(name.assign(text));
    return name;
  }
  void ask(const char* name) {
    send({.qdcount = 1},
         [&](dns::writer& out) { out.write_question(read(name), dns::type_a, dns::class_in); });
  }
  void say(const char* name, io::ipv4_address there, std::uint32_t seconds) {
    send({.flags = dns::flag_qr | dns::flag_aa, .ancount = 1}, [&](dns::writer& out) {
      std::array<std::byte, 4> address;
      store_be32(address.data(), there.value);
      out.write_record(read(name), dns::type_a, dns::class_in | 0x8000u, seconds, address);
    });
  }

private:
  void send(const dns::header& head, auto write) {
    vtr::lease message = pool_.try_acquire();
    dns::writer out(message.spare());
    out.write_header(head);
    write(out);
    message.commit(static_cast<std::uint32_t>(out.size()));
    (void)socket_.send_to(std::move(message), {mdns::group, mdns::port}).await_resume();
  }
  task<void> listen() {
    while (true) {
      const auto got = co_await socket_.receive_from(pool_.try_acquire(), stop_.token());
      if (!got.status)
        co_return;
      hear(got.buffer.bytes());
    }
  }
  void hear(std::span<const std::byte> bytes) {
    dns::reader message(bytes);
    const auto head = message.read_header();
    REQUIRE(head);
    const time::instant now = loop_->now();
    for (unsigned i = 0; i < head->qdcount; ++i) {
      dns::reader::question asked;
      REQUIRE(message.read_question(asked));
      if (!head->is_response() && head->nscount != 0)
        probes.push_back({now, asked.qname, {}, 0});
    }
    if (!head->is_response())
      return;
    for (int i = 0; i < head->ancount + head->nscount + head->arcount; ++i) {
      dns::reader::record each;
      REQUIRE(message.read_record(each));
      if (each.type == dns::type_a)
        records.push_back({now, each.rname, {load_be32(each.rdata.data())}, each.ttl});
    }
  }

  net::testing::office* in_;
  exec::executor* loop_;
  net::stack* at_;
  net::udp_socket socket_;
  fixed_buffer_pool<2048, 8> pool_;
  io::cancel_source stop_;
};

struct on_bare_metal : office_machine {
  static constexpr bool shares_port = false;

  auto& network() noexcept { return net; }
  bool run(task<void> work) {
    net::run(net, [&](auto& on) { return after_address(on, std::move(work)); });
    return true;
  }
  static task<void> after_address(auto& on, task<void> work) {
    while (!on.own_address())
      (void)co_await on.loop().sleep_for(100_ms);
    co_await std::move(work);
  }

  net::testing::neighbor& other = office.add_neighbor("printer");
  listener ear{office};

  [[nodiscard]] io::ipv4_address own_address() { return net.tcp_ip().interface().address; }
  [[nodiscard]] io::ipv4_address printer() const { return other.address(); }
  // Asks once a second, as a browser does.
  task<io::ipv4_address> others_find(const char* name) {
    const dns::name wanted = listener::read(name);
    for (int second = 0; second < 3; ++second) {
      const std::size_t before = ear.records.size();
      ear.ask(name);
      (void)co_await net.loop().sleep_for(1_s);
      for (std::size_t i = before; i < ear.records.size(); ++i)
        if (equal(ear.records[i].name, wanted) && ear.records[i].ttl != 0)
          co_return ear.records[i].address;
    }
    co_return io::ipv4_address{};
  }
  task<void> others_say(const char* name, io::ipv4_address there, std::uint32_t seconds) {
    ear.say(name, there, seconds);
    co_return;
  }
  [[nodiscard]] unsigned times_told(const char* name, io::ipv4_address there,
                                    time::instant from) const {
    const dns::name wanted = listener::read(name);
    return static_cast<unsigned>(std::ranges::count_if(ear.records, [&](const auto& each) {
      return each.at >= from && each.ttl != 0 && each.address == there && equal(each.name, wanted);
    }));
  }
  [[nodiscard]] unsigned probes_heard(const char* name, time::instant from) const {
    const dns::name wanted = listener::read(name);
    return static_cast<unsigned>(std::ranges::count_if(
        ear.probes, [&](const auto& each) { return each.at >= from && equal(each.name, wanted); }));
  }
  void cable(bool in) { in ? net.card().plug_in() : net.card().unplug(); }
};

} // namespace

TEST_CASE("machine: machine_name on it keeps the names contract") {
  for (const char* const name : net::testing::name_case_names) {
    on_bare_metal fixture;
    const auto report = net::testing::run_name_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}
