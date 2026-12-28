// Many lookups through one machine_resolver, when something goes wrong for one of them: with the
// port that it shares, or with the question that others wait for. (That they come out as they
// would alone is dns_shared_ports_test, and when their questions leave dns_pace_test.)
#include <algorithm>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/detail/shared_ports.hpp>
#include <vtr/dns/machine_resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::status;

namespace {
constexpr io::ipv4_endpoint server{io::ipv4_address::from_octets(10, 0, 1, 1), 53};
constexpr io::ipv4_endpoint nobody{io::ipv4_address::from_octets(10, 0, 1, 2), 53};
constexpr auto address = io::ipv4_address::from_octets(192, 0, 2, 7);

struct receive_failed {};
// What the sockets do, and how many were opened.
struct sockets_script {
  std::size_t limit = 100, open_now = 0, opened = 0;
  int throws = 0; // so many receives that have waited end so
  int fails = 0;  // and so many with `failure`
  io::error failure = io::error::closed;
};
// Sockets of a simulated network, whose receives can be made to fail.
struct scripted_sockets {
  class socket_type {
    using plain = sim::legacy::datagram_socket;
    using operation =
        decltype(std::declval<plain&>().receive_from(vtr::lease(), io::cancel_token()));

  public:
    using endpoint_type = io::ipv4_endpoint;
    socket_type(plain from, sockets_script& of) : socket_(std::move(from)), of_(&of) {
      ++of.opened;
      ++of.open_now;
    }
    socket_type(socket_type&& from) noexcept
        : socket_(std::move(from.socket_)), of_(std::exchange(from.of_, nullptr)) {}
    socket_type& operator=(socket_type&&) = delete;
    ~socket_type() {
      if (of_ != nullptr)
        --of_->open_now;
    }
    struct reading {
      sockets_script* of;
      operation read;
      bool await_ready() noexcept { return read.await_ready(); }
      auto await_suspend(std::coroutine_handle<> who) noexcept { return read.await_suspend(who); }
      auto await_resume() {
        auto got = read.await_resume();
        if (got.status && of->throws > 0) {
          --of->throws;
          throw receive_failed{};
        }
        if (got.status && of->fails > 0) {
          --of->fails;
          got.status = std::unexpected(of->failure);
        }
        return got;
      }
    };
    reading receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
      return {of_, socket_.receive_from(std::move(buffer), stop)};
    }
    auto send_to(vtr::lease buffer, io::ipv4_endpoint to, io::cancel_token stop = {}) {
      return socket_.send_to(std::move(buffer), to, stop);
    }
    [[nodiscard]] io::ipv4_endpoint local_endpoint() const { return socket_.local_endpoint(); }

  private:
    plain socket_;
    sockets_script* of_;
  };
  io::result<socket_type> open() {
    if (of->open_now >= of->limit)
      return std::unexpected(io::error::no_descriptors);
    auto made = socket_type(*sim::legacy::datagram_socket::bind(
                                *network, {io::ipv4_address::from_octets(10, 0, 0, 1), 0}),
                            *of);
    return made;
  }
  sim::datagram_network* network;
  sockets_script* of;
};

// Connections to a server that answers over TCP at once.
struct tcp_script {
  unsigned connects = 0;
  int throws = 0; // so many connects end so
};
struct tcp_server {
  using endpoint_type = io::ipv4_endpoint;
  using done = io::testing::ready<io::completion<std::size_t>>;
  struct stream_type {
    std::vector<std::byte> query{};
    done write(vtr::lease buffer, io::cancel_token = {},
               io::write_option = io::write_option::none) {
      const auto bytes = buffer.bytes();
      query.insert(query.end(), bytes.begin(), bytes.end());
      return {{bytes.size(), std::move(buffer)}};
    }
    done read(vtr::lease buffer, io::cancel_token = {}) {
      dns::reader in(std::span<const std::byte>(query).subspan(2));
      const auto header = in.read_header();
      dns::reader::question of;
      REQUIRE(header && in.read_question(of));
      dns::testing::server_script script;
      script.any_other = address;
      const std::size_t size =
          dns::testing::build_reply(script, header->id, of, buffer.spare().subspan(2));
      store_be16(buffer.spare().data(), static_cast<std::uint16_t>(size));
      buffer.commit(static_cast<std::uint32_t>(size + 2));
      return {{size + 2, std::move(buffer)}};
    }
    io::result<void> shutdown_write() { return {}; }
    void close() noexcept {}
  };
  io::testing::ready<io::result<stream_type>> connect(endpoint_type, io::cancel_token) {
    ++plan->connects;
    if (plan->throws > 0) {
      --plan->throws;
      throw receive_failed{};
    }
    return {stream_type{}};
  }
  tcp_script* plan;
};
static_assert(dns::stream_source<tcp_server>);

