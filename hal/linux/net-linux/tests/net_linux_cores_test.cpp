// A program on every core of this system (vtr/net/system_cores.hpp), with real threads, over the
// loopback interface. Who gets a connection, step by step: network_testing_cores_test.cpp.
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <numeric>
#include <optional>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/testing/shared_port_contract.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace {

using namespace vtr;
using namespace vtr::literals;

constexpr std::size_t cores = 4;
const io::ipv6_endpoint any_port{
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 0};

// A client's socket, blocking, which waits two seconds at most.
class client {
public:
  explicit client(std::uint16_t port)
      : client(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), port) {}
  client(int with, std::uint16_t port) : fd_(with) {
    ::sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = ::htons(port);
    to.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    const ::timeval most{.tv_sec = 2, .tv_usec = 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &most, sizeof most);
    connected_ = ::connect(fd_, reinterpret_cast<const ::sockaddr*>(&to), sizeof to) == 0;
  }
  client(client&& other) noexcept
      : fd_(std::exchange(other.fd_, -1)), connected_(other.connected_) {}
  client& operator=(client&&) = delete;
  ~client() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  // The byte that the server sends first: its core. -1 when none came.
  int core() {
    char first = 0;
    return connected_ && ::recv(fd_, &first, 1, 0) == 1 ? first : -1;
  }

  void ask_for_work() { CHECK_EQ(::send(fd_, "w", 1, 0), 1); }

private:
  int fd_;
  bool connected_ = false;
};

// The work that a client asks for: its core does nothing else until `done`, for 5 s at most.
std::atomic<bool> at_work = false;
std::atomic<bool> done = false;
void work() {
  at_work = true;
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!done && std::chrono::steady_clock::now() < until)
    std::this_thread::yield();
  at_work = false;
}

// Says on which core it is, and stays until the client goes.
task<void> greet(net::core_network::stream_type stream, char core) {
  std::array<std::byte, 1> room{static_cast<std::byte>(core)};
  lease out = lease::borrow(room);
  out.set_region(0, 1);
  const auto sent = co_await stream.write(std::move(out));
  if (!sent.status)
    co_return;
  std::array<std::byte, 16> in{};
  const auto got = co_await stream.read(lease::borrow(in));
  if (got.status && *got.status != 0)
    work();
}
task<void> greet_all(net::core_network& net, std::atomic<std::uint16_t>& port,
                     std::atomic<int>& accepting) {
  auto listener = net.listen(any_port);
  port = listener.local_endpoint().port();
  const io::cancel_token stop = net.core().stop();
  ++accepting;
  while (!stop.requested())
    if (auto got = co_await listener.accept(stop))
      if (!net.loop().spawn(greet(std::move(*got), static_cast<char>(net.core().index()))))
        co_return;
}

task<void> end_when(net::core_network& net, const std::atomic<bool>& over) {
  while (!over)
    (void)co_await net.loop().sleep_for(1_ms);
  net.core().end_all();
}
// `kill`s this program once all cores wait for it.
task<void> press_when(net::core_network& net, const std::atomic<int>& waiting) {
  while (waiting < static_cast<int>(net.core().count()))
    (void)co_await net.loop().sleep_for(1_ms);
  (void)co_await net.loop().sleep_for(5_ms);
  ::kill(::getpid(), SIGTERM);
}

// Runs `clients(port)` on a thread beside a server on four cores, then ends the server.
void with_a_server(auto clients) {
  std::atomic<std::uint16_t> port = 0;
  std::atomic<int> accepting = 0;
  std::atomic<bool> over = false;
  std::thread beside([&] {
    while (accepting < static_cast<int>(cores))
      std::this_thread::yield();
    clients(port.load());
    over = true;
  });
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& at, auto& ready, const std::atomic<bool>& end) -> task<void> {
        if (net.core().first())
          REQUIRE(net.loop().spawn(end_when(net, end)));
        co_await greet_all(net, at, ready);
      },
      port, accepting, over);
  beside.join();
}

int threads_now() {
  std::ifstream status("/proc/self/status");
  for (std::string word; status >> word;)
    if (word == "Threads:" && status >> word)
      return std::stoi(word);
  return -1;
}

} // namespace

