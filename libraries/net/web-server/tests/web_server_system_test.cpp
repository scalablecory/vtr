// web::serve on this system's sockets, with web::client as its client. On 127.0.0.1, at a port
// that is free.
#include <algorithm>
#include <array>
#include <barrier>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>

using namespace vtr;
using net::system_network;

namespace {

struct counter {
  int asked = 0;
};
std::string_view hello(counter& seen) {
  ++seen.asked;
  return "hello";
}
struct api : web::routes<web::get<"/", hello>> {};

// Where the server says that it is.
struct place {
  std::string address;
  auto listener() {
    return web::tells{[this](std::string_view line) noexcept {
      if (line.starts_with("serving on "))
        address = line.substr(11);
    }};
  }
};

task<void> ask(system_network& net, const place& where, int times, io::cancel_source& stop) {
  web::client web(net);
  for (int i = 0; i < times; ++i) {
    auto answer = co_await web.get(where.address);
    CHECK(answer.ok());
    CHECK_EQ(co_await answer.text(), "hello");
  }
  stop.request_cancel();
}

task<void> serve_and_ask(system_network& net, counter& seen, int times) {
  place where;
  io::cancel_source stop;
  co_await when_all(web::serve<api>(net, seen, web::port{0}, where.listener(), stop.token()),
                    ask(net, where, times, stop));
}

} // namespace

