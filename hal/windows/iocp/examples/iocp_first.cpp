// The order desk of a restaurant. A guest orders with a browser, or with curl, and gets a
// number. The desk serves all guests at once, on one thread.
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

std::string_view text_of(const vtr::lease& buffer) {
  return {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
}

// What the guest says up to an empty line, or until they stop or the buffer is full.
vtr::task<vtr::lease> hear(iocp::tcp_stream& from, vtr::lease buffer) {
  while (!text_of(buffer).contains("\r\n\r\n") && !buffer.spare().empty()) {
    auto got = co_await from.read(std::move(buffer));
    buffer = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      break;
  }
  co_return buffer;
}

// Sends the text, and that nothing comes after it.
vtr::task<void> say(iocp::tcp_stream& to, vtr::lease buffer, std::string_view text) {
  buffer.clear();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await to.write(std::move(buffer), {}, io::write_option::flush_and_shutdown_write);
}

// The soup in "GET /soup HTTP/1.1", or nothing. Half an order is none.
std::string_view dish_in(std::string_view order) {
  if (!order.starts_with("GET /") || !order.contains("\r\n\r\n"))
    return {};
  const auto dish = order.substr(5, order.find(' ', 5) - 5);
  const bool word = dish.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == dish.npos;
  return word && dish.size() <= 30 ? dish : std::string_view{};
}

struct desk {
  vtr::exec::executor& loop;
  vtr::paged_buffer_pool<> buffers{16384}; // for one order each
  int orders = 0;
  io::accept_gate gate{}; // the accept loop's
  std::uint64_t accept_errors = 0;

  vtr::task<void> serve(iocp::tcp_stream guest) {
    try {
      vtr::lease buffer = buffers.try_acquire();
      if (!buffer)
        co_return; // out of memory: this guest has to come again
      buffer = co_await hear(guest, std::move(buffer));

      char answer[128] = "HTTP/1.0 404 Not Found\r\n\r\nOrder like this: /soup\n";
      if (const auto dish = dish_in(text_of(buffer)); !dish.empty())
        std::snprintf(answer, sizeof answer, "HTTP/1.0 200 OK\r\n\r\nYour %.*s is number %d.\n",
                      static_cast<int>(dish.size()), dish.data(), ++orders);
      co_await say(guest, std::move(buffer), answer);
    } catch (const std::exception& e) { // this guest is gone, and the others stay
      std::printf("a guest: %s\n", e.what());
    }
  }
};

// What io::accept_loop asks the desk.
struct doorman {
  desk& at;
  // Takes the guest in, or says no, and then the loop closes its connection.
  bool admit(iocp::tcp_stream& guest, io::cancel_token) noexcept {
    try {
      return at.loop.spawn(at.serve(std::move(guest)));
    } catch (const vtr::out_of_space&) { // no memory for serve's coroutine
      return false;
    }
  }
  // For the times when Windows has no socket for the next guest: how long to wait.
  vtr::time::duration backoff() const noexcept { return vtr::time::milliseconds(100); }
  std::uint64_t active() const noexcept { return 0; } // 0: we do not count, so always wait
  std::uint64_t& accept_errors() noexcept { return at.accept_errors; }
  io::accept_gate& gate() noexcept { return at.gate; }
};

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};

  const auto this_machine = io::ipv4_address::from_octets(127, 0, 0, 1);
  auto door = iocp::tcp_listener::listen(port, {this_machine, 0}); // 0: any free port
  std::printf("order at http://127.0.0.1:%u/soup\n", unsigned{door.local_endpoint().port()});
  std::fflush(stdout);

  desk d{loop};
  vtr::exec::run(loop, io::accept_loop(door, loop, doorman{d}, {}), port); // until Ctrl+C
}
