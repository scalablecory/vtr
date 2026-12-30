// net::service_browser and net::find_services on a computer without an operating system, with the
// lines that a program for a system has (vtr/neighbors/service_browser.hpp, find_services.hpp):
//
//   const auto printers = co_await net::find_services(net, net::kind::printers);  // a net::machine
//   net::service_browser printers(name, "_ipp._tcp");                    // or its machine_name
//
// Port 5353 is one here, and nobody shares it. A machine_name lends it to any number of browsers,
// and its run() must run beside theirs. One made of a net::machine takes the port while it runs:
// a second one, or one beside a machine_name, finds it taken, says so in trouble(), and tries
// again. For a stack without a net::machine there is lone_service_browser:
//
//   net::lone_service_browser printers(machine, loop, {.seed = secret, .type = "_ipp._tcp"});
//
// It looks over IPv4: the stack takes no part in the names of IPv6 (ff02::fb).
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/find_services.hpp> // IWYU pragma: export
#include <vtr/neighbors/service.hpp>
#include <vtr/neighbors/service_browser.hpp> // IWYU pragma: export
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/detail/cable_watch.hpp>
#include <vtr/net_config/detail/mdns_port.hpp>
#include <vtr/net_config/detail/message_buffers.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

namespace detail {

// How a service_browser hears and asks on a stack: through a port that somebody listens on. Lives
// in the frame of its service_source's listen().
template <class Browser>
class stack_ears : mdns_listener {
public:
  stack_ears(Browser& browser, mdns_port& port) noexcept
      : mdns_listener(port, told), browser_(&browser), loop_(&loop_of(port)) {}
  ~stack_ears() { leave(); }

  task<void> run(io::cancel_token stop) {
    while (!stop.requested()) {
      link_changed_ = false;
      const bool ready = match_link();
      time::instant wake = ready ? time::instant::max() : loop_->now() + time::seconds(1);
      if (at_) {
        // One reading for all that is compared: the clock moves on between two.
        time::instant now = loop_->now();
        while (browser_->book().next_question(*at_, now) <= now) {
          vtr::lease message = buffers().try_acquire();
          if (message.empty()) {
            failing_ = mdns::trouble::no_buffer;
            break;
          }
          const std::size_t room = std::min(message.spare().size(), largest_question);
          const std::size_t size =
              browser_->book().write_question(*at_, message.spare().first(room), now).size;
          // From a question on a service may be whole without what nobody answers: who waits for
          // news has another time to wait for.
          browser_->has_news();
          if (size == 0)
            break;
          message.commit(static_cast<std::uint32_t>(size));
          const auto sent = co_await send(std::move(message));
          // One that is lost is followed by the next.
          failing_ = sent.status ? mdns::trouble::none : mdns::trouble::not_sent;
          now = loop_->now();
        }
        browser_->trouble_is(failing_);
        wake = std::min(wake, browser_->book().next_question(*at_, now));
        if (wake <= now) // no buffer
          wake = now + time::seconds(1);
      }
      if (link_changed_) // while it sent
        continue;
      if (!ready)
        browser_->trouble_is(mdns::trouble::no_buffer);
      io::linked_cancel_source late(stop);
      std::optional<exec::executor::deadline> timer;
      if (wake != time::instant::max())
        timer.emplace(*loop_, late.source(), wake);
      (void)co_await browser_->news(late.token());
    }
  }

private:
  // Brings the book in line with the machine's address. False without memory for that.
  bool match_link() noexcept {
    const link_info link = own_link(returns_);
    if (link.ipv4.is_any()) {
      leave();
      browser_->trouble_is(mdns::trouble::no_address);
      return true;
    }
    try {
      if (!at_)
        at_ = browser_->book().open(link, loop_->now());
      else
        browser_->book().update(*at_, link, loop_->now());
    } catch (const vtr::out_of_space&) {
      browser_->trouble_is(mdns::trouble::no_buffer);
      return false;
    }
    return true; // run() says how it goes
  }
  void leave() noexcept {
    failing_ = mdns::trouble::none;
    if (at_)
      browser_->book().close(*at_, loop_->now());
    at_.reset();
  }

  static void heard(mdns_listener& self, std::span<const std::byte> message,
                    io::ipv4_address from) noexcept {
    auto& ears = static_cast<stack_ears&>(self);
    if (!ears.at_)
      return;
    ears.browser_->book().heard(*ears.at_, message, io::ipv6_address::mapped(from),
                                ears.loop_->now());
    ears.browser_->has_news();
  }
  static void moved(mdns_listener& self, bool returned) noexcept {
    auto& ears = static_cast<stack_ears&>(self);
    ears.returns_ += returned ? 1 : 0;
    ears.link_changed_ = true;
    ears.browser_->has_news();
  }
  static constexpr mdns_listener::calls told{&heard, &moved};
  static constexpr std::size_t largest_question = 1440; // goes out in one piece (RFC 6762 17)

  Browser* browser_;
  exec::executor* loop_;
  mdns::trouble failing_ = mdns::trouble::none; // what became of the last question
  std::optional<std::size_t> at_; // the link's place in the book, while there is an address
  std::uint32_t returns_ = 0;     // link_info's
  bool link_changed_ = false;     // since the last match_link()
};

// Port 5353 for browsers alone, on a machine without a machine_name.
template <alloc::allocator Pages>
class browsers_port : message_buffers<Pages>, public mdns_port {
  using buffers_part = message_buffers<Pages>;

public:
  // Throws: as mdns_port.
  browsers_port(stack& machine, exec::executor& loop, const random::key& seed, Pages pages = {})
      : buffers_part(pages), mdns_port(machine, loop, buffers_part::pool(), seed), loop_(&loop) {}

