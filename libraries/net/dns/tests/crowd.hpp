// For the tests of many lookups through one machine_resolver: a simulated network with name servers
// that note each question, sockets that can be made to fail and are counted, and the lookups' ends.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/machine_resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/testing.hpp>

namespace crowds {
using namespace vtr;
using namespace vtr::time;
using dns::status;

inline constexpr io::ipv4_endpoint server{io::ipv4_address::from_octets(10, 0, 1, 1), 53};
// Nobody listens there, unless a test starts a server.
inline constexpr io::ipv4_endpoint nobody{io::ipv4_address::from_octets(10, 0, 1, 2), 53};
inline constexpr io::ipv4_endpoint third{io::ipv4_address::from_octets(10, 0, 1, 3), 53};
inline constexpr auto address = io::ipv4_address::from_octets(192, 0, 2, 7);

struct receive_failed {};
// What the sockets do, and what was seen of them.
struct sockets_script {
  std::size_t limit = 100, open_now = 0, opened = 0, most_open = 0;
  int throws = 0; // so many receives that have waited end so
  int fails = 0;  // and so many with `failure`
  io::error failure = io::error::closed;
  bool always_reports = false; // each receive ends at once with connection_refused
  unsigned reports = 0;        // so many did
  int sends_that_fail = 0;     // so many sends, from the next one on
  bool full = false;           // while it is, no send finds room on the network card
  std::size_t sends = 0;       // calls of send_to: net::stack sends in the call, not in the await
  bool two_readers = false;    // more than one receive waited on one socket
};
// Sockets of a simulated network, which do as the script says.
struct scripted_sockets {
  class socket_type {
    using plain = sim::legacy::datagram_socket;
    using receiving =
        decltype(std::declval<plain&>().receive_from(vtr::lease(), io::cancel_token()));
    using sending = decltype(std::declval<plain&>().send_to(vtr::lease(), io::ipv4_endpoint(),
                                                            io::cancel_token()));

  public:
    using endpoint_type = io::ipv4_endpoint;
    socket_type(plain from, sockets_script& of) : socket_(std::move(from)), of_(&of) {
      ++of.opened;
      of.most_open = std::max(of.most_open, ++of.open_now);
    }
    socket_type(socket_type&& from) noexcept
        : socket_(std::move(from.socket_)), of_(std::exchange(from.of_, nullptr)) {}
    socket_type& operator=(socket_type&&) = delete;
    ~socket_type() {
      if (of_ != nullptr)
        --of_->open_now;
    }
    struct reading {
      reading(socket_type& from, vtr::lease buffer, io::cancel_token stop)
          : on(&from), read(from.socket_.receive_from(std::move(buffer), stop)) {}
      reading(const reading&) = delete;
      reading& operator=(const reading&) = delete;
      ~reading() { ended(); }
      bool await_ready() noexcept { return on->of_->always_reports || read.await_ready(); }
      auto await_suspend(std::coroutine_handle<> who) noexcept {
        on->of_->two_readers |= on->readers_ != 0;
        ++on->readers_;
        waits = true;
        return read.await_suspend(who);
      }
      io::completion<io::datagram_info<io::ipv4_endpoint>> await_resume() {
        ended();
        sockets_script& of = *on->of_;
        if (of.always_reports) {
          ++of.reports;
          REQUIRE(of.reports < 5000u); // or a lookup would read them for ever
          return {std::unexpected(io::error::connection_refused), vtr::lease()};
        }
        auto got = read.await_resume();
        if (got.status && of.throws > 0) {
          --of.throws;
          throw receive_failed{};
        }
        if (got.status && of.fails > 0) {
          --of.fails;
          got.status = std::unexpected(of.failure);
        }
        return got;
      }
      void ended() noexcept {
        if (std::exchange(waits, false))
          --on->readers_;
      }
      socket_type* on;
      receiving read;
      bool waits = false;
    };
    struct writing {
      sending write;
      bool fails, full;
      bool await_ready() noexcept { return write.await_ready(); }
      auto await_suspend(std::coroutine_handle<> who) noexcept { return write.await_suspend(who); }
      auto await_resume() {
        auto sent = write.await_resume();
        if (fails || full)
          sent.status =
              std::unexpected(full ? io::error::no_buffer_space : io::error::network_unreachable);
        return sent;
      }
    };
    reading receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
      return {*this, std::move(buffer), stop};
    }
    writing send_to(vtr::lease buffer, io::ipv4_endpoint to, io::cancel_token stop = {}) {
      ++of_->sends;
      const bool fails = of_->sends_that_fail > 0;
      if (fails)
        --of_->sends_that_fail;
      if (fails || of_->full) // what nobody has bound
        to = {io::ipv4_address::from_octets(10, 0, 9, 9), 9};
      return {socket_.send_to(std::move(buffer), to, stop), fails, of_->full};
    }
    [[nodiscard]] io::ipv4_endpoint local_endpoint() const { return socket_.local_endpoint(); }

