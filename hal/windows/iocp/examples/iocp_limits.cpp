// The order desk again, among tills that do not behave: one says nothing, one hangs up, one
// breaks off and one talks without end. Each gets a fifth of a second and one buffer. At the
// end the desk closes while a till is still there.
#include <algorithm>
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

// Whether all of it was sent.
vtr::task<bool> say(iocp::tcp_stream& to, vtr::lease buffer, std::string_view text,
                    io::cancel_token stop = {}) {
  buffer.clear();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  auto sent =
      co_await to.write(std::move(buffer), stop, io::write_option::flush_and_shutdown_write);
  co_return sent.status.has_value();
}

struct desk {
  vtr::exec::executor& loop;
  iocp::tcp_listener door;
  std::uint32_t most_tills = 2;
  io::cancel_source closing{};
  vtr::paged_buffer_pool<> buffers{256};
  std::uint32_t tills = 0; // here now
  int ended = 0;

  // guide: limit
  // Serves one till, and says how it ended.
  vtr::task<const char*> talk(iocp::tcp_stream& till) {
    io::linked_cancel_source stop(closing.token()); // when the desk closes, or
    vtr::exec::executor::deadline patience(loop, stop.source(),
                                           loop.now() + vtr::time::milliseconds(200));
    vtr::lease order = buffers.try_acquire();
    if (!order)
      co_return "out of memory";
    for (;;) {
      if (order.spare().empty())
        co_return "its order is too long";
      auto got = co_await till.read(std::move(order), stop.token());
      order = std::move(got.buffer);
      if (!got.status) {
        if (patience.expired())
          co_return "too slow";
        co_return closing.requested() ? "sent home, the desk closes" : "out of memory";
      }
      if (*got.status == 0) // it has said all
        break;
    }
    if (order.size() == 0)
      co_return "it hung up";
    const bool sent = co_await say(till, std::move(order), "coming", stop.token());
    co_return sent ? "served" : "it does not take its receipt";
  }

  vtr::task<void> serve(iocp::tcp_stream till) {
    const char* how = nullptr;
    try {
      how = co_await talk(till);
    } catch (const vtr::connection_failure&) { // a reset, or a write after one
      how = "it broke off";
    } catch (const std::exception&) {
      how = "something went wrong here";
    }
    std::printf("%s\n", how);
    --tills;
    ++ended;
  }

  // The doorman's admit.
  bool let_in(iocp::tcp_stream& till) noexcept {
    if (tills == most_tills) {
      std::puts("one too many");
      return false;
    }
    ++tills;
    try {
      if (loop.spawn(serve(std::move(till))))
        return true;
    } catch (const vtr::out_of_space&) { // no memory for serve's coroutine
    }
    --tills;
    return false;
  }

  // Lets nobody in any more, and sends home who is there.
  void close() {
    door.close();
    closing.request_cancel();
  }
  // guide: end

  io::accept_gate gate{}; // the accept loop's
  std::uint64_t accept_errors = 0;
};

// What io::accept_loop asks the desk.
struct doorman {
  desk& at;
  bool admit(iocp::tcp_stream& till, io::cancel_token) noexcept { return at.let_in(till); }
  vtr::time::duration backoff() const noexcept { return vtr::time::milliseconds(100); }
  std::uint64_t active() const noexcept { return at.tills; }
  std::uint64_t& accept_errors() noexcept { return at.accept_errors; }
  io::accept_gate& gate() noexcept { return at.gate; }
};

struct visits {
  iocp::port& port;
  desk& at;

  // guide: come
  vtr::task<iocp::tcp_stream> come() {
    auto stream = co_await iocp::connect(port, at.door.local_endpoint());
    if (!stream)
      io::raise_failure(stream.error());
    co_return std::move(*stream);
  }
  // guide: end
  vtr::task<void> until_served(int ended) {
    while (at.ended < ended)
      (void)co_await at.loop.sleep_for(vtr::time::milliseconds(1));
  }
  vtr::task<void> until_in(std::uint32_t tills) {
    while (at.tills < tills)
      (void)co_await at.loop.sleep_for(vtr::time::milliseconds(1));
  }

  vtr::task<void> all() {
    {
      auto friendly = co_await come();
      (void)co_await say(friendly, at.buffers.try_acquire(), "soup");
      co_await until_served(1);
    }
    {
      auto silent = co_await come();
      co_await until_served(2);
    }
    {
      auto quitter = co_await come();
      quitter.close();
      co_await until_served(3);
    }
    {
      auto broken = co_await come();
      co_await until_in(1);
      broken.abort();
      co_await until_served(4);
    }
    {
      auto talker = co_await come();
      vtr::lease much = at.buffers.try_acquire();
      std::ranges::fill(much.append(much.tailroom()), std::byte{'a'});
      (void)co_await talker.write(std::move(much));
      co_await until_served(5);
    }
    auto first = co_await come();
    auto second = co_await come();
    co_await until_in(2);
    auto third = co_await come();
    // The desk closes the third one's connection, which ends the read.
    (void)co_await third.read(at.buffers.try_acquire());
    at.close();
    co_await until_served(7);
  }
};

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  desk d{loop, iocp::tcp_listener::listen(port, {this_machine, 0})};
  visits v{port, d};
  loop.spawn(io::accept_loop(d.door, loop, doorman{d}, {}));
  vtr::exec::run(loop, v.all(), port);
  vtr::exec::drain(loop, port);
}
