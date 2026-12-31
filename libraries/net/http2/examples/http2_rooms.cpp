// Three pages written into the response's own buffers (rooms.hpp), over HTTP/2 on io_uring's
// sockets, the file read by io_uring too. A second port speaks HTTP/1.1, whose responses have no
// rooms yet: it says so. Usage: http2_rooms [FILE [H2_PORT [H1_PORT]]] (0: any free port; without
// a FILE it serves itself); ends with Ctrl-C.
// Try: curl --http2-prior-knowledge http://127.0.0.1:8082/sketch
#include "rooms.hpp"
#include <charconv>
#include <fstream>
#include <iterator>
#include <print>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

namespace {

std::optional<disk_file> open_file(vtr::uring::ring& ring, const char* path) {
  try {
    disk_file file{vtr::uring::block_file::open(ring, path, {.read_only = true}), {}};
    std::ifstream rest(path, std::ios::binary);
    rest.seekg(static_cast<std::streamoff>(file.in_blocks()));
    file.tail.assign(std::istreambuf_iterator<char>(rest), {});
    return file;
  } catch (const vtr::failure&) {
    return std::nullopt;
  }
}

} // namespace

int main(int argc, char** argv) {
  const char* const path = argc > 1 ? argv[1] : "/proc/self/exe";
  std::uint16_t ports[2] = {8082, 8080}; // HTTP/2, HTTP/1.1
  for (int i = 2; i < argc && i <= 3; ++i) {
    const std::string_view text = argv[i];
    const auto [last, ec] = std::from_chars(text.data(), text.data() + text.size(), ports[i - 2]);
    if (ec != std::errc{} || last != text.data() + text.size()) {
      std::println(stderr, "{} is no port", text);
      return 1;
    }
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  std::optional<disk_file> file = open_file(ring, path);
  if (!file) {
    std::println(stderr, "{}: no file of 512 bytes or more that can be read", path);
    return 1;
  }
  const auto loopback = io::ipv4_address::from_octets(127, 0, 0, 1);
  auto h2 = vtr::uring::legacy::listen(ring, {loopback, ports[0]});
  auto h1 = vtr::uring::legacy::listen(ring, {loopback, ports[1]});
  if (!h2 || !h1) {
    std::println(stderr, "cannot listen on ports {} and {}", ports[0], ports[1]);
    return 1;
  }
  std::println("h2c://127.0.0.1:{} http://127.0.0.1:{}", h2->local_endpoint().port(),
               h1->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> connections{16384};
  vtr::paged_buffer_pool<> answers{16384}; // a room is one of these, less some 100 bytes
  pages handler{*file};
  io::cancel_source stop;
  constexpr unsigned most = 32; // connections of each version at once

  const http::server_config h1_config;
  http::server_stats h1_stats;
  executor.spawn(http::serve(*h1, executor, executor, connections, answers, handler, h1_config,
                             h1_stats, most, stop.token()));

  vtr::http2::server_config h2_config;
  h2_config.head_timeout = vtr::time::seconds(10);
  h2_config.request_timeout = vtr::time::seconds(40);
  h2_config.window_timeout = vtr::time::seconds(30);
  vtr::http2::server_stats h2_stats;
  vtr::exec::run(executor,
                 vtr::http2::serve(*h2, executor, executor, connections, answers, handler,
                                   h2_config, h2_stats, most, stop.token()),
                 ring);
  // serve() returns only when it cannot go on: its config is not valid, or accept failed.
  std::println(stderr, "the HTTP/2 server stopped");
  return 1;
}
