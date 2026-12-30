// HTTPS: whom the tool believes, what it says when it does not, and a run over TLS on virtual time.
#include "../options.hpp"
#include "../probe.hpp"
#include "../report.hpp"
#include "../secure.hpp"
#include "../worker.hpp"
#include "stub_http3.hpp"
#include "stub_server.hpp"

#if defined(__x86_64__)
#include <cpuid.h>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/test_authority.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::testing::behaviour;
using load::testing::served;
using network = net::testing::made_up_network;

namespace {

bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

std::string pem(std::span<const std::byte> der) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out = "-----BEGIN CERTIFICATE-----\n";
  for (std::size_t i = 0; i < der.size(); i += 3) {
    std::uint32_t three = 0;
    for (std::size_t k = 0; k < 3; ++k)
      three = three << 8 | (i + k < der.size() ? std::to_integer<std::uint32_t>(der[i + k]) : 0);
    for (std::size_t k = 0; k < 4; ++k)
      out += i + k <= der.size() ? digits[three >> (18 - 6 * k) & 63] : '=';
    if (i % 48 == 45)
      out += '\n';
  }
  return out + "\n-----END CERTIFICATE-----\n";
}

// "AB:CD:..." of a certificate.
std::string fingerprint(std::span<const std::byte> der) {
  constexpr std::string_view digits = "0123456789ABCDEF";
  std::string out;
  for (const std::byte one : crypto::sha256::hash(der)) {
    const auto value = std::to_integer<unsigned>(one);
    out += out.empty() ? "" : ":";
    out += digits[value >> 4];
    out += digits[value & 15];
  }
  return out;
}

// A server's certificate for `host`, from an authority that no system knows.
struct papers {
  explicit papers(std::string_view host, std::int64_t from = 1'735'689'600)
      : own(authority.issue(host, from, 4'000'000'000)) {}
  papers(const papers&) = delete;
  papers& operator=(const papers&) = delete;

  net::testing::test_authority authority{1, "a bench"};
  std::vector<std::byte> own;
  std::array<x509::bytes, 1> chain{own};
  std::array<std::string_view, 1> speaks{"http/1.1"};
  tls::testing::identity who{.chain = chain, .key = authority.server_key(), .alpn = speaks};
};

using looked = std::expected<load::found, std::string>;

task<looked> look_and_stop(network& net, const load::options& what, load::belief& whom,
                           const behaviour& how, served& seen, exec::open_scope& scope) {
  scope.start(load::testing::serve(net, 8443, how, seen, scope.token()));
  auto told = co_await load::look(net, what, whom);
  scope.cancel();
  co_return told;
}
task<looked> look_with_server(network& net, const load::options& what, load::belief& whom,
                              const behaviour& how, served& seen) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_and_stop(net, what, whom, how, seen, scope); });
}

// The look at https://localhost:8443/ with this --trust, whose file has this text.
struct a_look {
  looked told;
  served seen;
  load::belief whom;
};
a_look look(const papers& server, const std::string& trust = "", const std::string& file = "",
            bool http2 = false) {
  network net;
  std::vector<const char*> words{"https://localhost:8443/"};
  if (http2)
    words.push_back("--http2");
  if (!trust.empty())
    words.insert(words.end(), {"--trust", trust.c_str()});
  const auto what = load::read_options(words);
  REQUIRE(what);
  auto whom = file.empty() ? load::read_trust(trust) : load::read_belief(trust, file);
  REQUIRE(whom);
  behaviour how;
  how.who = &server.who;
  a_look out{.told = {}, .seen = {}, .whom = *std::move(whom)};
  out.told = net::run(
      net, [&](network& on) { return look_with_server(on, *what, out.whom, how, out.seen); });
  return out;
}

} // namespace

