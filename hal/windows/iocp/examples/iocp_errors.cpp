// What the common failures say, and how long a connection to nobody takes, with a time limit
// and without.
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

constexpr io::ipv4_address this_machine = io::ipv4_address::from_octets(127, 0, 0, 1);

void try_to_listen(iocp::port& port, io::ipv4_endpoint at, const char* what) {
  try {
    const auto door = iocp::tcp_listener::listen(port, at);
    std::printf("%s: it listens\n", what);
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", what, e.what());
  }
}

// guide: connect
// The connection, or none when nobody has answered within `limit`.
vtr::task<io::outcome<iocp::tcp_stream>> connect_within(vtr::exec::executor& loop, iocp::port& port,
                                                        io::ipv4_endpoint to,
                                                        vtr::time::duration limit) {
  io::cancel_source stop;
  const vtr::exec::executor::deadline late(loop, stop, loop.now() + limit);
  co_return co_await iocp::connect(port, to, stop.token());
}
// guide: end

vtr::task<void> to_nobody(vtr::exec::executor& loop, iocp::port& port, io::ipv4_endpoint nobody) {
  const auto start = loop.now();
  const auto seconds = [&] { return static_cast<double>((loop.now() - start).ns) * 1e-9; };
  const auto stream = co_await connect_within(loop, port, nobody, vtr::time::milliseconds(300));
  std::printf("to nobody, for 0.3 s: %s after %.2f s\n", stream ? "connected" : "none", seconds());
  const double before = seconds();
  try {
    const auto other = co_await iocp::connect(port, nobody);
    std::puts(other ? "connected" : "none");
  } catch (const vtr::connection_failure& e) {
    std::printf("to nobody, without a limit: %s after %.2f s\n", e.what(), seconds() - before);
  }
}

vtr::task<void> read_full(iocp::port& port, iocp::tcp_listener& door, vtr::lease buffer) {
  auto stream = co_await iocp::connect(port, door.local_endpoint());
  buffer.append(buffer.tailroom());
  try {
    (void)co_await stream->read(std::move(buffer));
  } catch (const vtr::failure& e) {
    std::printf("a read into a full buffer: %s\n", e.what());
  }
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};
  auto door = iocp::tcp_listener::listen(port, {this_machine, 0});
  // A port that was free a moment ago.
  const auto nobody = iocp::tcp_listener::listen(port, {this_machine, 0}).local_endpoint();

  try_to_listen(port, door.local_endpoint(), "a port in use");
  // An address that no machine has (RFC 5737).
  try_to_listen(port, {io::ipv4_address::from_octets(192, 0, 2, 1), 0}, "not our address");
  vtr::exec::run(loop, read_full(port, door, buffers.try_acquire()), port);
  vtr::exec::run(loop, to_nobody(loop, port, nobody), port);
}
