// Connects to a server by name and prints the line with which it greets:
// dns_banner HOST PORT [SECONDS]. Mail, SSH and FTP servers speak first.
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

namespace {

// guide: banner
vtr::task<void> show_banner(auto& connector, vtr::exec::executor& loop, vtr::buffer_pool& buffers,
                            const char* host, std::uint16_t port, int seconds, bool& greeted) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(seconds));

  auto made = co_await connector.connect(host, port, stop.token());
  if (made.status != dns::connect_status::connected) {
    std::printf("%s: %s\n", host, describe(made.status));
    co_return;
  }
  char address[48] = {};
  io::format(made.peer.address(), address);
  std::printf("connected to %s, addresses tried: %u\n", address, made.attempts);

  // The line may come in pieces: read until it ends, the server does, or the time is up.
  vtr::lease buffer = buffers.try_acquire();
  std::string_view text;
  const char* cut = buffer.empty() ? "no memory to read into" : nullptr; // why there is no line
  while (!cut && !text.contains('\n')) {
    auto got = co_await made.stream->read(std::move(buffer), stop.token());
    buffer = std::move(got.buffer);
    text = {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
    if (!got.status)
      cut = stop.token().requested() ? "the time is up" : "the connection broke";
    else if (*got.status == 0)
      cut = "it hung up";
    else if (buffer.tailroom() == 0)
      cut = "it goes on without an end";
  }
  const std::string line(text.substr(0, text.find_first_of("\r\n")));
  if (!line.empty())
    std::printf("it says: %s\n", line.c_str());
  greeted = text.contains('\n');
  if (cut && !greeted)
    std::printf("no whole line: %s\n", cut);
}
// guide: end

} // namespace

// The whole word as a number from 1 to `most`, or 0.
int number(std::string_view word, int most) {
  int value = 0;
  const auto [end, wrong] = std::from_chars(word.data(), word.data() + word.size(), value);
  return wrong == std::errc() && end == word.data() + word.size() && value > 0 && value <= most
             ? value
             : 0;
}

int main(int argc, char** argv) {
  const int port = argc == 3 || argc == 4 ? number(argv[2], 65535) : 0;
  const int seconds = argc == 4 ? number(argv[3], 86400) : 10;
  if (port == 0 || seconds == 0) {
    std::puts("usage: dns_banner HOST PORT [SECONDS]");
    return 2;
  }
  std::ifstream file("/etc/resolv.conf");
  const std::string text(std::istreambuf_iterator<char>(file), {});
  std::array<io::ipv6_address, 3> addresses; // an IPv4 server at its mapped address
  std::array<io::ipv6_endpoint, 3> servers;
  const std::size_t count = dns::parse_resolv_conf(text, addresses);
  for (std::size_t i = 0; i < count; ++i)
    servers[i] = {addresses[i], dns::server_port};

  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret)) {
    std::puts("no io_uring, or no random numbers");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};

  // guide: make
  // Sockets that reach IPv4 and IPv6 alike.
  vtr::uring::legacy::udp6_socket_source sockets{vtr::uring::udp6_socket_source{&ring}};
  vtr::uring::legacy::tcp6_stream_source streams{vtr::uring::tcp6_stream_source{&ring}};
  dns::resolver resolver(sockets, streams, loop, buffers, {.seed = secret});
  resolver.set_servers(std::span(servers).first(count));
  dns::connector connector(resolver, streams, loop);
  // guide: end
  bool greeted = false;
  vtr::exec::run(loop,
                 show_banner(connector, loop, buffers, argv[1], static_cast<std::uint16_t>(port),
                             seconds, greeted),
                 ring);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
  return greeted ? 0 : 1;
}
