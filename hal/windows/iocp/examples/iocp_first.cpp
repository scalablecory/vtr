// The order desk of a restaurant. A till connects, sends an order and gets a receipt. The
// desk serves all tills at once, on one thread. Two tills are in this program too, so that it
// runs alone.
#include <cstdio>
#include <cstring>
#include <exception>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

constexpr io::ipv4_address this_machine = io::ipv4_address::from_octets(127, 0, 0, 1);

std::string_view text_of(const vtr::lease& buffer) {
  return {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
}

// Sends the text, and that nothing comes after it.
vtr::task<void> say(iocp::tcp_stream& to, vtr::lease buffer, std::string_view text) {
  buffer.clear();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await to.write(std::move(buffer), {}, io::write_option::flush_and_shutdown_write);
}

// What the other end says until it has said all, or until the buffer is full.
vtr::task<vtr::lease> hear(iocp::tcp_stream& from, vtr::lease buffer) {
  while (!buffer.spare().empty()) {
    auto got = co_await from.read(std::move(buffer));
    buffer = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      break;
  }
  co_return buffer;
}

struct desk {
  vtr::exec::executor& loop;
  iocp::tcp_listener door;
  vtr::paged_buffer_pool<> buffers{2048};
  int orders = 0;
  io::accept_gate gate{}; // the accept loop's
  std::uint64_t accept_errors = 0;

  vtr::task<void> serve(iocp::tcp_stream till) {
    try {
      vtr::lease buffer = buffers.try_acquire();
      if (!buffer)
        co_return; // out of memory: this till has to come again
      vtr::lease order = co_await hear(till, std::move(buffer));
      char receipt[64];
      const int length = std::snprintf(receipt, sizeof receipt, "number %d, %u letters", ++orders,
                                       static_cast<unsigned>(order.size()));
      co_await say(till, std::move(order), {receipt, static_cast<std::size_t>(length)});
    } catch (const std::exception& e) { // this till is gone, and the others stay
      std::printf("a till: %s\n", e.what());
    }
  }
};

// What io::accept_loop asks the desk.
struct doorman {
  desk& at;
  // Takes the till in, or says no, and then the loop closes its connection.
  bool admit(iocp::tcp_stream& till, io::cancel_token) noexcept {
    try {
      return at.loop.spawn(at.serve(std::move(till)));
    } catch (const vtr::out_of_space&) { // no memory for serve's coroutine
      return false;
    }
  }
  // For the times when Windows has no socket for the next till: how long to wait.
  vtr::time::duration backoff() const noexcept { return vtr::time::milliseconds(100); }
  std::uint64_t active() const noexcept { return 0; } // 0: we do not count, so always wait
  std::uint64_t& accept_errors() noexcept { return at.accept_errors; }
  io::accept_gate& gate() noexcept { return at.gate; }
};

vtr::task<void> order(iocp::port& port, io::ipv4_endpoint at, vtr::buffer_pool& buffers,
                      const char* dish) {
  auto stream = co_await iocp::connect(port, at);
  if (!stream)
    co_return;
  co_await say(*stream, buffers.try_acquire(), dish);
  const vtr::lease receipt = co_await hear(*stream, buffers.try_acquire());
  const std::string_view text = text_of(receipt);
  std::printf("%s: %.*s\n", dish, static_cast<int>(text.size()), text.data());
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};

  desk d{loop, iocp::tcp_listener::listen(port, {this_machine, 0})}; // 0: any free port
  loop.spawn(io::accept_loop(d.door, loop, doorman{d}, {}));         // until the door is closed
  vtr::exec::run(loop, order(port, d.door.local_endpoint(), d.buffers, "soup"), port);
  vtr::exec::run(loop, order(port, d.door.local_endpoint(), d.buffers, "dumplings"), port);

  d.door.close();
  vtr::exec::drain(loop, port); // until every spawned task has ended
  std::printf("orders: %d\n", d.orders);
}
