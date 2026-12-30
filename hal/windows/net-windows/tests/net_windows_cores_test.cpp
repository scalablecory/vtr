// A program on every core of this Windows system (vtr/net/system_cores.hpp), with real threads,
// over the loopback interface. Who gets a connection, step by step:
// network_testing_cores_test.cpp; the same on Linux: net_linux_cores_test.cpp. This program lets
// itself have four of the computer's processors, so that it leaves the others to whoever works
// there.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/testing/shared_port_contract.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

namespace {

using namespace vtr;
using namespace vtr::literals;

constexpr DWORD_PTR processors = 0xF; // the first four
constexpr std::size_t cores = 4;
const io::ipv6_endpoint any_port{
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 0};

// Before any case: the first four processors, and Winsock for the clients.
const bool ready = [] {
  ::WSADATA data;
  return ::SetProcessAffinityMask(::GetCurrentProcess(), processors) != 0 &&
         ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
}();
bool enough() { return ready && net::usable_cores() == cores; }

// A client's socket, blocking, which waits two seconds at most. It ends with a reset. Closed in
// the usual way, before the server's end, each would keep one of the computer's 16,384 ports for
// outgoing connections for two minutes more: this program has thousands of clients, and when no
// port is left, no program of the computer reaches anybody (error 10048).
class client {
public:
  explicit client(std::uint16_t port) : socket_(::socket(AF_INET, SOCK_STREAM, 0)) {
    ::sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = ::htons(port);
    to.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    const DWORD most = 2000;
    ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&most),
                 sizeof most);
    const ::linger reset{.l_onoff = 1, .l_linger = 0};
    ::setsockopt(socket_, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&reset),
                 sizeof reset);
    connected_ = ::connect(socket_, reinterpret_cast<const ::sockaddr*>(&to), sizeof to) == 0;
    if (!connected_)
      why_ = "connect: error " + std::to_string(::WSAGetLastError()); // 10048: no port is free
    // Once the server has gone, its port can be given to this very socket, which TCP then
    // connects to itself: a connection on which nobody ever says a word.
    ::sockaddr_in mine{};
    int size = sizeof mine;
    if (connected_ && ::getsockname(socket_, reinterpret_cast<::sockaddr*>(&mine), &size) == 0 &&
        mine.sin_port == to.sin_port) {
      connected_ = false;
      why_ = "connected to itself";
    }
  }
  client(client&& other) noexcept
      : socket_(std::exchange(other.socket_, INVALID_SOCKET)), connected_(other.connected_),
        why_(std::move(other.why_)) {}
  client& operator=(client&&) = delete;
  ~client() {
    if (socket_ != INVALID_SOCKET)
      ::closesocket(socket_);
  }
  // The byte that the server sends first: its core. -1 when none came.
  int core() {
    char first = 0;
    if (!connected_)
      return -1;
    const int got = ::recv(socket_, &first, 1, 0);
    if (got == 1)
      return first;
    why_ = got == 0 ? "closed" : "recv: error " + std::to_string(::WSAGetLastError());
    return -1;
  }
  // Why there is no core.
  [[nodiscard]] const std::string& why() const { return why_; }
  [[nodiscard]] bool ask_for_work() {
    if (::send(socket_, "w", 1, 0) == 1)
      return true;
    why_ = "send: error " + std::to_string(::WSAGetLastError());
    return false;
  }

private:
  SOCKET socket_;
  bool connected_ = false;
  std::string why_;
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
  try {
    const auto sent = co_await stream.write(std::move(out));
    if (!sent.status)
      co_return;
    std::array<std::byte, 16> in{};
    const auto got = co_await stream.read(lease::borrow(in));
    if (got.status && *got.status != 0)
      work();
  } catch (const connection_failure&) { // the client reset it
  }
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
      [](auto& net, auto& at, auto& accept, const std::atomic<bool>& end) -> task<void> {
        if (net.core().first())
          REQUIRE(net.loop().spawn(end_when(net, end)));
        co_await greet_all(net, at, accept);
      },
      port, accepting, over);
  beside.join();
}

} // namespace

// Windows may take the processor from a core that is awake, whose connections then go to another
// as if it computed: so not every try is exact.
TEST_CASE("net windows cores: 64 connections are 16 for each of four, in one of ten tries") {
  if (!enough())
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
        CHECK_EQ(one.why(), "");
        if (core >= 0)
          ++had[static_cast<std::size_t>(core)];
      }
      std::array<int, cores> even{};
      even.fill(64 / cores);
      exact = had == even;
    });
  CHECK(exact);
}

TEST_CASE("net windows cores: a thousand that come and go are all served") {
  if (!enough())
    SKIP("fewer than four processors here");
  with_a_server([](std::uint16_t port) {
    int served = 0;
    std::string why; // of the last that was not
    for (int i = 0; i < 1000; ++i) {
      client one(port);
      if (one.core() >= 0)
        ++served;
      else
        why = one.why();
    }
    CHECK_EQ(why, "");
    CHECK_EQ(served, 1000);
  });
}