TEST_CASE("load: https is port 443, and --trust is for it alone") {
  const std::vector<const char*> words{"HTTPS://localhost/a"};
  const auto what = load::read_options(words);
  REQUIRE(what);
  CHECK(what->to.secure);
  CHECK_EQ(what->to.port, 443);
  CHECK_EQ(what->to.address(), "https://localhost/a");
  CHECK_EQ(what->to.request(), "GET /a HTTP/1.1\r\nHost: localhost\r\n\r\n");
  const std::vector<const char*> plain{"http://localhost/", "--trust", "a.pem"};
  const auto refused = load::read_options(plain);
  REQUIRE(!refused);
  CHECK(has(refused.error(), "--trust is for an https:// address"));
  const std::vector<const char*> alone{"https://localhost/", "--trust"};
  const auto cut = load::read_options(alone);
  REQUIRE(!cut);
  CHECK(has(cut.error(), "--trust needs a file or a fingerprint after it"));
}

TEST_CASE("load: a server is believed by its own certificate, its authority's or a fingerprint") {
  const papers server("localhost");
  for (const auto& [trust, file] : {std::pair{std::string("own.pem"), pem(server.own)},
                                    {std::string("root.pem"), pem(server.authority.root())},
                                    {fingerprint(server.own), std::string()}}) {
    const a_look at = look(server, trust, file);
    REQUIRE(at.told);
    CHECK_EQ(at.told->right.content, "hello");
    CHECK_EQ(at.seen.handshakes, 2u);
    CHECK_EQ(at.seen.spoken, "http/1.1");
  }
}

#if defined(__x86_64__)
TEST_CASE("load: the cipher runs on the processor's own instructions, where it has them") {
  const crypto::cpu_features told = load::cpu_for_ciphers();
  // Asked of the processor itself: Clang has no __builtin_cpu_supports for Windows' linker.
  unsigned a = 0;
  unsigned b = 0;
  unsigned c = 0;
  unsigned d = 0;
  REQUIRE(__get_cpuid(1, &a, &b, &c, &d) != 0);
  CHECK_EQ(told.aes, (c & bit_AES) != 0);
  CHECK_EQ(told.clmul, (c & bit_PCLMUL) != 0);
}
#endif

TEST_CASE("load: a server's own certificate is right under whatever name, an authority's is not") {
  const papers server("elsewhere.example");
  CHECK(look(server, "own.pem", pem(server.own)).told.has_value());
  const a_look at = look(server, "root.pem", pem(server.authority.root()));
  REQUIRE(!at.told);
  CHECK(has(at.told.error(), "its certificate is for another name"));
}

TEST_CASE("load: a server that nobody vouches for is refused, with what to type") {
  const papers server("localhost");
  const a_look at = look(server);
  REQUIRE(!at.told);
  CHECK(
      has(at.told.error(), "localhost:8443: its certificate is from nobody that is trusted here"));
  CHECK(has(at.told.error(), "\n  load https://localhost:8443/ --trust FILE.pem\n"));
  CHECK(has(at.told.error(), "\n  load https://localhost:8443/ --trust 3F:A0:..."));
  CHECK_EQ(at.seen.requests, 0u);

  papers of_http2("localhost");
  of_http2.speaks = {"h2"};
  const a_look other_way = look(of_http2, "", "", true);
  REQUIRE(!other_way.told);
  CHECK(has(other_way.told.error(), "\n  load https://localhost:8443/ --http2 --trust FILE.pem\n"));

  // Somebody else's certificate, as a file and as a fingerprint.
  net::testing::test_authority other(2, "another");
  for (const auto& [trust, file] : {std::pair{std::string("other.pem"), pem(other.root())},
                                    {fingerprint(other.root()), std::string()}}) {
    const a_look no = look(server, trust, file);
    REQUIRE(!no.told);
    CHECK(has(no.told.error(), "--trust " + trust + " does not vouch for it"));
    CHECK_EQ(no.seen.requests, 0u);
  }
}