namespace {

// The certificate in the file of a key (vtr/web/kept_identity.hpp).
std::string certificate_in(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  const std::string all((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return all.size() < 116 ? std::string() : all.substr(84, all.size() - 116);
}

task<void> ask_in_secret(system_network& net, const place& where, std::string path,
                         io::cancel_source& stop) {
  const std::string known = certificate_in(path);
  web::client web(net, {.exactly = std::as_bytes(std::span(known))});
  auto answer = co_await web.get(where.address);
  CHECK_EQ(co_await answer.text(), "hello");
  stop.request_cancel();
}

task<void> serve_in_secret(system_network& net, counter& seen, std::string path) {
  place where;
  io::cancel_source stop;
  co_await when_all(web::serve<api>(net, seen, web::port{0}, where.listener(), stop.token(),
                                    web::https{.credentials = web::kept_in(path)}),
                    ask_in_secret(net, where, path, stop));
}

} // namespace

TEST_CASE("web server: over https with its key in a file, which the next start finds") {
  const auto directory = std::filesystem::temp_directory_path() /
                         ("vtr-web-server-" + std::to_string(std::random_device{}()));
  std::filesystem::create_directory(directory);
  const std::string path = (directory / "house.key").string();
  counter seen;
  net::run([&](auto& net) { return serve_in_secret(net, seen, path); });
  const std::string first = certificate_in(path);
  CHECK(!first.empty());
  net::run([&](auto& net) { return serve_in_secret(net, seen, path); });
  CHECK(certificate_in(path) == first);
  CHECK_EQ(seen.asked, 2);
  std::filesystem::remove_all(directory);
}

namespace {
// What a server that starts with this file and name says of its certificate, or why it does not.
std::string starts(const std::string& path, const std::string& name) {
  std::string said;
  counter seen;
  io::cancel_source stop;
  stop.request_cancel();
  try {
    net::run([&](auto& net) {
      return web::serve<api>(net, seen, web::port{0}, stop.token(), web::called{name},
                             web::https{.credentials = web::kept_in(path)},
                             web::tells{[&said](std::string_view line) noexcept {
                               if (line.contains("SHA-256"))
                                 said = line.substr(line.find("SHA-256") + 8);
                             }});
    });
  } catch (const std::exception& e) {
    said = e.what();
  }
  return said;
}
} // namespace

TEST_CASE("web server: servers in threads that start at once with one file have one certificate") {
  const auto directory = std::filesystem::temp_directory_path() /
                         ("vtr-web-server-" + std::to_string(std::random_device{}()));
  std::filesystem::create_directory(directory);
  const std::string path = (directory / "house.key").string();
  // The first round finds no file, and each one behind it a file for another name.
  for (int round = 0; round < 25; ++round) {
    const std::string name = "house" + std::to_string(round) + ".example";
    std::array<std::string, 4> said;
    std::barrier together(static_cast<std::ptrdiff_t>(said.size()));
    {
      std::vector<std::jthread> servers;
      for (std::string& one : said)
        servers.emplace_back([&] {
          together.arrive_and_wait();
          one = starts(path, name);
        });
    }
    const std::string file = certificate_in(path);
    const x509_crypto::fingerprint kept(std::as_bytes(std::span(file)));
    for (const std::string& one : said)
      CHECK_EQ(one, kept.view());
  }
  std::set<std::string> files;
  for (const auto& each : std::filesystem::directory_iterator(directory))
    files.insert(each.path().filename().string());
#ifdef _WIN32 // whose lock is a file for the whole folder, which stays (secrets::lock)
  CHECK(files == std::set<std::string>{".vtr-secrets-lock", "house.key"});
#else
  CHECK(files == std::set<std::string>{"house.key"});
#endif
  std::filesystem::remove_all(directory);
}

namespace {

// This system's network, which does not say what the processor has.
struct mute_network : system_network {
  void crypto_features() const = delete;
};
template <class Network>
concept says_processor = requires(Network& net) { net.crypto_features(); };

// What a server that sends much at once encrypts.
std::string_view much(counter& seen) {
  static const std::string all(4U << 20U, 'x');
  ++seen.asked;
  return all;
}
struct much_api : web::routes<web::get<"/", much>> {};

template <class Network>
task<void> ask_much(Network& net, std::string path, const std::string& address,
                    io::cancel_source& stop) {
  const std::string known = certificate_in(path);
  system_network& all_said = net; // the client always uses the instructions
  web::client web(all_said, {.exactly = std::as_bytes(std::span(known))});
  auto answer = co_await web.get(address);
  std::size_t bytes = 0;
  while (const auto part = co_await answer.read())
    bytes += part->size();
  CHECK_EQ(bytes, std::size_t{4} << 20U);
  stop.request_cancel();
}
template <class Network>
task<void> serve_much(Network& net, std::string path, std::vector<std::string>& told) {
  counter seen;
  std::string address;
  io::cancel_source stop;
  const auto hears = [&](std::string_view line) noexcept {
    told.emplace_back(line);
    if (line.starts_with("serving on "))
      address = line.substr(11);
  };
  co_await when_all(web::serve<much_api>(net, seen, web::port{0}, web::tells{hears}, stop.token(),
                                         web::https{.credentials = web::kept_in(path)}),
                    ask_much(net, path, address, stop));
}

// The CPU time in ms of a server over https and its client for one large answer, and what the
// server told.
template <class Network>
double large_answer_ms(const std::string& key, std::vector<std::string>& told) {
  Network net;
  const std::clock_t began = std::clock();
  net::run(net, [&](auto& on) { return serve_much(on, key, told); });
  return static_cast<double>(std::clock() - began) * 1000 / CLOCKS_PER_SEC;
}

} // namespace

TEST_CASE("web server: https uses the processor's instructions, or says that it cannot") {
  CHECK(says_processor<system_network>);
  CHECK(!says_processor<mute_network>);
  if (!system_network::crypto_features().aes)
    SKIP("this processor has no instructions for AES");
  const auto directory = std::filesystem::temp_directory_path() /
                         ("vtr-web-server-" + std::to_string(std::random_device{}()));
  std::filesystem::create_directory(directory);
  const std::string key = (directory / "house.key").string();
  double with = 1e9, without = 1e9; // the best of three, taken in turns
  for (int round = 0; round < 3; ++round) {
    std::vector<std::string> said, said_mute;
    with = std::min(with, large_answer_ms<system_network>(key, said));
    without = std::min(without, large_answer_ms<mute_network>(key, said_mute));
    const auto slow = [](const std::string& line) { return line.contains("times slower"); };
    CHECK_EQ(std::ranges::count_if(said, slow), 0);
    CHECK_EQ(std::ranges::count_if(said_mute, slow), 1);
  }
  std::filesystem::remove_all(directory);
  std::printf("%.1f ms with the instructions, %.1f ms without\n", with, without);
  CHECK(with < without / 2);
}

TEST_CASE("web server: it serves on this system's sockets, and ends") {
  for (int round = 0; round < 3; ++round) {
    counter seen;
    net::run([&](auto& net) { return serve_and_ask(net, seen, 20); });
    CHECK_EQ(seen.asked, 20);
  }
}
