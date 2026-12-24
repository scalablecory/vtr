// Connects to a server by name and prints the line with which it greets: dns_banner HOST PORT.
// Mail, SSH and FTP servers speak first.
#include <array>
#include <cstdio>
#include <cstdlib>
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

// guide: types
// Sockets that reach IPv4 and IPv6 alike.
using udp_sockets = vtr::uring::legacy::udp6_socket_source;
using tcp_streams = vtr::uring::legacy::tcp6_stream_source;
using resolver_type =
    dns::resolver<udp_sockets, vtr::exec::executor, 8, vtr::alloc::default_pool, tcp_streams>;
using connector_type = dns::connector<resolver_type, tcp_streams, vtr::exec::executor>;
// guide: end

namespace {

const char* in_words(dns::connect_status status) {
  switch (status) {
  case dns::connect_status::name_not_found:
    return "there is no such name, or it has no address";
  case dns::connect_status::resolver_timeout:
    return "no name server answered";
  case dns::connect_status::connect_failed:
    return "none of its addresses takes the connection";
  case dns::connect_status::canceled:
    return "it took too long";
  default:
    return "the name servers could not say";
  }
}

// guide: banner
vtr::task<void> show_banner(connector_type& connector, vtr::exec::executor& loop,
                            vtr::buffer_pool& buffers, const char* host, std::uint16_t port) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(10));

  auto made = co_await connector.connect(host, port, stop.token());
  if (made.status != dns::connect_status::connected) {
    std::printf("%s: %s\n", host, in_words(made.status));
    co_return;
  }
  char address[48] = {};
  io::format(made.peer.address(), address);
  std::printf("connected to %s, addresses tried: %u\n", address, made.attempts);

  // The line may come in pieces: read until it ends, the server does, or the time is up.
  vtr::lease buffer = buffers.try_acquire();
  std::string_view text;
  while (!text.contains('\n') && buffer.tailroom() > 0) {
    auto got = co_await made.stream->read(std::move(buffer), stop.token());
    buffer = std::move(got.buffer);
    text = {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
    if (!got.status || *got.status == 0)
      break;
  }
  const std::string line(text.substr(0, text.find_first_of("\r\n")));
  std::printf("it says: %s\n", line.empty() ? "nothing" : line.c_str());
}
// guide: end

} // namespace

int main(int argc, char** argv) {
  const int port = argc == 3 ? std::atoi(argv[2]) : 0;
  if (port < 1 || port > 65535) {
    std::puts("usage: dns_banner HOST PORT");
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
  udp_sockets sockets{vtr::uring::udp6_socket_source{&ring}};
  tcp_streams streams{vtr::uring::tcp6_stream_source{&ring}};
  resolver_type resolver(sockets, streams, loop, buffers, {.seed = secret});
  resolver.set_servers(std::span(servers).first(count));
  connector_type connector(resolver, streams, loop);
  // guide: end
  vtr::exec::run(
      loop, show_banner(connector, loop, buffers, argv[1], static_cast<std::uint16_t>(port)), ring);
}
