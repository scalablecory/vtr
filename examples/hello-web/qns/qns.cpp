// hello_web_qns: hello-web's HTTP/3 path serving a directory's files, the server side of the
// QUIC interop runner's http3 case (decision 0221; tools/interop/qns/run_endpoint.sh starts
// it). The Linux host's parts, composed here: web_host::h3_service (the QUIC endpoint, TLS
// over QUIC and http3::server that every web host's web::h3 serves through) on an io_uring
// UDP socket, its credentials from files (<vtr/web_host/linux_tls.hpp>), its pools the
// host's (paged_buffer_pool, web_host::arena_pages). Only the route lives here: a
// streaming handler answering `GET /NAME` with the file NAME of the directory, its
// Content-Length declared before the first write, HEAD with the head alone, and 404 for a
// target www_name refuses (another '/', "..", a query) or a name that is not a regular
// file. The library code is the host's; a program that does not link this links none of
// it.
//   hello_web_qns --tls-chain FILE --tls-key FILE --www DIR [--https-port N]
//                 [--connections N]
// --tls-chain and --tls-key as linux_tls.hpp reads them (concatenated DER, leaf first; 64
// hex digits); --https-port the UDP port (443 by default), every IPv4 and IPv6 address;
// --connections the QUIC connections served at once (4 by default). Serves until killed;
// exits 2 when an option or a file is wrong, 1 when io_uring or the port is unavailable.
// Hosted only: the files are read with pread(2), a buffer's worth before each write.
#include "www_name.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/hold_datagrams.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/web_host/arena_pages.hpp>
#include <vtr/web_host/https_h3.hpp>
#include <vtr/web_host/linux_tls.hpp>

namespace {

using namespace vtr;

// The bytes read from a file before each write: a few QUIC packets' worth.
constexpr std::size_t chunk_bytes = 16384;

// Closes a descriptor when the handler's frame ends.
struct file_closer {
  int fd;
  explicit file_closer(int opened) noexcept : fd(opened) {}
  file_closer(const file_closer&) = delete;
  file_closer& operator=(const file_closer&) = delete;
  ~file_closer() { ::close(fd); }
};

// The route: the files of one directory (the header comment).
struct www_files {
  int dir = -1; // the served directory, opened by main; outlives the server

  // The regular file `name` (www_name's) directly in the directory, opened read-only and
  // not through a symbolic link: its descriptor, or -1.
  [[nodiscard]] int open_file(std::string_view name) const {
    const std::string path(name);
    const int fd = ::openat(dir, path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
      return -1;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
      ::close(fd);
      return -1;
    }
    return fd;
  }

  // http3::server's streaming kind: every request is answered here.
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    (void)body; // a GET or HEAD has none; what a client sends anyway is not read
    const std::string_view name = hello_web_qns::www_name(head.target);
    const int fd = name.empty() ? -1 : open_file(name);
    if (fd < 0) {
      out.status = 404;
      out.content_length = 0;
      (void)co_await out.finish();
      co_return;
    }
    const file_closer closing(fd);
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
      out.status = 500;
      out.content_length = 0;
      (void)co_await out.finish();
      co_return;
    }
    const auto size = static_cast<std::uint64_t>(st.st_size);
    out.status = 200;
    out.content_type = "application/octet-stream";
    out.content_length = size;
    if (head.method == "HEAD") { // the head with the file's length, which ends the stream
      if (co_await out.flush())
        (void)co_await out.finish();
      co_return;
    }
    std::vector<std::byte> chunk(chunk_bytes);
    std::uint64_t sent = 0;
    while (sent < size) {
      const ::ssize_t got =
          ::pread(closing.fd, chunk.data(), chunk.size(), static_cast<::off_t>(sent));
      if (got <= 0) { // the file shrank or failed: a cut body is never sent as a whole one
        out.abort();
        co_return;
      }
      const bool written = co_await out.write(
          std::span<const std::byte>(chunk.data(), static_cast<std::size_t>(got)));
      if (!written)
        co_return;
      sent += static_cast<std::uint64_t>(got);
    }
    (void)co_await out.finish();
  }
};

// The value of `name` among argv's (option, value) pairs, or `fallback`.
const char* option(int argc, char** argv, std::string_view name, const char* fallback) {
  for (int i = 1; i + 1 < argc; i += 2)
    if (name == argv[i])
      return argv[i + 1];
  return fallback;
}

// The run's options: each name with a value, and those known; false (usage) otherwise.
bool options_known(int argc, char** argv) {
  if (argc % 2 == 0)
    return false;
  for (int i = 1; i < argc; i += 2) {
    const std::string_view k = argv[i];
    if (k != "--tls-chain" && k != "--tls-key" && k != "--www" && k != "--https-port" &&
        k != "--connections")
      return false;
  }
  return true;
}

using socket_type = uring::legacy::udp6_socket;
using service_type = web_host::h3_service<socket_type, exec::executor>;

} // namespace

int main(int argc, char** argv) {
  namespace host = web::linux_host;
  const char* www = option(argc, argv, "--www", nullptr);
  if (!options_known(argc, argv) || www == nullptr) {
    std::fprintf(stderr,
                 "usage: %s --tls-chain FILE --tls-key FILE --www DIR [--https-port N] "
                 "[--connections N]\n",
                 argv[0]);
    return 2;
  }
  const int connections = std::atoi(option(argc, argv, "--connections", "4"));
  if (connections < 1 || connections > 4096) {
    std::fprintf(stderr, "--connections: 1 to 4096\n");
    return 2;
  }
  www_files files;
  files.dir = ::open(www, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (files.dir < 0) {
    std::fprintf(stderr, "cannot open the directory %s\n", www);
    return 2;
  }
  const host::tls_options tls = host::parse_tls(argc, argv);
  static host::tls_material material; // the service's credentials refer to it
  host::load_tls(tls, material);

  uring::ring ring;
  if (!ring.init()) {
    std::fprintf(stderr, "io_uring is not available\n");
    return 1;
  }
  auto socket = uring::legacy::bind(ring, io::ipv6_endpoint{io::ipv6_address::any(), tls.port});
  if (!socket) {
    std::fprintf(stderr, "cannot bind UDP port %u\n", unsigned{tls.port});
    return 1;
  }
  char room[240];
  const std::string_view fewer =
      uring::hold_datagrams(socket->fd(), web_host::h3_datagrams_held, room);
  if (!fewer.empty())
    std::fprintf(stderr, "%.*s\n", static_cast<int>(fewer.size()), fewer.data());
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  static service_type service(material.credentials(), random::entropy_ref(material.entropy),
                              tls::clock_ref(material.clock),
                              web::h3{.connections = static_cast<unsigned>(connections)});
  web_host::arena_pages pages; // outlives every connection
  paged_buffer_pool<> datagrams{2048};
  paged_buffer_pool<> responses{4096};
  if (!service.reserve(pages.memory())) {
    std::fprintf(stderr, "no memory for %d connections\n", connections);
    return 1;
  }
  const http::server_config http{};
  io::cancel_source stop;
  std::printf("h3 on UDP port %u, serving %s\n", unsigned{socket->local_endpoint().port()}, www);
  std::fflush(stdout);
  exec::run(
      ex,
      service.serve(*socket, ex, datagrams, responses, files, pages.memory(), http, stop.token()),
      ring);
  exec::drain(ex, ring);
  ::close(files.dir);
  return 0;
}