namespace {

using quic_server = load::testing::http3_server<>;

task<looked> look_by_quic(network& net, const load::options& what, load::belief& whom,
                          quic_server& server, exec::open_scope& scope) {
  scope.start(server.serve(scope));
  auto told = co_await load::look(net, what, whom);
  scope.cancel();
  co_return told;
}
task<looked> look_with_quic_server(network& net, const load::options& what, load::belief& whom,
                                   const load::testing::http3_behaviour& how,
                                   load::testing::http3_served& seen) {
  quic_server server(net, 8443, how, seen);
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_by_quic(net, what, whom, server, scope); });
}
// "hello", or what the look says; how many requests came.
std::pair<std::string, std::uint64_t> look_by_http3(papers& server, const std::string& trust = "",
                                                    const std::string& file = "") {
  network net;
  std::vector<const char*> words{"https://localhost:8443/", "--http3"};
  if (!trust.empty())
    words.insert(words.end(), {"--trust", trust.c_str()});
  const auto what = load::read_options(words);
  REQUIRE(what);
  auto whom = file.empty() ? load::read_trust(trust) : load::read_belief(trust, file);
  REQUIRE(whom);
  server.speaks = {"h3"};
  load::testing::http3_behaviour how;
  how.who = &server.who;
  load::testing::http3_served seen;
  const looked told = net::run(
      net, [&](network& on) { return look_with_quic_server(on, *what, *whom, how, seen); });
  return {told ? told->right.content : told.error(), seen.requests};
}

} // namespace

TEST_CASE("load: by HTTP/3 a server is believed and refused as by every other protocol") {
  papers server("localhost");
  net::testing::test_authority other(2, "another");
  for (const auto& [trust, file] : {std::pair{std::string("own.pem"), pem(server.own)},
                                    {std::string("root.pem"), pem(server.authority.root())},
                                    {fingerprint(server.own), std::string()}})
    CHECK_EQ(look_by_http3(server, trust, file).first, "hello");

  const auto [nobody, asked] = look_by_http3(server);
  CHECK(has(nobody, "localhost:8443: its certificate is from nobody that is trusted here"));
  CHECK(has(nobody, "\n  load https://localhost:8443/ --http3 --trust FILE.pem\n"));
  CHECK_EQ(asked, 0u);
  for (const auto& [trust, file] : {std::pair{std::string("other.pem"), pem(other.root())},
                                    {fingerprint(other.root()), std::string()}}) {
    const auto [told, requests] = look_by_http3(server, trust, file);
    CHECK(has(told, "--trust " + trust + " does not vouch for it"));
    CHECK_EQ(requests, 0u);
  }
  papers elsewhere("elsewhere.example");
  const auto [named, none] = look_by_http3(elsewhere, "root.pem", pem(elsewhere.authority.root()));
  CHECK(has(named, "its certificate is for another name"));
  CHECK_EQ(none, 0u);
  papers early("localhost", 3'900'000'000);
  CHECK(has(look_by_http3(early, "root.pem", pem(early.authority.root())).first,
            "its certificate is not valid yet"));
}

TEST_CASE("load: without --trust the system's authorities count, and an expired one has no cure") {
  network net;
  web::testing::server far(net, "https://far.example");
  far.answer("/", "hello");
  const std::vector<const char*> words{"https://far.example/", "--elsewhere"};
  const auto what = load::read_options(words);
  REQUIRE(what);
  load::belief whom;
  const looked told = net::run(net, [&](network& on) { return load::look(on, *what, whom); });
  REQUIRE(told);
  CHECK_EQ(told->right.content, "hello");
  CHECK(!whom.empty()); // the workers have the list, and do not read it for each connection
  far.certificate_expired();
  const looked late = net::run(net, [&](network& on) { return load::look(on, *what, whom); });
  REQUIRE(!late);
  CHECK_EQ(late.error(), "far.example: its certificate has expired");
}

TEST_CASE("load: what --trust names and is no certificate is refused with the reason") {
  const auto cut = load::read_trust("3F:A0:11");
  REQUIRE(!cut);
  CHECK(has(cut.error(), "32 pairs of digits with colons between them, not \"3F:A0:11\""));
  const auto nowhere = load::read_trust("/nowhere/at/all.pem");
  REQUIRE(!nowhere);
  CHECK(nowhere.error().starts_with("--trust /nowhere/at/all.pem: "));
  const auto key = load::read_belief("a.key", "-----BEGIN PRIVATE KEY-----\nAAAA\n"
                                              "-----END PRIVATE KEY-----\n");
  REQUIRE(!key);
  CHECK(has(key.error(), "--trust a.key, line 1: this is a private key"));
  const auto none = load::read_trust("");
  REQUIRE(none);
  CHECK(none->empty());
}

namespace {

task<time::instant> now_of(network& net) { co_return net.loop().now(); }

task<load::tally> work_and_stop(network& net, load::part mine, const load::belief& whom,
                                const behaviour& how, served& seen, exec::open_scope& scope) {
  scope.start(load::testing::serve(net, 8443, how, seen, scope.token()));
  load::secure_network<network> safe(net, "localhost", whom);
  load::worker<load::secure_network<network>> work(safe, std::move(mine));
  auto line = [&] { return now_of(net); };
  load::tally told = co_await work.run(line);
  scope.cancel();
  co_return told;
}
task<load::tally> work_with_server(network& net, const load::part& mine, const load::belief& whom,
                                   const behaviour& how, served& seen) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return work_and_stop(net, mine, whom, how, seen, scope); });
}