TEST_CASE("net windows cores: more at once than Windows' plain queue holds are all served") {
  if (!enough())
    SKIP("fewer than four processors here");
  { // Nobody accepts, so that the queue alone holds them.
    net::detail::windows_cores::door door(any_port);
    std::vector<client> crowd;
    for (int i = 0; i < 300 && (crowd.empty() || crowd.back().why().empty()); ++i)
      crowd.emplace_back(door.local_endpoint().port());
    CHECK_EQ(crowd.size(), 300U);
    CHECK_EQ(crowd.back().why(), "");
  }
  with_a_server([](std::uint16_t port) {
    std::vector<client> all;
    for (int i = 0; i < 1000; ++i)
      all.emplace_back(port);
    int served = 0;
    std::string why; // of the last that was not
    for (client& one : all)
      if (one.core() >= 0)
        ++served;
      else
        why = one.why();
    CHECK_EQ(why, "");
    CHECK_EQ(served, 1000);
  });
}

TEST_CASE("net windows cores: while one core computes the others serve all who come") {
  if (!enough())
    SKIP("fewer than four processors here");
  done = false;
  with_a_server([](std::uint16_t port) {
    client busy(port);
    const int computes = busy.core();
    const bool asked = computes >= 0 && busy.ask_for_work();
    CHECK_EQ(busy.why(), "");
    if (!asked)
      return;
    while (!at_work)
      std::this_thread::yield();
    std::vector<client> all;
    for (int i = 0; i < 9; ++i) { // three times as many as the others have before it is its turn
      all.emplace_back(port);
      const int core = all.back().core();
      CHECK_EQ(all.back().why(), "");
      CHECK(core != computes);
    }
    CHECK(at_work.load());
    done = true;
  });
}

TEST_CASE("net windows cores: a stop while clients come ends, and none is left open") {
  if (!enough())
    SKIP("fewer than four processors here");
  std::thread late;
  std::atomic<bool> gone = false;
  std::string silent; // why, of one that was connected, and neither served nor closed
  std::atomic<int> served = 0;
  with_a_server([&](std::uint16_t port) {
    late = std::thread([&, port] {
      while (!gone) {
        client one(port);
        const auto began = std::chrono::steady_clock::now();
        if (one.core() >= 0)
          ++served;
        else if (std::chrono::steady_clock::now() - began > std::chrono::seconds(1))
          silent = one.why();
      }
    });
    while (served < 20)
      std::this_thread::yield();
  });
  gone = true;
  late.join();
  CHECK_EQ(silent, "");
}

TEST_CASE("net windows cores: what one core throws ends the others and is thrown by the call") {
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
  CHECK_EQ(stopped.load(), static_cast<int>(net::usable_cores()) - 1);
}

TEST_CASE("net windows cores: many runs leave neither handles nor threads") {
  const auto run = [] {
    net::run_on_every_core(net::at_most{cores}, [](auto& net) -> task<void> {
      auto listener = net.listen(any_port);
      (void)co_await net.loop().sleep_for(1_ms);
      net.core().end_all();
      while (!net.core().stop().requested())
        (void)co_await listener.accept(net.core().stop());
    });
  };
  const auto open = [] {
    DWORD count = 0;
    REQUIRE(::GetProcessHandleCount(::GetCurrentProcess(), &count) != 0);
    return static_cast<int>(count);
  };
  for (int i = 0; i < 3; ++i) // what Windows opens for a first time
    run();
  const int before = open();
  constexpr int runs = 50;
  for (int i = 0; i < runs; ++i)
    run();
  CHECK(open() - before < runs / 2); // one that stays in each run is 50
}

TEST_CASE("net windows cores: one core runs on the caller's thread") {
  std::atomic<bool> same = false;
  const std::thread::id me = std::this_thread::get_id();
  net::run_on_every_core(
      net::at_most{1},
      [](auto& net, std::atomic<bool>& callers, const std::thread::id& caller) -> task<void> {
        CHECK_EQ(net.core().count(), 1U);
        callers = std::this_thread::get_id() == caller;
        (void)co_await net.loop().sleep_for(1_ms);
      },
      same, me);
  CHECK(same.load());
}