// The system may take the processor from a core that is awake, whose connections then go to
// another as if it computed: so not every try is exact here, as it is in the made-up machine.
TEST_CASE("net-linux cores: 64 connections are 16 for each of four cores, in one of ten tries") {
  if (net::usable_cores() < cores)
    SKIP("fewer than four processors here");
  bool exact = false;
  for (int attempt = 0; attempt < 10 && !exact; ++attempt)
    with_a_server([&](std::uint16_t port) {
      std::vector<client> all;
      std::array<int, cores> had{};
      for (int i = 0; i < 64; ++i)
        all.emplace_back(port);
      for (client& one : all) {
        const int core = one.core();
        REQUIRE(core >= 0);
        ++had[static_cast<std::size_t>(core)];
      }
      std::array<int, cores> even{};
      even.fill(64 / cores);
      exact = had == even;
    });
  CHECK(exact);
}

TEST_CASE("net-linux cores: thousands that come and go are all served") {
  if (net::usable_cores() < cores)
    SKIP("fewer than four processors here");
  with_a_server([](std::uint16_t port) {
    std::array<int, cores> had{};
    int unserved = 0;
    for (int i = 0; i < 3000; ++i) {
      const int core = client(port).core();
      if (core < 0)
        ++unserved;
      else
        ++had[static_cast<std::size_t>(core)];
    }
    CHECK_EQ(unserved, 0);
    CHECK_EQ(std::accumulate(had.begin(), had.end(), 0), 3000);
  });
}

TEST_CASE("net-linux cores: while one core computes the others serve all who come") {
  if (net::usable_cores() < cores)
    SKIP("fewer than four processors here");
  done = false;
  with_a_server([](std::uint16_t port) {
    client busy(port);
    const int computes = busy.core();
    busy.ask_for_work();
    while (!at_work)
      std::this_thread::yield();
    std::vector<client> all;
    for (int i = 0; i < 9; ++i) { // three times as many as the others have before it is its turn
      all.emplace_back(port);
      const int core = all.back().core();
      CHECK(core >= 0 && core != computes);
    }
    CHECK(at_work.load());
    done = true;
  });
}

