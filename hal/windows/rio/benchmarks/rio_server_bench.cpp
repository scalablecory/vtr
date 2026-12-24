// What a UDP server's thread costs at a given rate: processor cycles for each datagram that it
// receives, and for each that it receives and answers, with blocking calls, iocp's socket and
// rio's, each of these with 1 coroutine and with 32. Another thread sends bursts of 32 datagrams of
// 1,200 bytes at an even pace, so the server sleeps between them, as a real one does. Its cycles
// are the server thread's own, by QueryThreadCycleTime: what Windows does for it on other threads
// is not in them, and the sender's are printed beside them to show whether work has only moved
// there.
//
//   rio_server_bench [--quick] [--seconds S]
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>

#include "blocking_udp.hpp"

using namespace vtr;
using rio::benchmarks::blocking_udp;

namespace {
constexpr io::ipv4_endpoint loopback{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int datagram_bytes = 1200;
constexpr unsigned burst = 32;
constexpr unsigned depth = 512; // rio's receives

void require(bool ok) {
  if (!ok)
    __builtin_trap();
}

std::uint64_t cycles() {
  ULONG64 now = 0;
  require(::QueryThreadCycleTime(::GetCurrentThread(), &now) != FALSE);
  return now;
}

struct counts {
  std::uint64_t served = 0;
  std::uint64_t cycles = 0;
};

// The servers under one face: run() serves until `over` is set and nothing more comes.
class blocking_server {
public:
  explicit blocking_server(bool answers) : answers_(answers) {}
  iocp::socket_address address() const { return socket_.address(); }
  std::uint64_t run(const std::atomic<bool>& over) {
    std::uint64_t served = 0;
    std::vector<char> room(2048);
    iocp::socket_address from;
    for (;;) {
      const int got = socket_.receive(room.data(), static_cast<int>(room.size()), from);
      if (got == datagram_bytes) {
        ++served;
        if (answers_)
          require(socket_.send(room.data(), got, from));
      } else if (over.load()) {
        return served;
      }
    }
  }

private:
  iocp::port winsock_; // starts Winsock
  blocking_udp socket_{50};
  bool answers_;
};

// `workers` coroutines serve and take turns. iocp's socket gives Windows a receive for each
// of them; rio's has its receives with Windows already, and sends in batches only what
// several coroutines send in one turn of the loop.
template <class Socket, unsigned workers>
class coroutine_server {
public:
  explicit coroutine_server(bool answers) : answers_(answers) {
    if constexpr (std::is_same_v<Socket, rio::udp_socket>) {
      socket_ = Socket::bind(on_, loopback,
                             {.receives = depth,
                              .receive_size = datagram_bytes,
                              .sends = workers,
                              .send_size = datagram_bytes});
    } else {
      socket_ = Socket::bind(port_, loopback);
      rio::benchmarks::set_option(static_cast<::SOCKET>(socket_.socket()), SOL_SOCKET, SO_RCVBUF,
                                  rio::benchmarks::receive_room);
    }
  }
  iocp::socket_address address() const { return iocp::to_native(socket_.local_endpoint()); }
  std::uint64_t run(const std::atomic<bool>& over) {
    io::cancel_source stop;
    for (unsigned i = 0; i < workers; ++i) {
      ++running_;
      start_detached(serve(stop.token()));
    }
    for (std::uint64_t before = 0; !over.load() || served_ != before;) {
      before = served_;
      port_.wait(clock_.now() + time::milliseconds(50));
    }
    stop.request_cancel();
    while (running_ != 0)
      port_.wait(time::instant::max());
    return served_;
  }

private:
  task<void> serve(io::cancel_token stop) {
    for (;;) {
      auto got = co_await socket_.receive_from(pool_.try_acquire(), stop);
      if (!got.status)
        break;
      ++served_;
      if (answers_)
        require((co_await socket_.send_to(std::move(got.buffer), got.status->source))
                    .status.has_value());
    }
    --running_;
  }

  iocp::port port_;
  iocp::monotonic_clock clock_;
  rio::engine on_{port_, {.buffer_size = 0, .close_wait = time::seconds(1)}};
  fixed_buffer_pool<2048, workers> pool_;
  Socket socket_;
  std::uint64_t served_ = 0;
  unsigned running_ = 0;
  bool answers_;
};

// Sends `bursts` bursts, one each `period`; reads the answers between them, if there are any.
std::uint64_t send(const iocp::socket_address& to, std::uint64_t bursts, time::duration period,
                   bool answered) {
  blocking_udp from{50};
  blocking_udp cut{50};
  cut.cut_sends(datagram_bytes);
  const std::vector<char> out(std::size_t{burst} * datagram_bytes);
  const iocp::monotonic_clock clock;
  auto next = clock.now();
  std::uint64_t spent = 0;
  for (std::uint64_t i = 0; i < bursts; ++i) {
    const std::uint64_t start = cycles();
    // Answers go to a socket whose buffer fills up, and Windows drops the rest there: reading
    // them would cost the time in which the next burst is due.
    require((answered ? from : cut).send(out.data(), answered ? datagram_bytes : 38'400, to));
    for (unsigned k = 1; answered && k < burst; ++k)
      require(from.send(out.data(), datagram_bytes, to));
    spent += cycles() - start;
    next = next + period;
    while (clock.now() < next)
      YieldProcessor();
  }
  return spent;
}

template <class Server>
void measure(const char* name, bool answers, std::uint64_t rate, double seconds) {
  const auto server = std::make_unique<Server>(answers);
  const auto to = server->address();
  const auto bursts = static_cast<std::uint64_t>(seconds * static_cast<double>(rate) / burst);
  std::atomic<bool> over = false;
  std::uint64_t sender = 0;
  std::thread other([&] {
    sender = send(to, bursts, time::nanoseconds(1'000'000'000LL * burst / rate), answers);
    over = true;
  });
  counts all;
  const std::uint64_t start = cycles();
  all.served = server->run(over);
  all.cycles = cycles() - start;
  other.join();
  const std::uint64_t sent = bursts * burst;
  std::printf("%-9s %-20s %7llu/s %8.0f cycles, sender %8.0f, lost %.2f%%\n", name,
              answers ? "receives and answers" : "receives", static_cast<unsigned long long>(rate),
              all.served == 0 ? 0.0
                              : static_cast<double>(all.cycles) / static_cast<double>(all.served),
              static_cast<double>(sender) / static_cast<double>(sent),
              100.0 * static_cast<double>(sent - all.served) / static_cast<double>(sent));
}
} // namespace

int main(int argc, char** argv) {
  double seconds = 1;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--quick") == 0)
      seconds = 0.02;
    else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
      seconds = std::atof(argv[++i]);
  }
  for (const bool answers : {false, true})
    for (const std::uint64_t rate : {std::uint64_t{20'000}, std::uint64_t{100'000}}) {
      measure<blocking_server>("blocking", answers, rate, seconds);
      measure<coroutine_server<iocp::udp_socket, 1>>("iocp, 1", answers, rate, seconds);
      measure<coroutine_server<iocp::udp_socket, burst>>("iocp, 32", answers, rate, seconds);
      measure<coroutine_server<rio::udp_socket, 1>>("rio, 1", answers, rate, seconds);
      measure<coroutine_server<rio::udp_socket, burst>>("rio, 32", answers, rate, seconds);
    }
}
