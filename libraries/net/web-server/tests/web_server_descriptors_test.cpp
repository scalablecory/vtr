// web::serve in a process that may have 64 descriptors, with 100 clients at once in another one:
// each gets its answer in the end, and the program's user is told why it takes a while.
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

namespace {

std::string_view hello() { return "hello"; }
struct api : web::routes<web::get<"/", hello>> {};

// The server's process, on so many cores. Its lines come out of `out`.
[[noreturn]] void serve(int out, std::size_t cores) {
  const ::rlimit few{.rlim_cur = 64, .rlim_max = 64};
  ::setrlimit(RLIMIT_NOFILE, &few);
  ::alarm(30); // if the test goes first
  const auto on = [](auto& net, const int& to) {
    return web::serve<api>(net, web::port{0}, web::times{.silence = time::milliseconds(300)},
                           web::tells{[to](std::string_view line) noexcept {
                             const std::string whole = std::string(line) + "\n";
                             (void)!::write(to, whole.data(), whole.size());
                           }});
  };
  try {
    if (cores == 1)
      net::run([&](auto& net) { return on(net, out); });
    else
      net::run_on_every_core(net::at_most{cores}, on, std::as_const(out));
  } catch (const failure& e) {
    std::fprintf(stderr, "%s\n", e.what());
  }
  ::_exit(0);
}

// What comes from `from` until `enough` says so, its end, or `most` of silence.
template <class Enough>
std::string hear(int from, int most_ms, Enough enough) {
  std::string all;
  std::array<char, 1024> piece;
  while (!enough(all)) {
    ::pollfd ready{.fd = from, .events = POLLIN, .revents = 0};
    if (::poll(&ready, 1, most_ms) <= 0)
      break;
    const ::ssize_t got = ::read(from, piece.data(), piece.size());
    if (got <= 0)
      break;
    all.append(piece.data(), static_cast<std::size_t>(got));
  }
  return all;
}

int connect_to(std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  ::sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_port = __builtin_bswap16(port);
  at.sin_addr.s_addr = __builtin_bswap32(INADDR_LOOPBACK);
  if (::connect(fd, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

void ask_with_100_clients(std::size_t cores) {
  int lines[2];
  REQUIRE(::pipe2(lines, O_CLOEXEC) == 0);
  std::fflush(nullptr);
  const ::pid_t server = ::fork();
  REQUIRE(server >= 0);
  if (server == 0)
    serve(lines[1], cores);
  ::close(lines[1]);
  const std::string first =
      hear(lines[0], 10'000, [](const std::string& all) { return all.ends_with('\n'); });
  const std::size_t colon = first.rfind(':');
  const auto port = static_cast<std::uint16_t>(
      colon == std::string::npos ? 0 : std::atoi(first.c_str() + colon + 1));
  CHECK(port != 0);

  // All are connected and stay: the server has no place for some until it closes silent ones.
  std::vector<int> clients;
  constexpr std::string_view request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
  for (int i = 0; port != 0 && i < 100; ++i) {
    clients.push_back(connect_to(port));
    CHECK(clients.back() >= 0);
    CHECK_EQ(::send(clients.back(), request.data(), request.size(), MSG_NOSIGNAL),
             static_cast<::ssize_t>(request.size()));
  }
  int answered = 0;
  for (const int client : clients) {
    const std::string answer =
        hear(client, 5'000, [](const std::string& all) { return all.ends_with("hello"); });
    answered += answer.starts_with("HTTP/1.1 200") && answer.ends_with("hello");
  }
  CHECK_EQ(answered, 100);
  for (const int client : clients)
    ::close(client);
  ::kill(server, SIGTERM);
  const std::string later = hear(lines[0], 10'000, [](const std::string&) { return false; });
  int status = -1;
  CHECK_EQ(::waitpid(server, &status, 0), server);
  CHECK_EQ(status, 0);
  ::close(lines[0]);

  // Once, though the accept was tried again and again.
  constexpr std::string_view start = "no more connections get in for now, with ";
  const std::size_t at = later.find(start);
  REQUIRE(at != std::string::npos);
  CHECK(later.find(" open: this program may have 64 files and connections open. LimitNOFILE=") !=
        std::string::npos);
  CHECK(later.find(start, at + 1) == std::string::npos);
}

} // namespace

TEST_CASE("web server: with 64 descriptors all of 100 clients are answered, and its user is told") {
  ask_with_100_clients(1);
}

TEST_CASE("web server: so on three cores, whose user is told once and of all connections") {
  if (net::usable_cores() < 3)
    SKIP("fewer than three processors here");
  ask_with_100_clients(3);
}