TEST_CASE("net-linux cores: a stop while clients come ends, and none is left open") {
  if (net::usable_cores() < cores)
    SKIP("fewer than four processors here");
  std::thread late;
  std::atomic<bool> gone = false;
  std::atomic<int> silent = 0;
  with_a_server([&](std::uint16_t port) {
    late = std::thread([&, port] {
      while (!gone) {
        client one(port);
        const auto began = std::chrono::steady_clock::now();
        if (one.core() < 0 && std::chrono::steady_clock::now() - began > std::chrono::seconds(1))
          ++silent; // connected, and neither served nor closed
      }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  });
  gone = true;
  late.join();
  CHECK_EQ(silent.load(), 0);
}

TEST_CASE("net-linux cores: what one core throws ends the others and is thrown by the call") {
  std::string thrown;
  std::atomic<int> stopped = 0;
  try {
    net::run_on_every_core(
        net::at_most{cores},
        [](auto& net, std::atomic<int>& count) -> task<void> {
          if (net.core().index() + 1 == net.core().count())
            throw std::runtime_error("no oven");
          CHECK(co_await net.ctrl_c());
          ++count;
        },
        stopped);
  } catch (const std::runtime_error& e) {
    thrown = e.what();
  }
  CHECK_EQ(thrown, "no oven");
  CHECK_EQ(stopped.load(), static_cast<int>(std::min(cores, net::usable_cores())) - 1);
}

TEST_CASE("net-linux cores: what a core has of its own outlives what its program spawned") {
  struct shop {
    explicit shop(std::atomic<int>& of) : open(of) { ++open; }
    shop(const shop&) = delete;
    shop& operator=(const shop&) = delete;
    ~shop() {
      --open;
      here = false;
    }
    std::atomic<int>& open;
    bool here = true;
  };
  for (const std::size_t most : {std::size_t{1}, cores}) {
    std::atomic<int> open = 0;
    std::atomic<int> seen = 0;
    net::run_on_every_core(
        net::at_most{most},
        [](auto& net, shop& mine, auto& all) -> task<void> {
          REQUIRE(net.loop().spawn(
              [](net::core_network& on, shop& looked_at, std::atomic<int>& into) -> task<void> {
                (void)co_await on.loop().sleep_for(5_ms);
                into += looked_at.here ? 1 : 0;
              }(net, mine, all)));
          co_return;
        },
        net::one_each<shop>(open), seen);
    CHECK_EQ(seen.load(), static_cast<int>(std::min(most, net::usable_cores())));
    CHECK_EQ(open.load(), 0);
  }
}

TEST_CASE("net-linux cores: what the program that throws had spawned hears the stop at once") {
  for (const std::size_t most : {std::size_t{1}, cores}) {
    std::string thrown;
    std::atomic<int> heard = 0;
    const auto began = std::chrono::steady_clock::now();
    try {
      net::run_on_every_core(
          net::at_most{most},
          [](auto& net, auto& all) -> task<void> {
            REQUIRE(net.loop().spawn([](net::core_network& on, auto& count) -> task<void> {
              const io::cancel_token stop = on.core().stop();
              while (!stop.requested())
                (void)co_await on.loop().sleep_for(10_s, stop);
              ++count;
            }(net, all)));
            if (net.core().first())
              throw std::runtime_error("no oven");
            co_return;
          },
          heard);
    } catch (const std::runtime_error& e) {
      thrown = e.what();
    }
    CHECK_EQ(thrown, "no oven");
    CHECK_EQ(heard.load(), static_cast<int>(std::min(most, net::usable_cores())));
    CHECK(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(900));
  }
}

// Nobody counts it, and it ends as its core's network does, which its listener is part of.
TEST_CASE("net-linux cores: a coroutine that was let go may have a listener") {
  CHECK(testing::holds_in_child(
      [] {
        // A server that says nothing, and hangs up once the program has long ended.
        const int door = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        ::sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        ::socklen_t size = sizeof at;
        REQUIRE(::bind(door, reinterpret_cast<const ::sockaddr*>(&at), size) == 0);
        REQUIRE(::listen(door, 8) == 0);
        REQUIRE(::getsockname(door, reinterpret_cast<::sockaddr*>(&at), &size) == 0);
        const std::size_t count = std::min(cores, net::usable_cores());
        std::thread server([door, count] {
          std::vector<int> all;
          for (std::size_t i = 0; i < count; ++i)
            all.push_back(::accept(door, nullptr, nullptr));
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
          for (const int one : all)
            ::close(one);
        });
        std::atomic<int> ended = 0;
        net::run_on_every_core(
            net::at_most{cores},
            [](auto& net, const std::uint16_t& port, auto& all) -> task<void> {
              auto stream = co_await net.connect({any_port.address(), port});
              REQUIRE(stream);
              (void)start_detached([](net::core_network& on, net::core_network::stream_type quiet,
                                      std::atomic<int>& ends) -> task<void> {
                auto listener = on.listen(any_port);
                std::array<std::byte, 16> in{};
                (void)co_await quiet.read(lease::borrow(in));
                ++ends;
              }(net, std::move(*stream), all));
            },
            std::uint16_t{::ntohs(at.sin_port)}, ended);
        server.join();
        return ended == static_cast<int>(count);
      },
      20));
}

// Each of two cores has one visitor at a time. A third waits at the core of the first, and the
// second goes: the least that the third then waits, of eight tries on a machine that may be busy.
TEST_CASE("net-linux cores: a core with a visitor that takes no other leaves them to the rest") {
  if (net::usable_cores() < 2)
    SKIP("one processor here");
  std::atomic<std::uint16_t> port = 0;
  std::atomic<int> accepting = 0;
  std::atomic<bool> over = false;
  double least_ms = 1e9;
  int unserved = 0;
  std::thread beside([&] {
    while (accepting < 2)
      std::this_thread::yield();
    for (int i = 0; i < 8; ++i) {
      client first(port);
      unserved += first.core() < 0 ? 1 : 0;
      auto second = std::make_optional<client>(port);
      unserved += second->core() < 0 ? 1 : 0;
      client third(port);
      const auto began = std::chrono::steady_clock::now();
      second.reset();
      unserved += third.core() < 0 ? 1 : 0;
      const std::chrono::duration<double, std::milli> waited =
          std::chrono::steady_clock::now() - began;
      least_ms = std::min(least_ms, waited.count());
    }
    over = true;
  });
  net::run_on_every_core(
      net::at_most{2},
      [](auto& net, auto& at, auto& ready, const std::atomic<bool>& end) -> task<void> {
        if (net.core().first())
          REQUIRE(net.loop().spawn(end_when(net, end)));
        auto listener = net.listen(any_port);
        at = listener.local_endpoint().port();
        const io::cancel_token stop = net.core().stop();
        ++ready;
        while (!stop.requested())
          if (auto got = co_await listener.accept(stop))
            co_await greet(std::move(*got), static_cast<char>(net.core().index()));
      },
      port, accepting, over);
  beside.join();
  CHECK_EQ(unserved, 0);
  CHECK(least_ms < 10); // a few looks
}

TEST_CASE("net-linux cores: Ctrl-C is heard by every core") {
  std::atomic<int> waiting = 0;
  std::atomic<int> heard = 0;
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, std::atomic<int>& before, std::atomic<int>& after) -> task<void> {
        ++before;
        if (net.core().first())
          REQUIRE(net.loop().spawn(press_when(net, before)));
        if (co_await net.ctrl_c())
          ++after;
      },
      waiting, heard);
  CHECK_EQ(heard.load(), waiting.load());
}