  private:
    plain socket_;
    sockets_script* of_;
    unsigned readers_ = 0;
  };
  io::result<socket_type> open() {
    if (script->open_now >= script->limit)
      return std::unexpected(io::error::no_descriptors);
    return socket_type(*sim::legacy::datagram_socket::bind(
                           *network, {io::ipv4_address::from_octets(10, 0, 0, 1), 0}),
                       *script);
  }
  sim::datagram_network* network;
  sockets_script* script;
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
    done write(vtr::lease buffer, io::cancel_token = {}, io::write_mode = io::write) {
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
  std::string name; // its first label
  std::uint16_t type;
  instant at;
  io::ipv4_endpoint to;
};
struct ending {
  std::optional<status> code; // none while it runs, and when it threw
  bool threw = false;
  io::ipv4_address found;
  duration took{};
};
// What a server does with a question.
struct reaction {
  dns::testing::server_script script;
  duration delay;
};

// A machine with a resolver, and name servers 1 ms away that take `delay` for an answer.
struct crowd {
  // In a world of its own, or in that of `in`, which outlives it.
  explicit crowd(std::size_t ports = 1, sim::test_bench* in = nullptr)
      : most_ports(ports), bench(in != nullptr ? *in : own.emplace()) {
    bench.network().config().latency = milliseconds(1);
    bench.network().config().refuse_unbound = true;
    script.any_other = address;
    names.take_servers(std::span(&server, 1));
    start_server(server);
  }
  void start_server(io::ipv4_endpoint at) { bench.start("server", serve(*this, at)); }
  void run(task<void> work) { bench.run(std::move(work)); }

  static task<void> reply(crowd& in, sim::legacy::datagram_socket& socket, reaction how,
                          std::uint16_t id, dns::reader::question of, io::ipv4_endpoint to) {
    co_await io::pause_until(in.bench.loop, in.bench.loop.now() + how.delay, in.bench.closing());
    if (in.bench.closing().requested())
      co_return;
    if (in.forged_first) { // its ID, and another name
      dns::reader::question wrong = of;
      REQUIRE(wrong.qname.assign("forged.test"));
      co_await say(in, socket, how.script, id, wrong, to);
    }
    co_await say(in, socket, how.script, id, of, to);
    if (in.another_after) {
      dns::testing::server_script other;
      other.any_other = io::ipv4_address::from_octets(192, 0, 2, 66);
      co_await say(in, socket, other, id, of, to);
    }
  }
  static task<void> say(crowd& in, sim::legacy::datagram_socket& socket,
                        const dns::testing::server_script& what, std::uint16_t id,
                        const dns::reader::question& of, io::ipv4_endpoint to) {
    auto out = in.buffers.try_acquire();
    out.commit(static_cast<std::uint32_t>(dns::testing::build_reply(what, id, of, out.spare())));
    (void)co_await socket.send_to(std::move(out), to);
  }
  static task<void> serve(crowd& in, io::ipv4_endpoint at) {
    auto socket = sim::legacy::datagram_socket::bind(in.bench.network(), at);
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
          {got.status->source.port(), header->id, label, of.type, in.bench.loop.now(), at});
      const reaction how = in.react ? in.react(in.queries.back()) : reaction{in.script, in.delay};
      if (how.script.mode != dns::testing::server_script::reply::silent)
        in.bench.loop.spawn(reply(in, *socket, how, header->id, of, got.status->source));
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
    } catch (const out_of_space&) { // for a frame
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
  // The longest time after its first question at which a port took one for another name.
  [[nodiscard]] duration oldest_port_joined() const {
    std::map<std::uint16_t, instant> opened;
    std::set<std::pair<std::uint16_t, std::string>> seen;
    duration longest{};
    for (const seen_query& each : queries)
      if (seen.emplace(each.port, each.name).second)
        longest = std::max(longest, each.at - opened.try_emplace(each.port, each.at).first->second);
    return longest;
  }
  // How many ports more than one server has seen.
  [[nodiscard]] std::size_t ports_seen_by_two() const {
    std::map<std::uint16_t, std::set<std::uint32_t>> by;
    for (const seen_query& each : queries)
      by[each.port].insert(each.to.address().value);
    return static_cast<std::size_t>(
        std::ranges::count_if(by, [](const auto& port) { return port.second.size() > 1; }));
  }

  std::size_t most_ports;
  paged_buffer_pool<> buffers{2048};
  dns::testing::server_script script;
  duration delay = milliseconds(10);
  std::function<reaction(const seen_query&)> react; // instead of these two, where it is set
  bool forged_first = false;                        // each answer comes behind a forged one
  bool another_after = false;                       // and before one with another address
  std::vector<seen_query> queries;
  std::vector<ending> ends;
  sockets_script sockets;
  tcp_script tcp;
  std::optional<sim::test_bench> own;
  sim::test_bench& bench;
  resolver names{bench.loop, {&bench.network(), &sockets}, {&tcp}, most_ports};
};
} // namespace crowds