TEST_CASE("net windows cores: a port that another program holds is refused") {
  if (!enough())
    SKIP("fewer than four processors here");
  std::atomic<int> refused = 0;
  net::run_on_every_core(
      net::at_most{2},
      [](auto& net, std::atomic<int>& count) -> task<void> {
        const SOCKET holder = ::socket(AF_INET, SOCK_STREAM, 0); // each core has its own port
        ::sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        REQUIRE(::bind(holder, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) == 0);
        int size = sizeof at;
        REQUIRE(::getsockname(holder, reinterpret_cast<::sockaddr*>(&at), &size) == 0);
        REQUIRE(::listen(holder, 1) == 0);
        try {
          (void)net.listen({any_port.address(), ::ntohs(at.sin_port)});
        } catch (const state_conflict& e) {
          count += e.code() == errc::address_in_use ? 1 : 0;
        }
        ::closesocket(holder);
        co_return;
      },
      refused);
  CHECK_EQ(refused.load(), 2);
}

// --- how many cores -------------------------------------------------------------------------

TEST_CASE("net windows cores: the affinity of the process says how many there are") {
  if (!ready) // Windows refuses a mask with processors that are not there
    SKIP("fewer than four processors here");
  CHECK_EQ(net::usable_cores(), cores);
  REQUIRE(::SetProcessAffinityMask(::GetCurrentProcess(), 0x5) != 0);
  CHECK_EQ(net::usable_cores(), 2U);
  REQUIRE(::SetProcessAffinityMask(::GetCurrentProcess(), processors) != 0);
  CHECK_EQ(net::usable_cores(), cores);
}

TEST_CASE("net windows cores: the CPU sets of the process say how many there are") {
  if (!enough())
    SKIP("fewer than four processors here");
  ULONG size = 0;
  (void)::GetSystemCpuSetInformation(nullptr, 0, &size, ::GetCurrentProcess(), 0);
  std::vector<std::byte> room(size);
  REQUIRE(::GetSystemCpuSetInformation(reinterpret_cast<::SYSTEM_CPU_SET_INFORMATION*>(room.data()),
                                       size, &size, ::GetCurrentProcess(), 0) != 0);
  std::vector<ULONG> ids;
  for (std::size_t at = 0; at < size && ids.size() < 3;) {
    const auto* one = reinterpret_cast<const ::SYSTEM_CPU_SET_INFORMATION*>(room.data() + at);
    ids.push_back(one->CpuSet.Id);
    at += one->Size;
  }
  REQUIRE(ids.size() == 3);
  REQUIRE(::SetProcessDefaultCpuSets(::GetCurrentProcess(), ids.data(), 3) != 0);
  CHECK_EQ(net::usable_cores(), 3U);
  // Both at once: the fewer of the two.
  REQUIRE(::SetProcessAffinityMask(::GetCurrentProcess(), 0x3) != 0);
  CHECK_EQ(net::usable_cores(), 2U);
  REQUIRE(::SetProcessAffinityMask(::GetCurrentProcess(), processors) != 0);
  REQUIRE(::SetProcessDefaultCpuSets(::GetCurrentProcess(), nullptr, 0) != 0);
  CHECK_EQ(net::usable_cores(), cores);
}

TEST_CASE("net windows cores: a job that holds the program to a share of time says how many") {
  if (!enough())
    SKIP("fewer than four processors here");
  // In a program of its own: a process does not leave its job.
  const auto [aborted, text] = testing::panics_with([] {
    const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    REQUIRE(::AssignProcessToJobObject(job, ::GetCurrentProcess()) != 0);
    const DWORD all = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    ::JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
    const auto cores_with = [&](DWORD flags, DWORD share) {
      rate.ControlFlags = flags;
      rate.CpuRate = share;
      if (::SetInformationJobObject(job, JobObjectCpuRateControlInformation, &rate, sizeof rate) ==
          0)
        return -static_cast<int>(::GetLastError());
      return static_cast<int>(net::usable_cores());
    };
    constexpr DWORD enabled = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE;
    const DWORD two = 20'000 / all; // the share of two processors, rounded down
    const int capped = cores_with(enabled | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP, two);
    const int weighted = cores_with(enabled | JOB_OBJECT_CPU_RATE_CONTROL_WEIGHT_BASED, 1);
    // From one ten-thousandth to the share: the lower half of the word is the least.
    const int ranged =
        cores_with(enabled | JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE, (two << 16) | 1);
    const int off = cores_with(0, 0);
    std::fprintf(stderr, "capped %d weighted %d ranged %d off %d\n", capped, weighted, ranged, off);
  });
  CHECK(!aborted);
  CHECK(text.starts_with("capped 2 weighted 4 ranged 2 off 4"));
}

