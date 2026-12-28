// net::service_browser: who offers a service in this computer's network, followed as it changes
// (decision 0261):
//
//   net::service_browser printers(net, net::kind::printers);     // or a type: "_http._tcp"
//   ... beside the program's work: printers.run(stop)
//   while (const auto news = co_await printers.next(stop))
//     std::println("{} {} at {}", describe(news->what), news->name,
//                  io::text(news->address).c_str());
//
// For a program that stays: it hears at once of what is switched on, and of what says goodbye. A
// program that wants one list takes net::find_services (vtr/neighbors/find_services.hpp).
//
// It asks on every link with neighbors, over IPv4 and IPv6, whichever come and go: a printer that
// is in two of them is one, and has gone when it has gone from both. It is made of a network, or
// of a net::machine_name, whose links it takes. On a machine without an operating system
// (vtr/net_config/service_browser.hpp) it is the same class.
//
// What it finds was said by strangers (vtr/neighbors/service.hpp). It keeps as many as they
// announce until memory runs out; where that may not be, `most` is the bound, and left_out() says
// how often one found no place. A printer with four types over both families takes 6,264 bytes.
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/detail/service_book.hpp>
#include <vtr/neighbors/run_waits.hpp>
#include <vtr/neighbors/service.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// How a service_browser goes about it.
struct browser_options {
  std::uint32_t most = mdns::no_limit; // services at once
  // The links to look on: the physical ones, if nothing is said. As name_options::links. One made
  // of a machine_name looks where that is, whatever is said here.
  link_choice links{};
};

// What a service_browser is made of: how it hears and asks there. For who brings a network: a
// specialization has
//   static exec::executor& loop(Source&) noexcept;
//   static random::key key(Source&);             // from entropy
//   static task<void> listen(auto& browser, Source&, link_choice, io::cancel_token stop);
// where listen() goes on until `stop`, whatever fails, and works through browser.book(),
// browser.has_news() and browser.trouble_is(). It may have
//   static bool address_may_come(Source&);       // the machine asks for its first address itself
template <class Source>
struct service_source;

// What a service_browser can be made of: a network with neighbors, or a name there.
template <class Source>
concept browsable = requires(Source& net) {
  { service_source<Source>::loop(net) } -> std::same_as<exec::executor&>;
  { service_source<Source>::key(net) } -> std::same_as<random::key>;
};

namespace detail {
// So many services are looked at before others in the program have their turn.
inline constexpr unsigned one_piece = 64;
} // namespace detail

// `Memory`: where what it finds is kept; the texts are in the default pool.
template <alloc::allocator Memory = alloc::default_pool>
class basic_service_browser : public run_waits {
public:
  // `net`, a network or a machine_name, must outlive this. Nothing goes out before run().
  // Throws: `invalid_argument` (mdns::text_error::service_type) for a type that is none, and for
  // `most` 0; `io_failure` when the network has no random numbers.
  template <browsable Source>
  basic_service_browser(Source& net, const service_kind& kind, const browser_options& options = {},
                        Memory memory = {})
      : run_waits(service_source<Source>::loop(net)), source_(&net), listen_(&listen_on<Source>),
        links_(options.links), book_(kind, options.most, service_source<Source>::key(net), memory) {
  }

  // Asks who offers the service, and goes on asking, ever more seldom, until `stop`. Without it
  // nothing is found. May run again after it has ended, one at a time.
  // Throws: `out_of_space` when there is no memory to begin. What goes wrong with the network is
  // tried again: trouble() tells it.
  task<void> run(io::cancel_token stop) {
    const running until_the_end(*this);
    co_await listen_(*this, source_, links_, stop);
  }

  // What was found, changed or went since the last call; waits until there is something. Nothing
  // is queued: one that came and went in between is not told of, one that changed twice is told
  // of once. One task calls it. `canceled` when `stop` is, or when run() has ended and there is
  // nothing more to tell.
  // Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<service_news>> next(io::cancel_token stop = {}) {
    const run_mark before = mark();
    // A long list is told, and made, with pauses for others.
    bool pause = ++calls_ % detail::one_piece == 0;
    while (true) {
      if (pause)
        co_await loop().yield();
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      const time::instant now = loop().now();
      pause = !book_.work(now, detail::one_piece);
      if (pause)
        continue;
      if (auto news = book_.take_news(!is_running()))
        co_return std::move(*news);
      if (ended_since(before))
        co_return std::unexpected(io::error::canceled);
      // A service whose time runs out is news too, and nobody says so.
      const time::instant due = book_.next_news(now);
      io::linked_cancel_source woken(stop);
      std::optional<exec::executor::deadline> timer;
      if (due != time::instant::max())
        timer.emplace(loop(), woken.source(), due);
      (void)co_await changed().wait(woken.token());
    }
  }
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  auto next(time::duration limit, io::cancel_token stop = {}) {
    return io::within(loop(), limit, stop,
                      [this](io::cancel_token either) { return next(either); });
  }

  // Calls `visit(const service&)` for each that is there, whether next() has told of it or not:
  // for who draws the whole list anew. `visit` must not call the browser.
  template <class Visit>
  void each(Visit visit) {
    (void)book_.work(loop().now(), std::numeric_limits<unsigned>::max());
    book_.each(std::move(visit));
  }

  // What stands in the way: `none` while it hears on one link at least, and the last question went
  // out there. next() does not end for it.
  [[nodiscard]] mdns::trouble trouble() const noexcept {
    return is_running() ? trouble_ : mdns::trouble::not_running;
  }
  // Over zero: something was announced that found no place, or no memory. How often, since this
  // was made: one that says so again counts again.
  [[nodiscard]] std::uint64_t left_out() const noexcept { return stats().left_out; }
  // Of all its links together.
  [[nodiscard]] mdns::browse_stats stats() const noexcept { return book_.stats(); }

  // For a service_source alone.
  [[nodiscard]] detail::service_book<Memory>& book() noexcept { return book_; }
  void has_news() noexcept { wake_all(changed()); }
  // Until the next has_news().
  auto news(io::cancel_token stop) noexcept { return changed().wait(stop); }
  void trouble_is(mdns::trouble now) noexcept { trouble_ = now; }

private:
  template <class Source>
  static task<void> listen_on(basic_service_browser& self, void* source, link_choice links,
                              io::cancel_token stop) {
    return service_source<Source>::listen(self, *static_cast<Source*>(source), links, stop);
  }

  void* source_;
  task<void> (*listen_)(basic_service_browser&, void*, link_choice, io::cancel_token);
  link_choice links_;
  mdns::trouble trouble_ = mdns::trouble::no_address;
  unsigned calls_ = 0; // of next()
  detail::service_book<Memory> book_;
};
using service_browser = basic_service_browser<>;

} // namespace vtr::net

#include <vtr/neighbors/detail/service_ears.hpp> // IWYU pragma: keep
