// ntp::ask on its network: the two lookups, the sockets, and the waits between what
// detail::asking decides.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/ntp/ask_error.hpp>
#include <vtr/ntp/detail/asking.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::ntp::detail {

// A network whose computer has a clock of its own.
template <class Network>
concept has_wall_clock = requires(Network& net) {
  { net.wall_clock().unix_ms() } -> std::convertible_to<std::uint64_t>;
};

// A resolver, as net::connect takes one.
template <class Names>
concept looks_up = requires(Names& names, io::cancel_token stop) {
  { names.resolve("", dns::type_a, stop) } -> std::same_as<task<dns::result>>;
};

// Where the resolver comes from: the network's own is made for the call, another is there.
template <class Network>
struct own_names {
  Network* net;
  [[nodiscard]] auto open() const { return net->resolver(); }
};
template <class Names>
struct their_names {
  Names* names;
  [[nodiscard]] Names& open() const noexcept { return *names; }
};

// A look at the computer's own clock. The program may have been held up between the two.
struct clock_reading {
  std::uint64_t unix_ns;
  time::duration step;         // how fine it counts
  time::instant before, after; // the loop's time around it
};
template <has_wall_clock Network>
[[nodiscard]] clock_reading read_clock(Network& net) noexcept {
  auto& clock = net.wall_clock();
  clock_reading out{};
  out.before = net.loop().now();
  if constexpr (requires { clock.unix_ns(); }) {
    out.unix_ns = clock.unix_ns();
    out.step = time::nanoseconds(100); // Windows'; Linux's is finer
  } else {
    out.unix_ns = static_cast<std::uint64_t>(clock.unix_ms()) * 1'000'000;
    out.step = time::milliseconds(1);
  }
  out.after = net.loop().now();
  return out;
}
// That clock against `told`.
[[nodiscard]] compared_answer compare(const answer& told, const clock_reading& seen) noexcept;

// Why a lookup found no address.
[[nodiscard]] ask_error why_no_address(dns::status ended) noexcept;

// The machine's trouble that a network told of, as an ask_error; `found` where it is none.
[[nodiscard]] ask_error own(net::connect_error told, ask_error found) noexcept;

[[noreturn]] void raise_ask_error(ask_error why);

// One call of ask, in the frame of ask_or_stop. Its tasks run in one scope, on one thread.
template <class Network, class Names>
class asking_over {
public:
  asking_over(Network& net, Names& names, const char* server, const ask_options& how,
              const random::key& secret) noexcept
      : net_(&net), names_(&names), server_(server), plan_(how, secret, net.loop().now()) {}

  // Until the plan is over or the scope is stopped.
  task<void> run(exec::open_scope& scope) {
    const io::cancel_token stop = scope.token();
    scope.start(look_up(dns::type_aaaa, stop));
    scope.start(look_up(dns::type_a, stop));
    while (!stop.requested()) {
      asking::order now = plan_.next(net_->loop().now());
      if (now.what == asking::order::over) {
        done_ = true;
        break;
      }
      if (now.what == asking::order::wait) {
        nap_.emplace(stop);
        co_await io::pause_until(net_->loop(), now.until, nap_->token());
        nap_.reset();
        continue;
      }
      // A system throws for an address that it has no route for, or whose family it has turned off,
      // or that a firewall of its own forbids. Another address may do.
      bool left = false, lasts = false;
      ask_error why = ask_error::no_way;
      try {
        socket& from = socket_for(now.to.address(), scope);
        vtr::lease out = vtr::lease::borrow(now.question);
        out.commit(static_cast<std::uint32_t>(now.question.size()));
        const auto sent = co_await io::within(
            net_->loop(), now.until - net_->loop().now(), stop,
            [&](io::cancel_token either) { return from.send_to(std::move(out), now.to, either); });
        left = sent.status.has_value();
        if (!left && sent.status.error() == io::error::no_buffer_space)
          why = ask_error::no_memory;
      } catch (const connection_failure& e) { // `left` says it, for all three
        why = no_way_or_family(e);
      } catch (const invalid_argument& e) {
        why = no_way_or_family(e);
        lasts = true;
      } catch (const io_failure&) {
        why = ask_error::held_back;
        lasts = true;
      }
      if (!left)
        plan_.not_sent(net_->loop().now(), why, lasts);
    }
    scope.cancel(); // the lookups and the listeners
  }

  [[nodiscard]] bool done() const noexcept { return done_; }
  [[nodiscard]] const asking& plan() const noexcept { return plan_; }

private:
  using socket = typename Network::socket_type;

  // A route that is missing now is a value of send_to. A system that throws it has none for that
  // kind of address at all: it has no IPv6.
  static ask_error no_way_or_family(const failure& e) noexcept {
    return e.code() == errc::network_unreachable ? ask_error::only_ipv6 : ask_error::no_way;
  }

