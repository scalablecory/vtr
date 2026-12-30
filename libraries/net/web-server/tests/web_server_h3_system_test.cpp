// web::serve with web::h3 on this system's sockets, on 127.0.0.1 at a port that is free: with
// net::run, and with net::run_on_every_core on one core and on several.
#include "quic_caller.hpp"
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

namespace {

struct house {};
std::string_view hello(const house&) { return "hello"; }
const std::string large(300000, 'l'); // more than any buffer on the way
std::string_view long_story(const house&) { return large; }
struct api : web::routes<web::get<"/", hello>, web::get<"/long", long_story>> {};
// One for each core.
struct desk {
  char number;
};
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
struct which_api : web::routes<web::get<"/which", which>> {};

// A folder for the server's key, which goes at the end.
struct folder {
  std::filesystem::path at = std::filesystem::temp_directory_path() /
                             ("vtr-web-h3-" + std::to_string(std::random_device{}()));
  folder() { std::filesystem::create_directory(at); }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() { std::filesystem::remove_all(at); }
  [[nodiscard]] std::string key() const { return (at / "house.key").string(); }
};
// The certificate in it (vtr/web/kept_identity.hpp).
std::vector<std::byte> certificate_in(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  const std::string all((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  REQUIRE(all.size() > 116u);
  const auto bytes = std::as_bytes(std::span(all)).subspan(84, all.size() - 116);
  return {bytes.begin(), bytes.end()};
}

struct seen {
  std::uint16_t port = 0;
  int hellos = 0, stories = 0, connected = 0;
};

// Three connections, one after the other, each with twenty requests at once.
template <class Network>
task<void> ask(Network& net, std::string path, seen& saw, io::cancel_source& stop) {
  for (int round = 0; round < 3; ++round) {
    quic_caller::line_to<Network> one(net, certificate_in(path));
    for (int i = 0; i < 20; ++i) {
      http3::testing::exchange it;
      it.path = i % 10 == 9 ? "/long" : "/";
      it.authority = "localhost";
      one.app.requests.push_back(it);
    }
    io::cancel_source enough;
    const exec::executor::deadline limit(net.loop(), enough, net.loop().now() + time::seconds(10));
    co_await one.run(saw.port, enough.token());
    saw.connected += one.connected ? 1 : 0;
    for (const auto& it : one.app.requests) {
      saw.hellos += it.status == 200 && it.response_body == "hello" ? 1 : 0;
      saw.stories += it.status == 200 && it.response_body == large ? 1 : 0;
    }
  }
  stop.request_cancel();
}

template <class Network>
task<void> serve_and_ask(Network& net, const house& home, std::string path, seen& saw) {
  io::cancel_source stop;
  const web::tells hears{[&saw](std::string_view text) noexcept {
    const auto colon = text.rfind(':');
    if (text.starts_with("serving on ") && colon != text.npos)
      std::from_chars(text.data() + colon + 1, text.data() + text.size(), saw.port);
  }};
  co_await when_all(web::serve<api>(net, home, web::port{0}, hears, stop.token(),
                                    web::https{.credentials = web::kept_in(path)}, web::h2{},
                                    web::h3{}),
                    ask(net, path, saw, stop));
}

} // namespace

TEST_CASE("web server h3: three clients in turn, each with many requests at once, on this system") {
  const folder kept;
  const house home;
  seen saw;
  net::run([&](auto& net) { return serve_and_ask(net, home, kept.key(), saw); });
  CHECK_EQ(saw.connected, 3);
  CHECK_EQ(saw.hellos, 54);
  CHECK_EQ(saw.stories, 6);
}

TEST_CASE("web server h3: a program for every core has it on a machine with one") {
  static seen saw; // the program captures nothing, and one core alone runs it
  const folder kept;
  const house home;
  const std::string key = kept.key();
  net::run_on_every_core(
      net::at_most{1},
      [](auto& net, const house& all, const std::string& path) {
        return serve_and_ask(net, all, path, saw);
      },
      home, key);
  CHECK_EQ(saw.connected, 3);
  CHECK_EQ(saw.hellos, 54);
  CHECK_EQ(saw.stories, 6);
}

namespace {

// Many clients of the first core at once, and what they have heard.
constexpr int clients = 48, requests_of_each = 5;
struct heard {
  std::atomic<std::uint16_t> port = 0;
  int answered = 0, heard_two = 0;
  std::set<std::string> cores;
};
heard many; // the program captures nothing

template <class Network>
task<void> many_ask(Network& net, std::string path) {
  while (many.port == 0 && !net.core().stop().requested())
    (void)co_await net.loop().sleep_for(time::milliseconds(1));
  using caller = quic_caller::line_to<Network>;
  std::vector<std::unique_ptr<caller>> all;
  io::cancel_source enough;
  const exec::executor::deadline limit(net.loop(), enough, net.loop().now() + time::seconds(20));
  std::vector<task<void>> runs;
  for (int i = 0; i < clients; ++i) {
    auto& one = *all.emplace_back(std::make_unique<caller>(net, certificate_in(path)));
    for (int each = 0; each < requests_of_each; ++each) {
      http3::testing::exchange it;
      it.path = "/which";
      it.authority = "localhost";
      one.app.requests.push_back(it);
    }
    runs.push_back(one.run(many.port, enough.token()));
  }
  co_await when_all(std::move(runs));
  for (const auto& one : all) {
    std::set<std::string> its;
    for (const auto& it : one->app.requests) {
      many.answered += it.status == 200 ? 1 : 0;
      its.insert(it.response_body);
    }
    many.heard_two += its.size() == 1 ? 0 : 1;
    many.cores.merge(its);
  }
  net.core().end_all();
}

} // namespace

TEST_CASE("web server h3: on several cores each of many clients is answered by one core") {
  if (net::usable_cores() < 2)
    SKIP("one processor here");
  const folder kept;
  const std::string key = kept.key();
  net::run_on_every_core(
      net::at_most{4},
      [](auto& net, const std::string& path) -> task<void> {
        const desk mine{static_cast<char>('0' + net.core().index())};
        const web::tells hears{[](std::string_view text) noexcept {
          const auto colon = text.rfind(':');
          std::uint16_t found = 0;
          if (text.starts_with("serving on ") && colon != text.npos)
            std::from_chars(text.data() + colon + 1, text.data() + text.size(), found);
          if (found != 0)
            many.port = found;
        }};
        std::vector<task<void>> parts;
        parts.push_back(web::serve<which_api>(net, mine, web::port{0}, hears,
                                              web::https{.credentials = web::kept_in(path)},
                                              web::h3{}));
        if (net.core().first())
          parts.push_back(many_ask(net, path));
        co_await when_all(std::move(parts));
      },
      key);
  CHECK_EQ(many.answered, clients * requests_of_each);
  CHECK_EQ(many.heard_two, 0);
  CHECK(many.cores.size() >= 2);
}
