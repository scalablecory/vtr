// The native TCP with Linux's as its peer, each a program's ordinary stream: one direction
// stands, since its reader reads nothing, and the other goes on. Whichever end's window is
// shut, what the other direction carries is acknowledged as it comes: nothing of it is sent
// twice, and a reset sent meanwhile arrives.
//
// Runs inside a network namespace where vtrtap0 is up with 10.0.0.1/24, Linux's address (the
// ctest entry uses tools/netns/run_in_netns.py). The native stack is 10.0.0.2.
#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/uring/tap.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {
constexpr auto linux_ip = io::ipv4_address::from_octets(10, 0, 0, 1),
               native_ip = io::ipv4_address::from_octets(10, 0, 0, 2);
constexpr io::mac_address native_mac{{0x02, 0, 0, 0, 0, 0x42}};
constexpr std::uint32_t buffer = 8192; // of the native connection, for each direction

// A socket of Linux's that never blocks the one thread of this test.
class linux_socket {
public:
  explicit linux_socket(int fd) : fd_(fd) { VTR_ASSERT(fd >= 0); }
  linux_socket(linux_socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  linux_socket& operator=(linux_socket&& other) noexcept {
    std::swap(fd_, other.fd_);
    return *this;
  }
  ~linux_socket() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  [[nodiscard]] int get() const noexcept { return fd_; }
  // Bytes taken, 0 when it has no room.
  std::size_t send(std::size_t size) {
    static const char bytes[4096] = {};
    const ssize_t n = ::send(fd_, bytes, std::min(size, sizeof bytes), MSG_NOSIGNAL);
    return n > 0 ? static_cast<std::size_t>(n) : 0;
  }
  std::size_t receive() {
    char bytes[4096];
    const ssize_t n = ::recv(fd_, bytes, sizeof bytes, 0);
    return n > 0 ? static_cast<std::size_t>(n) : 0;
  }
  [[nodiscard]] int unacknowledged() const {
    int bytes = -1;
    VTR_ASSERT(::ioctl(fd_, TIOCOUTQ, &bytes) == 0);
    return bytes;
  }
  [[nodiscard]] unsigned sent_again() const {
    tcp_info info{};
    socklen_t size = sizeof info;
    VTR_ASSERT(::getsockopt(fd_, IPPROTO_TCP, TCP_INFO, &info, &size) == 0);
    return info.tcpi_total_retrans;
  }
  [[nodiscard]] bool ended() const {
    pollfd p{fd_, POLLIN, 0};
    return ::poll(&p, 1, 0) > 0 && (p.revents & (POLLERR | POLLHUP)) != 0;
  }

private:
  int fd_;
};

// The native stack on the TAP, and a connection from it to a socket of Linux's whose
// receive buffer is the smallest that Linux gives.
struct world {
  world() {
    VTR_ASSERT(ring.init().has_value());
    auto opened = uring::tap_device::open(ring, "vtrtap0", native_mac);
    VTR_ASSERT(opened.has_value());
    tap = std::move(*opened);
    net::attach_device(stack, tap);
    ex.spawn(net::receive_loop(stack, tap, frames_in, stop.token()));
  }
  ~world() {
    native.close();
    stop.request_cancel();
    exec::drain(ex, ring, stack);
  }

  static net::stack_config config() {
    net::stack_config c{.secret = {0x1234, 0x5678}}; // a test's: known to everybody
    c.mac = native_mac;
    c.ip = {.address = native_ip, .prefix_length = 24};
    c.tcp_rx_buffer = c.tcp_tx_buffer = buffer;
    return c;
  }

