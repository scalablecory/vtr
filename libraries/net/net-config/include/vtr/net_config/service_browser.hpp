// net::service_browser: who offers a service on this network, followed as it changes, for a
// machine on the native stack (decision 0244):
//
//   net::service_browser printers(names, "_ipp._tcp");   // names: the net::machine_name
//   ... beside the program's work: printers.run(stop)
//   while (const auto news = co_await printers.next(stop))
//     show(describe(news->what), news->name, news->address, news->port);
//
// A machine_name has any number of them, one for each type. For a machine without a name there
// is lone_service_browser, which has the port itself:
//
//   net::lone_service_browser printers(machine, loop, {.seed = secret, .type = "_ipp._tcp"});
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/detail/mdns_port.hpp>
#include <vtr/net_config/detail/message_buffers.hpp>
#include <vtr/net_config/detail/run_waits.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// How much a service_browser keeps.
struct browser_limits {
  std::uint16_t most = 32; // services at once, about 450 bytes each, taken when one is found
};

// `Memory`: where the services that it finds are kept.
template <alloc::allocator Memory = alloc::default_pool>
class basic_service_browser : public detail::run_waits, detail::mdns_listener {
public:
  // `names`, a machine_name, must outlive this, and its run() must run beside this one's.
  // `type` is "_name._tcp" or "_name._udp", and copied.
  // Throws: `invalid_argument` (mdns::text_error::service_type) for a type that is none, and
  // for `most` 0.
  basic_service_browser(detail::mdns_port& names, const char* type, browser_limits limits = {},
                        Memory memory = {})
      : run_waits(loop_of(names)), mdns_listener(names, told),
        table_({.seed = new_key(names), .type = type, .most = limits.most}, loop().now(), memory) {}

  // Asks who offers the service, and goes on asking, ever more seldom, until `stop`. Without
  // it nothing is found. May run again after it has ended, one at a time.
  // Throws: `out_of_space` when there is no memory for a frame. Every wait ends then.
  task<void> run(io::cancel_token stop) {
    const running until_the_end(*this);
    while (!stop.requested()) {
      const io::ipv4_address address = own_address();
      if (address != asked_from_) { // another network, or the first
        asked_from_ = address;
        table_.ask_anew(loop().now());
      }
      time::instant wake = time::instant::max();
      // One reading for all that is compared: the clock moves on between two.
      time::instant now = loop().now();
      if (!address.is_any()) {
        while (table_.next_question(now) <= now) {
          vtr::lease message = buffers().try_acquire();
          const std::size_t size =
              message.empty() ? 0 : table_.write_question(message.spare(), now);
          if (size == 0)
            break;
          message.commit(static_cast<std::uint32_t>(size));
          (void)co_await send(std::move(message)); // one that is lost is followed by the next
          now = loop().now();
        }
        wake = table_.next_question(now);
        if (wake <= now) // no buffer
          wake = now + time::seconds(1);
      }
      // One whose time runs out is news. What nobody has taken yet waits for whoever calls.
      if (const time::instant news = table_.next_news(now); news > now)
        wake = std::min(wake, news);
      io::linked_cancel_source late(stop);
      std::optional<exec::executor::deadline> timer;
      if (wake != time::instant::max())
        timer.emplace(loop(), late.source(), wake);
      if (const auto woken = co_await changed().wait(late.token()); !woken)
        detail::wake_all(changed()); // the time came: next() may have something
    }
  }

