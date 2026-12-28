// What the resolvers that take their name servers from the machine have in common:
// net::resolver from its addresses, and the system_resolvers of dns-linux and dns-windows from
// the system's settings. A base for these three, not a resolver for a program: for servers of
// its own a program has dns::resolver.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/detail/same_question.hpp>
#include <vtr/dns/detail/shared_ports.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns {

// The sockets, the buffers, the list of servers and the calls. Who derives from it has
// `look_up(host_text, type, stop)`, a task of a dns::result or of a type derived from it, and
// makes this its friend. `Order` is silent_last or silent_last_renewed (server_order.hpp).
template <class Sockets, class Streams, io::timer_service Timers, class Order = silent_last>
class machine_resolver {
  using ports_type = detail::shared_ports<Sockets, Timers>;
  using resolver_type = resolver<ports_type, Timers, 8, alloc::default_pool, Streams, Order>;
  static_assert(resolver_type::shares_ports);

public:
  using endpoint = typename resolver_type::endpoint;

  machine_resolver(const machine_resolver&) = delete;
  machine_resolver& operator=(const machine_resolver&) = delete;

  // The addresses of `host`, whose text is copied here. How it ended is `code`, and a failure
  // to find an address is no exception. Throws: out_of_space for a frame.
  template <class Self>
  auto resolve(this Self& self, std::string_view host, family kind, io::cancel_token stop = {}) {
    return self.look_up(host_text(host), record_type(kind), stop);
  }
  // At most `limit` long: `timed_out` then, and `canceled` when `stop` came first. Awaited at
  // once.
  template <class Self>
  auto resolve(this Self& self, std::string_view host, family kind, time::duration limit,
               io::cancel_token stop = {}) {
    return io::within(*self.timers_, limit, stop,
                      [&](io::cancel_token either) { return self.resolve(host, kind, either); });
  }
  // The form that dns::connector calls, with type_a or type_aaaa.
  template <class Self>
  auto resolve(this Self& self, const char* host, std::uint16_t type, io::cancel_token stop) {
    return self.look_up(host_text(host ? std::string_view(host) : std::string_view()), type, stop);
  }

  // Forgets what the servers said, and which of them were silent: for a network that is back.
  void flush() noexcept {
    questions_.other_network();
    resolver_.flush();
  }
  // The servers in the order that they are asked in, a silent one aside.
  [[nodiscard]] std::span<const endpoint> servers() const noexcept {
    return std::span(servers_).first(server_count_);
  }
  [[nodiscard]] const resolver_stats& stats() const noexcept { return resolver_.stats(); }

protected:
  static constexpr std::size_t max_servers = resolver_type::max_servers;
  using server_list = std::array<endpoint, max_servers>;

  // Counts a lookup while it is under way, whichever way it ends.
  class counted {
  public:
    explicit counted(machine_resolver& of) noexcept : count_(of.lookups_) { ++count_; }
    counted(const counted&) = delete;
    counted& operator=(const counted&) = delete;
    ~counted() { --count_; }

  private:
    unsigned& count_;
  };

  // `timers` outlives this. An answer over TCP has to fit into `buffer_size` bytes; over UDP it
  // is 512 at most. Its lookups never have more than `most_ports` UDP sockets open; with fewer
  // than two for each server a port may take questions without end (detail/shared_ports.hpp).
  machine_resolver(Timers& timers, Sockets sockets, Streams streams, const random::key& seed,
                   std::uint32_t buffer_size, std::size_t most_ports = detail::usual_ports)
      : timers_(&timers), sockets_(std::move(sockets), timers, most_ports),
        streams_(std::move(streams)), buffers_(buffer_size),
        resolver_(sockets_, streams_, timers, buffers_, {.seed = seed}) {}
  // Its lookups have ended before.
  ~machine_resolver() { VTR_ASSERT(lookups_ == 0); }

  [[nodiscard]] Timers& timers() const noexcept { return *timers_; }
  [[nodiscard]] time::instant now() const noexcept { return timers_->now(); }
  [[nodiscard]] const Sockets& sockets() const noexcept { return sockets_.source(); }
  [[nodiscard]] random::key secret_for(std::uint64_t purpose) const noexcept {
    return resolver_.secret_for(purpose);
  }

  // Servers other than those that it has are asked from now on, and what the old ones said is
  // forgotten; the same ones change nothing.
  void take_servers(std::span<const endpoint> now) noexcept {
    if (std::ranges::equal(now, servers()))
      return;
    std::ranges::copy(now, servers_.begin());
    server_count_ = now.size();
    questions_.other_network();
    sockets_.share_among(server_count_);
    resolver_.set_servers(servers());
  }

  // `look(who)` is called before each question of a lookup, and may call take_servers.
  void look_before_each(void (*look)(void* who) noexcept, void* who) noexcept
    requires std::is_same_v<Order, silent_last_renewed>
  {
    resolver_.look_before_each(look, who);
  }

  // What is known of `host` without a server (known_here), for a type that is an address's.
  // `hosts` is a hosts file's text or a followed_hosts.
  template <class Hosts = std::string_view>
  [[nodiscard]] std::optional<result> known(const host_text& host, std::uint16_t type,
                                            const Hosts& hosts) const noexcept {
    if (!host.c_str() || (type != type_a && type != type_aaaa))
      return std::nullopt;
    return known_here(host.view(), type == type_a ? family::ipv4 : family::ipv6, hosts, now());
  }
  // Asks the servers, or waits for what another lookup is told that asks them the same. `host`
  // outlives the task.
  vtr::task<result> ask(const host_text& host, std::uint16_t type, io::cancel_token stop) {
    return questions_.find(host.view(), type) == nullptr ? ask_alone(host, type, stop)
                                                         : ask_with_another(host, type, stop);
  }

private:
  vtr::task<result> ask_alone(const host_text& host, std::uint16_t type, io::cancel_token stop) {
    detail::same_questions::lookup mine(questions_, host.view(), type, now());
    mine.asks(now());
    const result found = co_await resolver_.resolve(host.c_str(), type, stop);
    if (found.code != status::canceled)
      mine.tell(found, now());
    co_return found;
  }
  // When the other lookup ends without an answer for this one, the question may pass to it.
  vtr::task<result> ask_with_another(const host_text& host, std::uint16_t type,
                                     io::cancel_token stop) {
    detail::same_questions::lookup mine(questions_, host.view(), type, now());
    {
      io::linked_cancel_source wake(stop);
      questions_.find(host.view(), type)->join(mine, wake.source());
      co_await io::pause_until(*timers_, time::instant::max(), wake.token());
    }
    if (mine.told())
      co_return *mine.told();
    if (now() < mine.not_before() && !stop.requested())
      co_await io::pause_until(*timers_, mine.not_before(), stop);
    if (stop.requested()) {
      result given_up;
      given_up.type = type;
      given_up.code = status::canceled;
      co_return given_up;
    }
    mine.asks(now());
    const result found = co_await resolver_.resolve(host.c_str(), type, stop);
    if (found.code != status::canceled)
      mine.tell(found, now());
    co_return found;
  }

  Timers* timers_;
  server_list servers_{};
  std::size_t server_count_ = 0;
  unsigned lookups_ = 0;             // under way
  detail::same_questions questions_; // of the lookups under way
  ports_type sockets_;
  Streams streams_;
  paged_buffer_pool<> buffers_;
  resolver_type resolver_;
};

} // namespace vtr::dns