struct resolver : dns::machine_resolver<scripted_sockets, tcp_server, exec::executor> {
  using base = dns::machine_resolver<scripted_sockets, tcp_server, exec::executor>;
  resolver(exec::executor& loop, scripted_sockets from, tcp_server tcp, std::size_t ports)
      : base(loop, from, tcp, {1, 2}, 2048, ports) {}
  task<dns::result> look_up(dns::host_text host, std::uint16_t type, io::cancel_token stop) {
    const counted mine(*this);
    co_return co_await ask(host, type, stop);
  }
  using base::take_servers;
};

struct seen_query {
  std::uint16_t port, id;
  std::string name;
  std::uint16_t type;
  instant at;
};
struct ending {
  std::optional<status> code; // none while it runs, and when it threw
  bool threw = false;
  io::ipv4_address found;
  duration took{};
};

// A machine with a resolver, and a name server 1 ms away that takes `delay` for an answer.
struct crowd {
  explicit crowd(std::size_t ports = 1) : most_ports(ports) {
    bench.network().config().latency = milliseconds(1);
    bench.network().config().refuse_unbound = true;
    script.any_other = address;
    names.take_servers(std::span(&server, 1));
    bench.start("server", serve(*this));
  }
  void run(task<void> work) { bench.run(std::move(work)); }

  static task<void> reply(crowd& in, sim::legacy::datagram_socket& socket, std::uint16_t id,
                          dns::reader::question of, io::ipv4_endpoint to) {
    co_await io::pause_until(in.bench.loop, in.bench.loop.now() + in.delay, in.bench.closing());
    auto out = in.buffers.try_acquire();
    out.commit(
        static_cast<std::uint32_t>(dns::testing::build_reply(in.script, id, of, out.spare())));
    (void)co_await socket.send_to(std::move(out), to);
  }
  static task<void> serve(crowd& in) {
    auto socket = sim::legacy::datagram_socket::bind(in.bench.network(), server);
    REQUIRE(socket);
    while (!in.bench.closing().requested()) {
      const auto got = co_await socket->receive_from(in.buffers.try_acquire(), in.bench.closing());
      if (!got.status)
        continue;
      dns::reader read(got.buffer.bytes());
      const auto header = read.read_header();
      dns::reader::question of;
      REQUIRE(header && read.read_question(of));
      // The first label of its name, behind the byte that is its length.
      const std::string label(reinterpret_cast<const char*>(of.qname.bytes) + 1, of.qname.bytes[0]);
      in.queries.push_back(
          {got.status->source.port(), header->id, label, of.type, in.bench.loop.now()});
      if (in.script.mode != dns::testing::server_script::reply::silent)
        in.bench.loop.spawn(reply(in, *socket, header->id, of, got.status->source));
    }
  }
  // Starts a lookup whose end is in `ends` at the same place.
  static task<void> look(crowd& in, std::string name, std::size_t at, io::cancel_token stop,
                         dns::family kind) {
    const instant from = in.bench.loop.now();
    bool threw = false;
    dns::result found;
    try {
      found = co_await in.names.resolve(name, kind, stop);
    } catch (const receive_failed&) {
      threw = true;
    }
    in.ends[at] = {threw ? std::nullopt : std::optional(found.code), threw, found.v4(0),
                   in.bench.loop.now() - from};
  }
  std::size_t start(std::string name, io::cancel_token stop = {},
                    dns::family kind = dns::family::ipv4) {
    ends.push_back({});
    bench.loop.spawn(look(*this, std::move(name), ends.size() - 1, stop, kind));
    return ends.size() - 1;
  }
  [[nodiscard]] std::size_t found() const {
    return static_cast<std::size_t>(std::ranges::count_if(
        ends, [](const ending& each) { return each.code == status::ok && each.found == address; }));
  }

