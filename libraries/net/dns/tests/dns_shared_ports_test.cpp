// Lookups that share UDP ports (detail/shared_ports.hpp) against the plain way, a port for each
// question: in the same world, with the same servers and at the same times, each lookup has to
// come out alike and at the same moment, whatever becomes of the ones beside it. The model has as
// many sockets as it likes, and the shared side one to twenty.
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/detail/shared_ports.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {
constexpr auto shared_host = io::ipv4_address::from_octets(10, 0, 0, 1);
constexpr auto plain_host = io::ipv4_address::from_octets(10, 0, 0, 2);
// Of the three name servers, the last is a machine on which nobody listens at that port, so that
// a question to it comes back as ICMP's "port unreachable".
constexpr std::array<io::ipv4_endpoint, 3> servers{
    {{io::ipv4_address::from_octets(10, 0, 1, 1), 53},
     {io::ipv4_address::from_octets(10, 0, 1, 2), 53},
     {io::ipv4_address::from_octets(10, 0, 1, 3), 53}}};

// The sockets of one side, and what was seen of them.
struct seen_sockets {
  sim::datagram_network* network;
  io::ipv4_address host;
  std::size_t limit;
  std::size_t open_now = 0, most_open = 0, opened = 0;
  bool two_readers = false;
};
struct counted_sockets {
  // A socket that is counted, and sees that one receive at a time waits on it: more are not
  // allowed on net::stack's.
  class socket_type {
    using plain = sim::legacy::datagram_socket;
    using operation =
        decltype(std::declval<plain&>().receive_from(vtr::lease(), io::cancel_token()));

  public:
    using endpoint_type = io::ipv4_endpoint;
    socket_type(plain from, seen_sockets& of) : socket_(std::move(from)), of_(&of) {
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

    class reading {
    public:
      reading(socket_type& on, vtr::lease buffer, io::cancel_token stop)
          : on_(&on), read_(on.socket_.receive_from(std::move(buffer), stop)) {}
      reading(const reading&) = delete;
      reading& operator=(const reading&) = delete;
      ~reading() { ended(); }
      bool await_ready() noexcept { return read_.await_ready(); }
      auto await_suspend(std::coroutine_handle<> who) noexcept {
        on_->of_->two_readers |= on_->readers_ != 0;
        ++on_->readers_;
        waits_ = true;
        return read_.await_suspend(who);
      }
      auto await_resume() {
        ended();
        return read_.await_resume();
      }

    private:
      void ended() noexcept {
        if (std::exchange(waits_, false))
          --on_->readers_;
      }
      socket_type* on_;
      operation read_;
      bool waits_ = false;
    };
    reading receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
      return {*this, std::move(buffer), stop};
    }
    auto send_to(vtr::lease buffer, io::ipv4_endpoint to, io::cancel_token stop = {}) {
      return socket_.send_to(std::move(buffer), to, stop);
    }
    [[nodiscard]] io::ipv4_endpoint local_endpoint() const { return socket_.local_endpoint(); }

  private:
    plain socket_;
    seen_sockets* of_;
    unsigned readers_ = 0;
  };

  io::result<socket_type> open() {
    if (of->open_now >= of->limit)
      return std::unexpected(io::error::no_descriptors);
    auto made = sim::legacy::datagram_socket::bind(*of->network, {of->host, 0});
    if (!made)
      return std::unexpected(made.error());
    return socket_type(std::move(*made), *of);
  }
  seen_sockets* of;
};
// Questions leave at once here, as those of the plain way do; dns_pace_test has the line.
struct no_pace {
  static constexpr std::int64_t burst = 1;
  static constexpr duration gap{};
};
using ports = dns::detail::shared_ports<counted_sockets, exec::executor, no_pace>;
using sharing_resolver = dns::resolver<ports, exec::executor, 0>;
using plain_resolver = dns::resolver<counted_sockets, exec::executor, 0>;
static_assert(sharing_resolver::shares_ports && !plain_resolver::shares_ports);
static_assert(dns::socket_source<ports>);
static_assert(sizeof(plain_resolver) == sizeof(sharing_resolver));

// What a name server does with the `nth` packet for a name: the same on both sides.
enum class does : std::uint8_t { nothing, answers, answers_twice, fails, denies, answers_garbage };
struct reaction {
  does what;
  duration takes;
};
struct world_of_servers {
  exec::executor& loop;
  std::uint64_t seed;
  unsigned silent_of_16;
  buffer_pool& buffers;
  io::cancel_token stop;
  std::map<std::string, unsigned> asked{}; // side, server and name: how often

  reaction react(std::string_view name, std::size_t server, unsigned nth) const {
    const std::string key = std::string(name) + char('0' + server) + char('0' + nth);
    const std::uint64_t draw =
        random::siphash24({seed, 77}, std::as_bytes(std::span(key.data(), key.size())));
    const duration takes = nanoseconds(static_cast<std::int64_t>((draw >> 8) % 3'000'000'000));
    const unsigned kind = draw & 15;
    if (kind < silent_of_16)
      return {does::nothing, takes};
    constexpr std::array others{does::answers, does::answers, does::answers_twice,
                                does::fails,   does::denies,  does::answers_garbage,
                                does::answers, does::answers};
    return {others[(draw >> 4) & 7], draw & 0x80 ? takes : takes / 100};
  }
};
void put(vtr::lease& out, std::uint16_t id, const dns::reader::question& of, does what) {
  dns::testing::server_script script;
  if (what == does::fails)
    script.mode = dns::testing::server_script::reply::server_failure;
  if (what != does::denies)
    script.any_other = io::ipv4_address{0x0a020000u + static_cast<std::uint32_t>(of.qname.size) +
                                        static_cast<std::uint32_t>(of.qname.bytes[1]) * 256u};
  out.commit(static_cast<std::uint32_t>(dns::testing::build_reply(script, id, of, out.spare())));
}
template <class Socket>
task<void> reply(world_of_servers& in, Socket& socket, std::uint16_t id, dns::reader::question of,
                 io::ipv4_endpoint to, reaction how) {
  co_await io::pause_until(in.loop, in.loop.now() + how.takes, in.stop);
  if (in.stop.requested())
    co_return;
  const auto wrong = static_cast<std::uint16_t>(id + 1);
  for (int i = 0; i < (how.what == does::answers_twice ? 2 : 1); ++i) {
    auto out = in.buffers.try_acquire();
    put(out, how.what == does::answers_garbage ? wrong : id, of, how.what);
    (void)co_await socket.send_to(std::move(out), to);
  }
}
task<void> serve(world_of_servers& in, sim::datagram_network& network, std::size_t which) {
  auto made = sim::legacy::datagram_socket::bind(network, servers[which]);
  REQUIRE(made);
  while (true) {
    auto got = co_await made->receive_from(in.buffers.try_acquire(), in.stop);
    if (!got.status) {
      if (got.status.error() == io::error::canceled)
        break;
      continue;
    }
    dns::reader read(got.buffer.bytes());
    const auto header = read.read_header();
    dns::reader::question of;
    REQUIRE(header && read.read_question(of));
    const std::string name(reinterpret_cast<const char*>(of.qname.bytes), of.qname.size);
    const auto from = got.status->source;
    const std::string side = from.address() == shared_host ? "shared" : "plain";
    const unsigned nth = in.asked[side + char('0' + which) + name]++;
    if (const reaction how = in.react(name, which, nth); how.what != does::nothing)
      in.loop.spawn(reply(in, *made, header->id, of, from, how));
  }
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
  dropped(const dropped&) = delete;
  dropped& operator=(const dropped&) = delete;
  ~dropped() { handle.destroy(); }
  std::coroutine_handle<promise_type> handle;
};

struct ending {
  dns::status code{};
  io::ipv4_address address;
  time::instant at;
};
struct one_plan {
  std::string name;
  duration begins, limit;
  bool is_dropped; // at its limit, without a word
};
template <class Resolver>
dropped look(Resolver& names, exec::executor& loop, const one_plan& plan,
             std::optional<ending>& out, io::cancel_token stop) {
  const auto found = co_await names.resolve(plan.name.c_str(), dns::type_a, stop);
  out = ending{found.code, found.v4(0), loop.now()};
}
template <class Resolver>
task<void> one_lookup(Resolver& names, exec::executor& loop, const one_plan& plan,
                      std::optional<ending>& out) {
  (void)co_await loop.sleep_for(plan.begins);
  io::cancel_source stop;
  const dropped looking = look(names, loop, plan, out, stop.token());
  const time::instant last = loop.now() + plan.limit;
  while (!out && loop.now() < last)
    (void)co_await loop.sleep_until(std::min(last, loop.now() + milliseconds(100)));
  if (!plan.is_dropped)
    stop.request_cancel();
  for (int i = 0; i < 5 && !out && !plan.is_dropped; ++i)
    co_await loop.yield();
}

struct tally {
  std::array<unsigned, 10> codes{};
  std::size_t most_open = 0;
};
struct crowd_size {
  std::size_t lookups;
  duration within; // they begin so far apart at most
};

task<void> compare(sim::test_bench& bench, buffer_pool& buffers, crowd_size size, tally& seen) {
  auto& loop = bench.loop;
  auto& network = bench.network();
  auto& dice = bench.dice();

  seen_sockets few{&network, shared_host, 1 + dice.below(20)}, many{&network, plain_host, 100'000};
  const std::size_t most = 1 + dice.below(12);
  ports places(counted_sockets{&few}, loop, most);
  counted_sockets own{&many};
  const random::key seed{bench.seed(), 5};
  sharing_resolver sharing(places, loop, buffers, {.seed = seed});
  plain_resolver plain(own, loop, buffers, {.seed = seed});
  const std::size_t known = 1 + dice.below(3);
  sharing.set_servers(std::span(servers).first(known));
  plain.set_servers(std::span(servers).first(known));

  std::vector<one_plan> plans;
  for (std::size_t i = 0; i < size.lookups; ++i)
    plans.push_back({.name = std::string(1 + i % 40, 'a') + std::to_string(i) + ".test",
                     .begins = dice.chance(0.5) ? duration{} : bench.between({}, size.within),
                     .limit = dice.chance(0.3) ? bench.between({}, seconds(12)) : seconds(100),
                     .is_dropped = dice.chance(0.3)});
  std::vector<std::optional<ending>> shared_ends(plans.size()), plain_ends(plans.size());
  for (std::size_t i = 0; i < plans.size(); ++i) {
    loop.spawn(one_lookup(sharing, loop, plans[i], shared_ends[i]));
    loop.spawn(one_lookup(plain, loop, plans[i], plain_ends[i]));
  }
  (void)co_await loop.sleep_for(size.within + seconds(110));

  bench.must(!few.two_readers, "one lookup at a time reads a port");
  bench.must(few.open_now == 0 && many.open_now == 0, "every port is closed: {} open",
             few.open_now);
  bench.must(few.most_open <= few.limit, "no more sockets than there are");
  for (std::size_t i = 0; i < plans.size(); ++i) {
    const auto &mine = shared_ends[i], &its = plain_ends[i];
    bench.must(mine.has_value() == its.has_value(), "lookup {} ends as it does alone", i);
    if (!mine)
      continue;
    bench.must(mine->code == its->code, "lookup {}: {}, and alone: {}", i,
               dns::describe(mine->code), dns::describe(its->code));
    bench.must(mine->address == its->address, "lookup {} has its own address", i);
    bench.must(mine->at == its->at, "lookup {} ends after {}, and alone after {}", i,
               mine->at - time::instant{}, its->at - time::instant{});
    ++seen.codes[static_cast<std::size_t>(mine->code)];
  }
  seen.most_open = std::max(seen.most_open, few.most_open);
}
} // namespace

TEST_CASE("dns shared ports: each of many lookups comes out as it would with a port of its own, "
          "and as soon") {
  tally seen;
  const auto run = [&seen](sim::test_bench& bench, crowd_size size) {
    paged_buffer_pool<> buffers{2048}; // the servers have some of it until the bench closes
    auto& network = bench.network();
    network.config().latency = milliseconds(1);
    network.config().refuse_unbound = true;
    world_of_servers in{bench.loop, bench.seed(), static_cast<unsigned>(bench.dice().below(12)),
                        buffers, bench.closing()};
    bench.start("server 1", serve(in, network, 0));
    bench.start("server 2", serve(in, network, 1));
    bench.run(compare(bench, buffers, size, seen));
  };
  CHECK(sim::search(150, run, crowd_size{60, seconds(4)}));
  CHECK(sim::search(150, run, crowd_size{6, seconds(1)}));
  for (const auto code : {dns::status::ok, dns::status::no_such_name, dns::status::server_failure,
                          dns::status::timed_out, dns::status::canceled})
    CHECK(seen.codes[static_cast<std::size_t>(code)] > 100);
}