  // What came, moved or went since the last call; waits until there is something. A service
  // that came and went in between is not told of. One task calls it. `canceled` when `stop` is,
  // or when run() has ended and there is nothing more to tell.
  // Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<mdns::service_news>> next(io::cancel_token stop = {}) {
    const run_mark before = mark();
    while (true) {
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      if (const auto news = table_.take_news(loop().now()))
        co_return *news;
      if (ended_since(before))
        co_return std::unexpected(io::error::canceled);
      (void)co_await changed().wait(stop);
    }
  }
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  auto next(time::duration limit, io::cancel_token stop = {}) {
    return io::within(loop(), limit, stop,
                      [this](io::cancel_token either) { return next(either); });
  }

  // Calls `visit(const mdns::service_news&)` for each service that is there, whether next()
  // has told of it or not: for who draws the whole list anew.
  template <class Visit>
  void each(Visit visit) const {
    table_.each(loop().now(), std::move(visit));
  }
  // How often a service was announced that found no place, or no memory.
  [[nodiscard]] std::uint64_t left_out() const noexcept { return table_.stats().left_out; }
  [[nodiscard]] const mdns::browse_stats& stats() const noexcept { return table_.stats(); }

private:
  static void heard(detail::mdns_listener& self, std::span<const std::byte> message,
                    io::ipv4_address from) noexcept {
    auto& browser = static_cast<basic_service_browser&>(self);
    browser.table_.heard(message, io::ipv6_address::mapped(from), browser.loop().now());
    detail::wake_all(browser.changed());
  }
  static void address_changed(detail::mdns_listener& self) noexcept {
    detail::wake_all(static_cast<basic_service_browser&>(self).changed());
  }
  static constexpr detail::mdns_listener::calls told{&heard, &address_changed};

  mdns::browse_table<Memory> table_;
  io::ipv4_address asked_from_{}; // the machine's address when the type was asked for anew
};
using service_browser = basic_service_browser<>;

// A service_browser with port 5353 for itself, for a machine that has no machine_name.
// `Pages`: where the messages' buffers come from.
template <alloc::allocator Memory = alloc::default_pool, alloc::allocator Pages = alloc::pages>
class basic_lone_service_browser : detail::message_buffers<Pages>,
                                   public detail::mdns_port,
                                   public basic_service_browser<Memory> {
  using buffers_part = detail::message_buffers<Pages>;
  using browser = basic_service_browser<Memory>;

public:
  // `machine` and `loop` must outlive this. `config` has the seed, from the machine's entropy
  // source, the type and how many services are kept.
  // Throws: as basic_service_browser; `state_conflict` (`address_in_use`) when port 5353 is
  // taken, by a machine_name for one; `out_of_space` when the stack has no place for a socket
  // or a group.
  basic_lone_service_browser(stack& machine, exec::executor& loop,
                             const mdns::browse_config& config, Memory memory = {},
                             Pages pages = {})
      : buffers_part(pages), detail::mdns_port(machine, loop, buffers_part::pool(), config.seed),
        browser(static_cast<detail::mdns_port&>(*this), config.type, {.most = config.most},
                memory) {}

  // As basic_service_browser's.
  task<void> run(io::cancel_token stop) {
    io::linked_cancel_source both(stop);
    co_await exec::when_all(both.source(), browser::run(both.token()), listen(both.token()));
  }

private:
  task<void> listen(io::cancel_token stop) {
    io::ipv4_address own = machine().interface().address;
    while (!stop.requested()) {
      // The stack does not tell when it gets an address, so it is looked at each second.
      const time::instant look = this->loop().now() + time::seconds(1);
      if (const io::ipv4_address now = machine().interface().address; now != own) {
        own = now;
        tell_address();
      }
      vtr::lease buffer = buffers_part::pool().try_acquire();
      if (buffer.empty()) { // the messages wait in the stack
        (void)co_await this->loop().sleep_until(look, stop);
        continue;
      }
      io::linked_cancel_source late(stop);
      exec::executor::deadline timer(this->loop(), late.source(), look);
      const auto got = co_await socket().receive_from(std::move(buffer), late.token());
      if (!got.status) { // the second is over; or the stack fails, and that is waited out
        (void)co_await this->loop().sleep_until(look, stop);
        continue;
      }
      const io::ipv4_endpoint from = got.status->source;
      if (got.status->destination == mdns::group && from.port() == mdns::port)
        tell_heard(got.buffer.bytes(), from.address());
    }
  }
};
using lone_service_browser = basic_lone_service_browser<>;

} // namespace vtr::net