  std::size_t most_ports;
  paged_buffer_pool<> buffers{2048};
  dns::testing::server_script script;
  duration delay = milliseconds(10);
  std::vector<seen_query> queries;
  std::vector<ending> ends;
  sockets_script sockets;
  tcp_script tcp;
  sim::test_bench bench;
  resolver names{bench.loop, {&bench.network(), &sockets}, {&tcp}, most_ports};
};
task<void> all_ten_and(crowd& in, duration wait) {
  for (int i = 0; i < 10; ++i)
    in.start(std::format("name{}.test", i));
  (void)co_await in.bench.loop.sleep_for(wait);
}

// A coroutine that its owner may destroy while it waits.
struct dropped {
  struct promise_type : vtr::async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(dropped&& from) noexcept : handle(std::exchange(from.handle, nullptr)) {}
  dropped& operator=(dropped&&) = delete;
  ~dropped() {
    if (handle)
      handle.destroy();
  }
  std::coroutine_handle<promise_type> handle;
};
dropped look_until_dropped(resolver& names) {
  (void)co_await names.resolve("www.test", dns::family::ipv4);
}

// Gives the same number again before each new one.
struct repeating {
  std::uint32_t next32() noexcept { return calls++ / 2; }
  std::uint32_t calls = 0;
};
} // namespace

TEST_CASE(
    "dns crowd: two questions on one port to one server never have one ID, and to two servers "
    "they may") {
  crowd in;
  dns::detail::shared_ports<scripted_sockets, exec::executor> places(
      {&in.bench.network(), &in.sockets}, in.bench.loop, 1);
  dns::name name;
  REQUIRE(name.assign("www.test"));
  repeating random;
  auto first = places.open();
  auto second = places.open();
  auto elsewhere = places.open();
  REQUIRE(first && second && elsewhere);
  CHECK_EQ(in.sockets.opened, 1u);
  CHECK_EQ(first->ask_as(random, server, name, dns::type_a), 0u);
  CHECK_EQ(second->ask_as(random, server, name, dns::type_a), 1u); // 0 was drawn again
  CHECK_EQ(elsewhere->ask_as(random, nobody, name, dns::type_a), 1u);
  in.run([](crowd& on) -> task<void> { co_await on.bench.loop.yield(); }(in));
}

TEST_CASE("dns crowd: when the lookup that reads a port throws, the others on it are answered") {
  crowd in;
  in.sockets.throws = 1;
  in.run(all_ten_and(in, seconds(20)));
  CHECK_EQ(in.sockets.opened, 1u);
  CHECK_EQ(std::ranges::count_if(in.ends, &ending::threw), 1);
  CHECK_EQ(in.found(), 9u);
}

TEST_CASE("dns crowd: a report that a datagram was refused ends nobody's question") {
  crowd in;
  in.sockets.fails = 5;
  in.sockets.failure = io::error::connection_refused;
  in.run(all_ten_and(in, seconds(20)));
  // Each report took the place of an answer, which comes when its lookup asks again.
  CHECK_EQ(in.found(), 10u);
  CHECK_EQ(in.queries.size(), 15u);
  CHECK_EQ(in.sockets.opened, 1u);
}