  task<void> connect() {
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(linux_ip.value);
    linux_socket listener(::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    const int least = 1;
    VTR_ASSERT(::setsockopt(listener.get(), SOL_SOCKET, SO_RCVBUF, &least, sizeof least) == 0);
    socklen_t size = sizeof at;
    VTR_ASSERT(::bind(listener.get(), reinterpret_cast<sockaddr*>(&at), sizeof at) == 0);
    VTR_ASSERT(::listen(listener.get(), 1) == 0);
    VTR_ASSERT(::getsockname(listener.get(), reinterpret_cast<sockaddr*>(&at), &size) == 0);
    auto dialed = co_await stack.tcp_connect({linux_ip, ntohs(at.sin_port)});
    VTR_ASSERT(dialed.has_value());
    native = std::move(*dialed);
    int fd = -1;
    for (int i = 0; i < 500 && fd < 0; ++i) {
      fd = ::accept4(listener.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
      if (fd < 0)
        (void)co_await ex.sleep_for(milliseconds(2));
    }
    theirs = linux_socket(fd);
    const int one = 1;
    VTR_ASSERT(::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one) == 0);
  }

  // Writes `size` bytes to Linux, which waits for the room that its reader makes.
  task<void> native_sends(std::size_t size) {
    while (size != 0) {
      lease bytes = memory.try_acquire();
      const std::size_t piece = std::min<std::size_t>(size, 1000);
      std::memset(bytes.append(static_cast<std::uint32_t>(piece)).data(), 'x', piece);
      const auto done = co_await io::write_all(native, std::move(bytes));
      VTR_ASSERT(done.status.has_value());
      size -= piece;
    }
  }
  task<void> native_reads(std::size_t size, std::size_t* got) {
    while (*got < size) {
      const auto done = co_await native.read(memory.try_acquire());
      VTR_ASSERT(done.status.has_value() && *done.status != 0);
      *got += *done.status;
    }
  }
  // Waits for `holds()`, `within` at most.
  template <class Condition>
  task<bool> until(Condition holds, duration within = seconds(5)) {
    const instant end = ex.now() + within;
    while (!holds()) {
      if (ex.now() > end)
        co_return false;
      (void)co_await ex.sleep_for(milliseconds(2));
    }
    co_return true;
  }

  void run(task<void> work) { exec::run(ex, std::move(work), ring, stack); }

  uring::ring ring;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 128> frames_out, frames_in;
  fixed_buffer_pool<4096, 16> memory;
  net::tcp_buffer_pools<> tcp_memory{buffer, buffer};
  net::protocol_stack<net::stack_protocols{}> stack{
      config(), net::stack_limits{}, time::clock_ref(clock), frames_out, tcp_memory.pools()};
  uring::tap_device tap;
  io::cancel_source stop;
  net::tcp_stream native;
  linux_socket theirs{::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)};
};

constexpr int pieces = 40;
constexpr std::size_t piece = 300, upload = 40'000;
constexpr duration between = milliseconds(100);

// The native end's upload stands before Linux's shut window, and Linux answers it.
task<void> linux_reads_nothing(world& w) {
  co_await w.connect();
  std::size_t answered = 0;
  const auto answers = [](world& on, std::size_t* got) -> task<void> {
    (void)co_await on.ex.sleep_for(seconds(1)); // the window has been shut, and asked once
    REQUIRE(on.native.send_wait().has_value());
    CHECK(on.native.send_wait()->what == net::tcp_wait::on::peer_window);
    const unsigned before = on.theirs.sent_again();
    for (int i = 0; i < pieces; ++i) {
      CHECK_EQ(on.theirs.send(piece), piece);
      (void)co_await on.ex.sleep_for(between);
    }
    const bool heard =
        co_await on.until([&] { return on.theirs.unacknowledged() == 0; }, seconds(1));
    CHECK(heard);
    CHECK_EQ(on.theirs.sent_again(), before);
    CHECK_EQ(*got, pieces * piece);
    CHECK(on.native.send_wait()->what ==
          net::tcp_wait::on::peer_window); // it was shut all the while
    std::size_t taken = 0;
    const bool whole = co_await on.until(
        [&] {
          while (const std::size_t n = on.theirs.receive())
            taken += n;
          return taken == upload;
        },
        seconds(20));
    CHECK(whole);
  };
  co_await when_all(w.native_sends(upload), w.native_reads(pieces * piece, &answered),
                    answers(w, &answered));
}

// Linux's upload stands before the native end's shut window, which answers it.
task<void> native_reads_nothing(world& w) {
  co_await w.connect();
  std::size_t given = 0;
  while (const std::size_t n = w.theirs.send(4096)) // until Linux's own buffer is full
    given += n;
  (void)co_await w.ex.sleep_for(seconds(1)); // the window has been shut, and asked about
  CHECK(w.theirs.unacknowledged() > 0);
  const auto before = w.stack.stats().tcp_retransmissions;
  std::size_t answered = 0;
  for (int i = 0; i < pieces; ++i) {
    co_await w.native_sends(piece);
    (void)co_await w.ex.sleep_for(between);
    answered += w.theirs.receive();
  }
  const auto marks = w.native.send_marks();
  REQUIRE(marks.has_value());
  CHECK_EQ(marks->acknowledged, marks->written);
  CHECK_EQ(w.stack.stats().tcp_retransmissions, before);
  CHECK_EQ(answered, pieces * piece);
  CHECK(w.theirs.unacknowledged() > 0); // it was shut all the while
  std::size_t taken = 0;
  co_await w.native_reads(given, &taken);
  CHECK_EQ(taken, given);
}

// The native end gives up while its upload stands: Linux's program hears of it at once.
task<void> native_resets(world& w) {
  co_await w.connect();
  const auto stands = [](world& on) -> task<void> {
    try {
      co_await on.native_sends(upload);
    } catch (const vtr::failure&) { // the abort below
    }
  };
  w.ex.spawn(stands(w));
  (void)co_await w.ex.sleep_for(seconds(1));
  REQUIRE(w.native.send_wait().has_value());
  CHECK(w.native.send_wait()->what == net::tcp_wait::on::peer_window);
  CHECK(!w.theirs.ended());
  w.native.abort();
  const bool heard = co_await w.until([&] { return w.theirs.ended(); }, seconds(1));
  CHECK(heard);
}
} // namespace

TEST_CASE("tcp with Linux: answers are acknowledged while Linux reads nothing of the upload") {
  world w;
  w.run(linux_reads_nothing(w));
}

TEST_CASE("tcp with Linux: answers are acknowledged while the native end reads no upload") {
  world w;
  w.run(native_reads_nothing(w));
}

TEST_CASE("tcp with Linux: a reset arrives while Linux reads nothing of the upload") {
  world w;
  w.run(native_resets(w));
}