TEST_CASE("net-linux cores: one core alone tells Ctrl-C from the program's own end") {
  for (const bool by_key : {false, true}) {
    std::atomic<int> waiting = 0;
    std::atomic<bool> told = !by_key;
    const std::atomic<bool> pressed = by_key;
    net::run_on_every_core(
        net::at_most{1},
        [](auto& net, std::atomic<int>& before, std::atomic<bool>& key,
           const std::atomic<bool>& press) -> task<void> {
          ++before;
          if (press)
            REQUIRE(net.loop().spawn(press_when(net, before)));
          else
            net.core().end_all();
          CHECK(co_await net.ctrl_c());
          key = net.core().stopped_by_key();
        },
        waiting, told, pressed);
    CHECK_EQ(told.load(), by_key);
  }
}

TEST_CASE("net-linux cores: one core runs on the caller's thread and starts none") {
  const int before = threads_now();
  std::atomic<int> during = 0;
  std::atomic<bool> same = false;
  const std::thread::id me = std::this_thread::get_id();
  net::run_on_every_core(
      net::at_most{1},
      [](auto& net, std::atomic<int>& threads, std::atomic<bool>& callers,
         const std::thread::id& caller) -> task<void> {
        CHECK_EQ(net.core().count(), 1U);
        threads = threads_now();
        callers = std::this_thread::get_id() == caller;
        (void)co_await net.loop().sleep_for(1_ms);
      },
      during, same, me);
  CHECK_EQ(during.load(), before);
  CHECK(same.load());
}

TEST_CASE("net-linux cores: the affinity of the process says how many there are") {
  ::cpu_set_t before;
  REQUIRE(::sched_getaffinity(0, sizeof before, &before) == 0);
  ::cpu_set_t one;
  CPU_ZERO(&one);
  for (int i = 0; i < CPU_SETSIZE; ++i)
    if (CPU_ISSET(i, &before)) {
      CPU_SET(i, &one);
      break;
    }
  REQUIRE(::sched_setaffinity(0, sizeof one, &one) == 0);
  CHECK_EQ(net::usable_cores(), 1U);
  REQUIRE(::sched_setaffinity(0, sizeof before, &before) == 0);
  CHECK(net::usable_cores() <= static_cast<std::size_t>(CPU_COUNT(&before)));
}

TEST_CASE("net-linux cores: when no thread can be started nothing runs, and the call says so") {
  if (::geteuid() == 0)
    SKIP("root has no limit of threads");
  if (net::usable_cores() < 2)
    SKIP("one processor here");
  CHECK(testing::holds_in_child(
      [] {
        const ::rlimit none{.rlim_cur = 0, .rlim_max = 0};
        ::setrlimit(RLIMIT_NPROC, &none);
        std::atomic<int> ran = 0;
        try {
          net::run_on_every_core(
              net::at_most{cores},
              [](auto& /*net*/, std::atomic<int>& count) -> task<void> {
                ++count;
                co_return;
              },
              ran);
        } catch (const out_of_space& e) {
          return e.is(errc::no_space) && ran == 0;
        }
        return false;
      },
      20));
}

TEST_CASE("net-linux cores: with any number of descriptors it runs or says that there are none") {
  CHECK(testing::holds_in_child(
      [] {
        int full = 0;
        bool ran = false;
        for (::rlim_t most = 3; most < 60 && !ran; ++most) {
          const ::rlimit few{.rlim_cur = most, .rlim_max = 60};
          ::setrlimit(RLIMIT_NOFILE, &few);
          try {
            net::run_on_every_core(net::at_most{cores}, [](auto& net) -> task<void> {
              if (net.core().first())
                net.core().end_all();
              CHECK(co_await net.ctrl_c());
            });
            ran = true;
          } catch (const out_of_space&) {
            ++full;
          }
        }
        return ran && full > 3;
      },
      40));
}

