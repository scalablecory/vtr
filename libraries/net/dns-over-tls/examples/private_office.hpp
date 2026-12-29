// A computer in a made-up office (vtr/net_config/testing/office.hpp), 10.0.0.20, that has what a
// program with private names needs: a name server over TLS, dns.example, a time server, and a web
// page of clinic.example over https. The office begins at midnight of 24 December 2026.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/testing/test_authority.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/x509/certificate.hpp>

class private_office {
public:
  explicit private_office(vtr::net::testing::office& at)
      : loop_(&at.loop), machine_(&at.add_machine(20)) {
    machine_->configure({vtr::net::testing::addr(20), 24, {}});
    names.hosts[0] = {.name = "clinic.example",
                      .address = vtr::io::ipv4_address::from_octets(10, 0, 0, 20)};
  }
  // Answers until `stop`.
  vtr::task<void> run(vtr::io::cancel_token stop) {
    co_await vtr::when_all(tell_time(stop), serve(853, "dns.example", stop),
                           serve(443, "clinic.example", stop));
  }

  // What the private name server knows, and how many questions it had.
  vtr::dns::testing::server_script names{.hosts = {}};
  std::string page;         // of https://clinic.example, whatever the path
  unsigned connections = 0; // to the private name server

  // Whom a program has to believe.
  [[nodiscard]] std::span<const vtr::x509::certificate> roots() const noexcept { return roots_; }

  // --- what the servers read of a clock -----------------------------------------------------
  static constexpr std::int64_t begin = vtr::timebase::days_from_civil(2026, 12, 24) * 86400;
  [[nodiscard]] vtr::ntp::instant tai_now() const {
    return *leaps_.to_tai({begin, 0, false}) + vtr::ntp::duration::nanoseconds(loop_->now().ns);
  }
  [[nodiscard]] vtr::ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = vtr::ntp::code("GPS\0")};
  }
  vtr::random::seeded_source& entropy() noexcept { return chance_; }

private:
  using peer_type = vtr::tls::testing::secure_peer<vtr::net::tcp_stream>;

  vtr::task<void> tell_time(vtr::io::cancel_token stop) {
    auto socket = machine_->udp_bind(vtr::ntp::port);
    vtr::paged_buffer_pool<> buffers{2048};
    const vtr::ntp::server_config config{.seed = vtr::random::key{20, 7}}; // a test may take any
    vtr::ntp::server_stats stats;
    vtr::ntp::server server(socket, *loop_, *this, leaps_, buffers, config, stats);
    co_await server.run(stop);
  }
  vtr::task<void> serve(std::uint16_t port, std::string_view name, vtr::io::cancel_token stop) {
    auto door = machine_->tcp_listen(port);
    while (true) {
      auto next = co_await door.accept(stop);
      if (!next)
        break;
      connections += port == 853;
      loop_->spawn(visit(std::move(*next), port == 853, name, stop));
    }
  }
  vtr::task<void> visit(vtr::net::tcp_stream below, bool for_names, std::string_view name,
                        vtr::io::cancel_token stop) {
    const auto own = authority_.issue(name, begin - 30 * 86400, begin + 60 * 86400);
    const std::span<const std::byte> chain[] = {own};
    peer_type peer(*this, std::move(below), {.chain = chain, .key = authority_.server_key()});
    try {
      std::string heard;
      bool more = co_await peer.greet(stop);
      while (more) {
        const std::string piece = co_await peer.hear(stop);
        more = !piece.empty();
        heard += piece;
        const std::string answer = for_names ? answers(heard) : web_page(heard);
        if (!answer.empty())
          co_await peer.say(answer);
      }
    } catch (const vtr::failure&) { // the program hung up, or its cable is out
    }
    co_await peer.quiet();
  }
  // The answers to the whole questions in `heard`, which it takes out.
  std::string answers(std::string& heard) {
    std::string out;
    while (true) {
      const auto bytes = std::as_bytes(std::span(heard));
      const std::size_t whole = bytes.size() < 2 ? 2 : 2u + vtr::load_be16(bytes.data());
      if (bytes.size() < whole || whole == 2)
        return out;
      vtr::dns::reader read(bytes.subspan(2, whole - 2));
      const auto header = read.read_header();
      vtr::dns::reader::question of;
      std::array<std::byte, 600> room;
      if (header && read.read_question(of)) {
        ++names.queries;
        const std::size_t size =
            vtr::dns::testing::build_reply(names, header->id, of, std::span(room).subspan(2));
        vtr::store_be16(room.data(), static_cast<std::uint16_t>(size));
        out.append(reinterpret_cast<const char*>(room.data()), 2 + size);
      }
      heard.erase(0, whole);
    }
  }
  std::string web_page(std::string& heard) const {
    if (!heard.contains("\r\n\r\n"))
      return {};
    heard.clear();
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n" + page;
  }

  vtr::ntp::leap_table leaps_ = vtr::ntp::leap_table::builtin();
  vtr::exec::executor* loop_;
  vtr::net::stack* machine_;
  vtr::random::seeded_source chance_{20};
  vtr::net::testing::test_authority authority_{1, "the office"};
  vtr::x509::certificate roots_[1] = {*vtr::x509::parse_trust_anchor(authority_.root())};
};