TEST_CASE("net windows cores: a share of time is rounded up, and one core is the least") {
  using net::detail::cores_of;
  CHECK_EQ(cores_of(32, 32, 10'000), 32U);
  CHECK_EQ(cores_of(32, 32, 625), 2U);
  CHECK_EQ(cores_of(32, 32, 626), 3U);
  CHECK_EQ(cores_of(32, 32, 1), 1U);
  CHECK_EQ(cores_of(4, 32, 5'000), 4U);
  CHECK_EQ(cores_of(192, 192, 10'000), 192U);
  CHECK_EQ(cores_of(0, 0, 10'000), 1U);
}

// --- the pieces -----------------------------------------------------------------------------

TEST_CASE("net windows cores: a connection that no core took is closed") {
  net::detail::windows_cores::door door(any_port);
  client one(door.local_endpoint().port());
  const auto got = door.accept();
  REQUIRE(got.has_value());
  net::detail::windows_cores::drop(*got);
  const auto began = std::chrono::steady_clock::now();
  CHECK_EQ(one.core(), -1);
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(1)); // not its limit
}

TEST_CASE("net windows cores: what is written to an accepted connection goes at once") {
  net::system_network net;
  net::detail::windows_cores::door door(any_port);
  const client one(door.local_endpoint().port());
  const auto got = door.accept();
  REQUIRE(got.has_value());
  const auto stream = net::detail::windows_cores::open(net, *got);
  DWORD on = 0;
  int size = sizeof on;
  REQUIRE(::getsockopt(stream.socket(), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&on),
                       &size) == 0);
  CHECK(on != 0);
}

TEST_CASE("net windows cores: a connection that Windows does not attach is a closed stream") {
  net::system_network net;
  net::detail::windows_cores::door door(any_port);
  client one(door.local_endpoint().port());
  const auto got = door.accept();
  REQUIRE(got.has_value());
  iocp::port other;
  REQUIRE(other.attach(got->socket)); // Windows attaches a socket once
  auto stream = net::detail::windows_cores::open(net, *got);
  CHECK_EQ(stream.socket(), iocp::no_socket);
  const auto began = std::chrono::steady_clock::now();
  CHECK_EQ(one.core(), -1);
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(1)); // not its limit
}

TEST_CASE("net windows cores: who comes to a door wakes the keeper") {
  net::detail::windows_cores::sleep in;
  net::detail::windows_cores::door door(any_port);
  net::detail::windows_cores::door* const doors[] = {&door};
  in.wait(doors, {}, 0_ms); // from here on the door rings
  const client one(door.local_endpoint().port());
  const auto began = std::chrono::steady_clock::now();
  in.wait(doors, {}, 5_s);
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(2));
  CHECK(door.accept().has_value());
}

TEST_CASE("net windows cores: the keeper sleeps no longer than it is told, nor less") {
  net::detail::windows_cores::sleep in;
  using clock = std::chrono::steady_clock;
  const auto slept = [&](std::optional<time::duration> most) {
    const auto began = clock::now();
    in.wait({}, {}, most);
    return clock::now() - began;
  };
  CHECK(slept(0_ms) < std::chrono::milliseconds(200));
  CHECK(slept(20_ms) >= std::chrono::milliseconds(20));
  // While something waits the keeper looks each millisecond. By the clock's tick 20 looks take
  // 312 ms at least; a busy machine may hold up some tries, not all of ten.
  auto fastest = clock::duration::max();
  for (int attempt = 0; attempt < 10; ++attempt) {
    const auto began = clock::now();
    for (int look = 0; look < 20; ++look)
      in.wait({}, {}, 1_ms);
    fastest = std::min(fastest, clock::now() - began);
  }
  CHECK(fastest >= std::chrono::milliseconds(20));
  CHECK(fastest < std::chrono::milliseconds(150));
  in.ring();
  const bool heard = slept(5_s) < std::chrono::seconds(2); // the ring from before
  CHECK(heard);
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    in.ring();
  });
  if (heard) // else it would sleep for ever
    (void)slept(std::nullopt);
  other.join();
}

TEST_CASE("net windows cores: a door that cannot ring is looked at each few milliseconds") {
  net::detail::windows_cores::sleep in;
  net::detail::windows_cores::door shut(any_port);
  shut.close(); // Windows refuses its event, as without memory for it
  net::detail::windows_cores::door* const doors[] = {&shut};
  const auto began = std::chrono::steady_clock::now();
  in.wait(doors, {}, std::nullopt);
  in.wait(doors, {}, 60_s);
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(2));
}

TEST_CASE("net windows cores: a UDP port of all cores passes the contract suite") {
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

TEST_CASE("net windows cores: the lines for the person at the console") {
  const auto [aborted, text] = testing::panics_with([] {
    net::detail::windows_cores::tell_still_runs(3);
    net::detail::windows_cores::tell_dropped(1, {io::ipv6_address::any(), 8080});
    net::detail::windows_cores::tell_dropped(2, {io::ipv6_address::any(), 8081});
  });
  CHECK(!aborted);
  CHECK(text.find("core 3 still runs, 5 s after the stop") != std::string::npos);
  CHECK(text.find("1 connection to port 8080 closed unanswered") != std::string::npos);
  CHECK(text.find("2 connections to port 8081 closed unanswered") != std::string::npos);
}