TEST_CASE("net-linux cores: who comes while there is no descriptor is served once there is one") {
  CHECK(testing::holds_in_child(
      [] {
        std::atomic<std::uint16_t> port = 0;
        std::atomic<bool> over = false;
        std::atomic<int> accepting = 0;
        std::atomic<int> failures = 0;
        int told = 0;
        double busy_ms = 0;
        bool served = false;
        std::thread beside([&] {
          while (accepting < static_cast<int>(std::min(cores, net::usable_cores())))
            std::this_thread::yield();
          const int early = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
          const int top = ::dup(early);
          ::close(top);
          ::rlimit before{};
          ::getrlimit(RLIMIT_NOFILE, &before);
          const ::rlimit none{.rlim_cur = static_cast<::rlim_t>(top), .rlim_max = before.rlim_max};
          ::setrlimit(RLIMIT_NOFILE, &none);
          const auto used = [] {
            ::rusage now{};
            ::getrusage(RUSAGE_SELF, &now);
            return static_cast<double>(now.ru_utime.tv_sec + now.ru_stime.tv_sec) * 1e3 +
                   static_cast<double>(now.ru_utime.tv_usec + now.ru_stime.tv_usec) / 1e3;
          };
          const double at_first = used();
          client waits(early, port);
          std::this_thread::sleep_for(std::chrono::milliseconds(350));
          busy_ms = used() - at_first;
          told = failures;
          ::setrlimit(RLIMIT_NOFILE, &before);
          served = waits.core() >= 0 && client(port).core() >= 0;
          over = true;
        });
        net::run_on_every_core(
            net::at_most{cores},
            [](auto& net, auto& at, auto& ready, auto& count,
               const std::atomic<bool>& end) -> task<void> {
              if (net.core().first())
                REQUIRE(net.loop().spawn(end_when(net, end)));
              auto listener = net.listen(any_port);
              at = listener.local_endpoint().port();
              const io::cancel_token stop = net.core().stop();
              ++ready;
              while (!stop.requested()) {
                auto got = co_await listener.accept(stop);
                if (got)
                  REQUIRE(net.loop().spawn(greet(std::move(*got), 1)));
                else
                  count += got.error() == io::error::no_descriptors ? 1 : 0;
              }
            },
            port, accepting, failures, over);
        beside.join();
        // A try each tenth of a second, and one core hears of each.
        const bool holds = served && told >= 2 && told <= 8 && busy_ms < 175;
        if (!holds)
          std::fprintf(stderr, "served %d, told %d times, busy for %.1f ms\n", served, told,
                       busy_ms);
        return holds;
      },
      20));
}

TEST_CASE("net-linux cores: a connection that no core took is closed") {
  std::array<int, 2> ends{-1, -1};
  REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) == 0);
  net::detail::linux_cores::drop({ends[0]});
  char none = 0;
  CHECK_EQ(::recv(ends[1], &none, 1, MSG_DONTWAIT), 0);
  ::close(ends[1]);
}

TEST_CASE("net-linux cores: what is written to an accepted connection goes at once") {
  net::detail::linux_cores::door door(any_port);
  const client one(door.local_endpoint().port());
  const auto got = door.accept();
  REQUIRE(got.has_value());
  int on = 0;
  socklen_t size = sizeof on;
  CHECK(::getsockopt(got->fd, IPPROTO_TCP, TCP_NODELAY, &on, &size) == 0 && on != 0);
  net::detail::linux_cores::drop(*got);
}

TEST_CASE("net-linux cores: the lines for the person at the console") {
  const auto [aborted, text] = testing::panics_with([] {
    net::detail::linux_cores::tell_still_runs(3);
    net::detail::linux_cores::tell_dropped(1, {io::ipv6_address::any(), 8080});
    net::detail::linux_cores::tell_dropped(2, {io::ipv6_address::any(), 8081});
  });
  CHECK(!aborted);
  CHECK(text.find("core 3 still runs, 5 s after the stop") != std::string::npos);
  CHECK(text.find("1 connection to port 8080 closed unanswered") != std::string::npos);
  CHECK(text.find("2 connections to port 8081 closed unanswered") != std::string::npos);
}

TEST_CASE("net-linux cores: a UDP port of all cores passes the contract suite") {
  if (net::usable_cores() < 2)
    SKIP("one processor here");
  const auto run = [](auto program, auto& shared) {
    net::run_on_every_core(net::at_most{cores}, program, shared);
  };
  for (const char* const name : net::testing::shared_port_case_names) {
    const auto report = net::testing::run_shared_port_case(run, name);
    if (!report.ok())
      std::printf("%s: %s: %s (%s %u)\n", name, report.expr, report.what, report.domain,
                  report.detail);
    CHECK(report.ok());
  }
}

TEST_CASE("net-linux cores: no cores at all is an invalid argument") {
  bool refused = false;
  try {
    net::run_on_every_core(net::at_most{0}, [](auto&) -> task<void> { return {}; });
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}