TEST_CASE("dns crowd: nobody joins a port whose socket has failed") {
  crowd in;
  in.sockets.fails = 1;
  in.run([](crowd& on) -> task<void> {
    on.start("first.test");
    on.start("second.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(20)); // one of them saw the failure
    CHECK_EQ(on.sockets.opened, 1u);
    on.start("third.test");
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK_EQ(in.found(), 3u);
  REQUIRE(in.queries.size() >= 3u);
  CHECK(in.queries[2].name == "third");
  CHECK(in.queries[2].port != in.queries[0].port);
}

TEST_CASE("dns crowd: without any socket a lookup ends at once, and with one all are answered") {
  for (const std::size_t limit : {0uz, 1uz}) {
    crowd in(12);
    in.sockets.limit = limit;
    in.run(all_ten_and(in, seconds(1)));
    for (const ending& each : in.ends) {
      CHECK(each.code == (limit == 0 ? status::no_resources : status::ok));
      CHECK(each.took <= (limit == 0 ? duration{} : milliseconds(12)));
    }
  }
}

TEST_CASE("dns crowd: while new lookups always come, a port takes them for two seconds and then "
          "closes") {
  crowd in;
  in.delay = milliseconds(500);
  in.run([](crowd& on) -> task<void> {
    for (int i = 0; i < 300; ++i) {
      on.start(std::format("name{}.test", i));
      (void)co_await on.bench.loop.sleep_for(milliseconds(100));
    }
    CHECK(on.sockets.open_now <= 2);
    (void)co_await on.bench.loop.sleep_for(seconds(5));
  }(in));
  CHECK_EQ(in.found(), 300u);
  CHECK_EQ(in.sockets.open_now, 0u);
  CHECK_EQ(in.sockets.opened, 15u); // of 30 s
  std::map<std::uint16_t, std::pair<instant, instant>> used;
  for (const seen_query& each : in.queries)
    used.try_emplace(each.port, each.at, each.at).first->second.second = each.at;
  for (const auto& [port, times] : used)
    CHECK(times.second - times.first < seconds(2));
}

TEST_CASE("dns crowd: truncated answers on a shared port are asked for again over TCP, each by its "
          "own lookup") {
  crowd in;
  in.script.mode = dns::testing::server_script::reply::truncated;
  in.run(all_ten_and(in, seconds(1)));
  CHECK_EQ(in.found(), 10u);
  CHECK_EQ(in.queries.size(), 10u);
  CHECK_EQ(in.tcp.connects, 10u);
}

TEST_CASE("dns crowd: a name is asked for once however many want it, whatever the case of its "
          "letters, and each kind of address by itself") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    for (int i = 0; i < 100; ++i)
      on.start(i % 2 == 0 ? "www.test" : "WWW.Test");
    on.start("www.test", {}, dns::family::ipv6);
    on.start("www2.test");
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK_EQ(in.queries.size(), 3u);
  CHECK_EQ(in.found(), 101u);
  for (const ending& each : in.ends)
    CHECK(each.took == milliseconds(12));
}

TEST_CASE(
    "dns crowd: when the lookup that asks for others is canceled or throws, the next one asks "
    "and the others have its answer") {
  for (const bool throws : {false, true}) {
    crowd in(12);
    if (throws) { // at its connection, 12 ms after the first question
      in.script.mode = dns::testing::server_script::reply::truncated;
      in.tcp.throws = 1;
    }
    in.run([](crowd& on, bool by_throw) -> task<void> {
      io::cancel_source stop;
      on.start("www.test", stop.token());
      for (int i = 0; i < 9; ++i)
        on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      if (!by_throw)
        stop.request_cancel();
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, throws));
    CHECK_EQ(in.queries.size(), 2u);
    CHECK(throws ? in.ends[0].threw : in.ends[0].code == status::canceled);
    CHECK_EQ(in.found(), 9u);
    for (std::size_t i = 1; i < in.ends.size(); ++i)
      CHECK(in.ends[i].took == milliseconds(throws ? 24 : 17));
  }
}

TEST_CASE(
    "dns crowd: when the task of the lookup that asks for others is destroyed, or of one that "
    "waits for it, the others are answered") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    {
      std::optional<dropped> asks = look_until_dropped(on.names);
      for (int i = 0; i < 4; ++i)
        on.start("www.test");
      co_await on.bench.loop.yield();
      const dropped waits = look_until_dropped(on.names);
      for (int i = 0; i < 4; ++i)
        on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      asks.reset(); // this wakes `waits` too, which is gone before it can run
    }
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK_EQ(in.queries.size(), 2u);
  CHECK_EQ(in.found(), 8u);
  for (const ending& each : in.ends)
    CHECK(each.took == milliseconds(17));
}

TEST_CASE("dns crowd: one that waits for another's answer ends when it is told to, and the others "
          "do not") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    io::cancel_source stop;
    on.start("www.test");
    on.start("www.test", stop.token());
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(5));
    stop.request_cancel();
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK(in.ends[1].code == status::canceled);
  CHECK(in.ends[1].took == milliseconds(5));
  CHECK_EQ(in.found(), 2u);
  CHECK_EQ(in.queries.size(), 1u);
}

TEST_CASE("dns crowd: a name is asked for anew once the servers are forgotten or others") {
  for (const bool others : {false, true}) {
    crowd in(12);
    in.run([](crowd& on, bool by_others) -> task<void> {
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      const std::array<io::ipv4_endpoint, 2> now{server, nobody};
      if (by_others)
        on.names.take_servers(now);
      else
        on.names.flush();
      on.start("www.test");
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, others));
    CHECK_EQ(in.queries.size(), 2u);
    CHECK_EQ(in.found(), 3u);
  }
}