  // One socket for all, but one of its own for each family's loopback: a system then does not ask
  // its user whether the program may be reached from outside.
  socket& socket_for(const io::ipv6_address& to, exec::open_scope& scope) {
    const bool four = to.is_v4_mapped() && to.v4().is_loopback();
    std::optional<socket>& one = sockets_[four ? 1 : to.is_loopback() ? 2 : 0];
    if (!one) {
      constexpr auto here = io::ipv4_address::from_octets(127, 0, 0, 1);
      const io::ipv6_address own = four               ? io::ipv6_address::mapped(here)
                                   : to.is_loopback() ? io::ipv6_address::loopback()
                                                      : io::ipv6_address::any();
      one.emplace(net_->bind({own, 0}));
      scope.start(listen(*one, scope.token()));
    }
    return *one;
  }

  task<void> look_up(std::uint16_t type, io::cancel_token stop) {
    const dns::result got = co_await names_->resolve(server_, type, stop);
    for (std::size_t i = 0; got.code == dns::status::ok && i < got.count; ++i)
      plan_.found(type == dns::type_a ? io::ipv6_address::mapped(got.v4(i)) : got.v6(i));
    if (got.code == dns::status::ok && got.count != 0)
      plan_.looked_up();
    else
      plan_.looked_up(why_no_address(got.code));
    wake();
  }

  // An answer is as long as a question; what may follow it is cut off and not looked at.
  task<void> listen(socket& on, io::cancel_token stop) {
    std::array<std::byte, 2 * packet_size> room;
    while (!stop.requested()) {
      bool heard = false;
      try {
        const auto got = co_await on.receive_from(vtr::lease::borrow(room), stop);
        heard = got.status.has_value();
        if (heard) {
          plan_.heard(got.buffer.bytes(), got.status->source, net_->loop().now());
          wake();
        }
      } catch (const connection_failure&) { // `heard` says it, for all three
      } catch (const invalid_argument&) {
      } catch (const io_failure&) {
      }
      if (!heard) // an address that refuses, for one, which anybody can say
        co_await io::pause_until(net_->loop(), net_->loop().now() + failure_pause, stop);
    }
  }
  static constexpr time::duration failure_pause = time::milliseconds(10);

  void wake() noexcept {
    if (nap_)
      nap_->source().request_cancel();
  }

  Network* net_;
  Names* names_;
  const char* server_;
  asking plan_;
  std::optional<io::linked_cancel_source> nap_; // while `run` waits
  std::array<std::optional<socket>, 3> sockets_{};
  bool done_ = false;
};

// `found`, or this machine's own trouble when the network knows one that explains it.
template <class Network>
[[nodiscard]] ask_error or_own_trouble(const Network& net, ask_error found) noexcept {
  const bool by_name = found == ask_error::names_silent || found == ask_error::names_failed;
  if (!by_name && found != ask_error::nobody_answers && found != ask_error::no_way)
    return found;
  std::optional<net::connect_error> told = net::trouble_of(net);
  if constexpr (requires { net.trouble(); })
    if (by_name) // trouble_of leaves out that there is no name server
      told = net.trouble();
  return told ? own(*told, found) : found;
}

template <class Answer, class Network, class Source>
task<std::optional<Answer>> ask_or_stop(Network& net, Source source, std::string_view server,
                                        ask_options how, io::cancel_token stop) {
  if (!how.valid())
    raise_ask_error(ask_error::bad_options);
  random::key secret{0, 0};
  if (!random::make_key(net.entropy(), secret))
    raise_ask_error(ask_error::no_random_numbers);
  const dns::host_text name(server); // it ends in a zero, which a resolver wants
  if (!name.c_str())
    raise_ask_error(ask_error::no_such_name);
  decltype(auto) names = source.open();
  asking_over call(net, names, name.c_str(), how, secret);
  co_await exec::with_scope(stop, [&](exec::open_scope& scope) { return call.run(scope); });
  if (!call.done())
    co_return std::nullopt;
  if (const std::optional<answer>& told = call.plan().result()) {
    if constexpr (has_wall_clock<Network>)
      co_return compare(*told, read_clock(net));
    else
      co_return *told;
  }
  const ask_error found = or_own_trouble(net, call.plan().why());
  if (found == ask_error::names_silent || found == ask_error::names_failed)
    net::raise_why_no_names(net);
  raise_ask_error(found);
}

template <class T>
task<T> never_stopped(task<std::optional<T>> work) {
  auto made = co_await std::move(work);
  co_return std::move(*made); // there was no token
}

} // namespace vtr::ntp::detail