  // Hears for the browsers, until `stop`.
  task<void> listen(io::cancel_token stop) {
    io::ipv4_address own = this->machine().interface().address;
    while (!stop.requested()) {
      // The stack does not tell when it gets an address, so it is looked at each second.
      const time::instant look = loop_->now() + time::seconds(1);
      if (const io::ipv4_address now = this->machine().interface().address; now != own) {
        own = now;
        this->tell_address();
      }
      vtr::lease buffer = buffers_part::pool().try_acquire();
      if (buffer.empty()) { // the messages wait in the stack
        (void)co_await loop_->sleep_until(look, stop);
        continue;
      }
      io::linked_cancel_source late(stop);
      exec::executor::deadline timer(*loop_, late.source(), look);
      const auto got = co_await this->socket().receive_from(std::move(buffer), late.token());
      if (!got.status) { // the second is over; or the stack fails, and that is waited out
        (void)co_await loop_->sleep_until(look, stop);
        continue;
      }
      const io::ipv4_endpoint from = got.status->source;
      if (got.status->destination == mdns::group && from.port() == mdns::port)
        this->tell_heard(got.buffer.bytes(), from.address());
    }
  }

private:
  exec::executor* loop_;
};

} // namespace detail

// A machine_name on a stack, whose run() hears for its browsers; or a lone browser's port.
template <std::derived_from<detail::mdns_port> Port>
struct service_source<Port> {
  static exec::executor& loop(Port& port) noexcept { return port.port_loop(); }
  static random::key key(Port& port) noexcept { return port.port_key(); }
  static bool address_may_come(Port& port) noexcept {
    if constexpr (requires { port.has_cable(); })
      return port.has_cable();
    return true;
  }
  template <class Browser>
  static task<void> listen(Browser& browser, Port& port, link_choice, io::cancel_token stop) {
    detail::stack_ears<Browser> ears(browser, port);
    co_await ears.run(stop);
  }
};

// A net::machine: the browser takes the port for as long as it runs.
template <machine_card Card>
struct service_source<machine<Card>> {
  static constexpr time::duration retry_after = time::seconds(5);

  static exec::executor& loop(machine<Card>& net) noexcept { return net.loop(); }
  static random::key key(machine<Card>& net) { return random::make_key(net.entropy()); }
  static bool address_may_come(machine<Card>& net) noexcept { return net.has_cable(); }
  template <class Browser>
  static task<void> listen(Browser& browser, machine<Card>& net, link_choice,
                           io::cancel_token stop) {
    while (!stop.requested()) {
      mdns::trouble why = mdns::trouble::not_sent;
      try {
        co_await with_port(browser, net, stop);
      } catch (const vtr::state_conflict&) {
        why = mdns::trouble::port_taken;
      } catch (const vtr::out_of_space&) {
        why = mdns::trouble::no_buffer;
      } catch (const std::bad_alloc&) {
        why = mdns::trouble::no_buffer;
      }
      if (stop.requested())
        break;
      browser.trouble_is(why);
      (void)co_await net.loop().sleep_for(retry_after, stop);
    }
  }

private:
  template <class Browser>
  static task<void> with_port(Browser& browser, machine<Card>& net, io::cancel_token stop) {
    detail::browsers_port<alloc::pages> port(net.tcp_ip(), net.loop(),
                                             random::make_key(net.entropy()));
    detail::stack_ears<Browser> ears(browser, port);
    io::linked_cancel_source both(stop);
    co_await exec::when_all(
        both.source(), ears.run(both.token()), port.listen(both.token()),
        detail::each_time_cable_is_in(net, [&port] { port.tell_returned(); }, both.token()));
  }
};
// The same on one of a machine's cores (every_core.hpp).
template <detail::made_from_machine Net>
struct service_source<Net> : service_source<machine<typename Net::card_type>> {};

// What a lone_service_browser looks for.
struct lone_browser_config {
  // Keys the generator of the random delays. From the platform entropy source; no default.
  random::key seed;
  service_kind type;                   // "_ipp._tcp", or a kind
  std::uint32_t most = mdns::no_limit; // services at once

  // Whether `type` is one, or a few, and `most` is not 0.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return most != 0 && mdns::service_types(type.types).valid();
  }
};

// A service_browser with port 5353 for itself, for a stack that has no machine_name.
// `Pages`: where the messages' buffers come from.
template <alloc::allocator Memory = alloc::default_pool, alloc::allocator Pages = alloc::pages>
class basic_lone_service_browser : public detail::browsers_port<Pages>,
                                   public basic_service_browser<Memory> {
  using port = detail::browsers_port<Pages>;
  using browser = basic_service_browser<Memory>;

public:
  // `machine` and `loop` must outlive this.
  // Throws: as basic_service_browser; `state_conflict` (`address_in_use`) when port 5353 is
  // taken, by a machine_name for one; `out_of_space` when the stack has no place for a socket
  // or a group.
  basic_lone_service_browser(stack& machine, exec::executor& loop,
                             const lone_browser_config& config, Memory memory = {},
                             Pages pages = {})
      : port(machine, loop, config.seed, pages),
        browser(static_cast<port&>(*this), config.type, {.most = config.most}, memory) {}

  // As basic_service_browser's.
  task<void> run(io::cancel_token stop) {
    io::linked_cancel_source both(stop);
    co_await exec::when_all(both.source(), browser::run(both.token()), this->listen(both.token()));
  }
};
using lone_service_browser = basic_lone_service_browser<>;

} // namespace vtr::net