// Four connections for a second and nothing before it.
load::tally one_second(const papers& server, const load::belief& whom, behaviour how,
                       served& seen) {
  network net;
  const load::right_answer hello{.status = 200, .content = "hello"};
  load::part mine;
  mine.to = io::ipv6_endpoint(io::ipv6_address::loopback(), 8443);
  mine.page.authority = "localhost";
  mine.right = &hello;
  mine.connections = 4;
  how.who = &server.who;
  return net::run(net, [&](network& on) { return work_with_server(on, mine, whom, how, seen); });
}

} // namespace

TEST_CASE("load: a run by TLS counts as one without, and its handshakes too") {
  const papers server("localhost");
  const auto whom = load::read_trust(fingerprint(server.own));
  REQUIRE(whom);
  served seen;
  behaviour how; // a millisecond for each answer
  const load::tally kept = one_second(server, *whom, how, seen);
  CHECK_EQ(kept.right, kept.asked);
  CHECK(kept.done_in_time >= 3990 && kept.done_in_time <= 4000);
  CHECK_EQ(seen.handshakes, 4u);
  CHECK_EQ(kept.connected_in_time, 0u);

  served again;
  how.answers_each = 10;
  const load::tally ended = one_second(server, *whom, how, again);
  CHECK_EQ(ended.right, ended.asked);
  CHECK(ended.connected_in_time > 100);
  CHECK(ended.connected_in_time * 10 <= ended.done_in_time + 40);
  CHECK(ended.connected_in_time * 10 + 80 >= ended.done_in_time);
  CHECK(again.handshakes >= ended.connected_in_time + 4);
}

TEST_CASE("load: during a run too, only the server that was looked at is taken") {
  const papers server("localhost");
  const papers thief("other.example");
  const auto whom = load::read_trust(fingerprint(thief.own));
  REQUIRE(whom);
  served seen;
  const load::tally told = one_second(server, *whom, {}, seen);
  CHECK_EQ(told.right, 0u);
  CHECK(told.failed_connects > 0);
  CHECK_EQ(told.not_taken_since, "its certificate is not the one that is expected of it");
  CHECK_EQ(seen.requests, 0u);
}

TEST_CASE("load: the report names TLS, and how many connections were made in the measured time") {
  const std::vector<const char*> words{"https://localhost:8443/"};
  auto what = load::read_options(words);
  REQUIRE(what);
  load::tally seen;
  seen.asked = seen.right = seen.done_in_time = seen.ended_in_time = 5000;
  const std::vector<load::tally> kept{seen};
  const std::string quiet = load::report(*what, 1, true, kept, {});
  CHECK(has(quiet, "https://localhost:8443/\nHTTP/1.1 by TLS 1.3 with "
                   "TLS_AES_128_GCM_SHA256 and X25519, 64 connections"));
  CHECK(!has(quiet, "new connection"));
  seen.connected_in_time = 1234;
  const std::vector<load::tally> ended{seen};
  CHECK(has(load::report(*what, 1, true, ended, {}),
            "1,234 new connections were made in the measured time, each with a TLS handshake, for "
            "5,000 requests."));
  what->to.secure = false;
  CHECK(has(load::report(*what, 1, true, ended, {}),
            "1,234 new connections were made in the measured time, for 5,000 requests."));
}
