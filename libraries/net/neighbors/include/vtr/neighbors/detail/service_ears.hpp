// How a service_browser hears and asks on a network with links: a socket for the groups of
// multicast DNS on each, for as long as the link is there.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/neighbors/service_browser.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// Lives in the frame of listen(), whose tasks it starts.
template <class Browser, class Network>
class service_ears {
public:
  // After so long a link is tried again that could not be used. Less than what is known there is
  // believed without being heard.
  static constexpr time::duration retry_after = time::seconds(5);
  // What a neighbor may send, and what a question may have to go out in one piece (17).
  static constexpr std::size_t largest_message = 9000, largest_question = 1440;

  service_ears(Browser& browser, Network& net)
      : browser_(&browser), net_(&net), loop_(&net.loop()), own_(random::make_key(net.entropy())),
        pool_(largest_message) {}

  task<void> listen(link_choice links, io::cancel_token stop) {
    while (!stop.requested()) {
      mdns::trouble why = mdns::trouble::no_address;
      try {
        auto around = net_->neighborhood(links);
        browser_->trouble_is(why);
        co_await exec::with_scope(
            stop, [&](exec::open_scope& scope) { return keep_links(around, scope); });
      } catch (const vtr::out_of_space&) {
        why = mdns::trouble::no_buffer;
      } catch (const std::bad_alloc&) {
        why = mdns::trouble::no_buffer;
      } catch (const vtr::failure&) {
        why = mdns::trouble::not_allowed;
      }
      if (stop.requested())
        break;
      browser_->trouble_is(why);
      (void)co_await loop_->sleep_for(retry_after, stop);
    }
  }

private:
  using neighborhood_type = neighborhood_of<Network>;

  // A link that there is, or whose task has not ended yet.
  struct place {
    link_info link{};  // as it is now; number 0: the place is free
    bool busy = false; // on_link() runs
    bool gone = false; // the link is no more, and on_link() is to end
    bool poked = false;
    io::cancel_source* waiting = nullptr;    // on_link() waits for a message
    mdns::trouble why = mdns::trouble::none; // busy: of the last message, sent or received
    std::array<bool, 2> asks{}; // busy: the last question over IPv4, and over IPv6, went out
    time::instant again{};      // not busy: when it is tried next
  };
  // on_link() looks at its place anew.
  static void poke(place& at) noexcept {
    at.poked = true;
    if (at.waiting != nullptr)
      at.waiting->request_cancel();
  }

  // Follows the links: listens on each that comes, and ends on each that goes.
  task<void> keep_links(neighborhood_type& around, exec::open_scope& scope) {
    places_ = {};
    const wake_ends at_end{this};
    std::uint32_t sleeps = around.sleeps();
    while (!scope.token().requested()) {
      io::linked_cancel_source woken(scope.token());
      wake_ = &woken.source(); // before: what fails at once is tried again too
      const time::instant again = match_links(around, scope);
      if (const std::uint32_t slept = around.sleeps(); std::exchange(sleeps, slept) != slept) {
        browser_->book().slept(loop_->now()); // (RFC 6762 10.4)
        for (place& at : places_)
          poke(at);
        browser_->has_news();
      }
      say_trouble();
      std::optional<exec::executor::deadline> timer;
      if (again != time::instant::max())
        timer.emplace(*loop_, woken.source(), again);
      (void)co_await around.changed(woken.token());
      wake_ = nullptr;
    }
  }

  // However keep_links() ends: nothing waits.
  struct wake_ends {
    service_ears* ears;
    ~wake_ends() { ears->wake_ = nullptr; }
  };

  // Brings the places in line with the links that there are now. When to look again, without a
  // change: for a link that could not be used.
  time::instant match_links(neighborhood_type& around, exec::open_scope& scope) {
    std::array<link_info, max_links> links{};
    const std::size_t count = std::min(around.links(links), links.size());
    const std::span<const link_info> there(links.data(), count);
    const auto number = [](const place& at) { return at.link.number; };
    for (place& at : places_) {
      if (at.link.number == 0 || std::ranges::contains(there, at.link.number, &link_info::number))
        continue;
      if (at.busy) {
        at.gone = true;
        poke(at);
      } else {
        at = {};
      }
    }
    time::instant next = time::instant::max();
    const time::instant now = loop_->now();
    for (const link_info& link : there) {
      auto at = std::ranges::find(places_, link.number, number);
      if (at == places_.end())
        at = std::ranges::find(places_, 0u, number);
      if (at == places_.end())
        break; // the end of one that went wakes us
      const bool other = at->link != link;
      if (at->busy) {
        if (!at->gone && other) { // else its end wakes us, and it starts anew
          at->link = link;
          poke(*at);
        }
        continue;
      }
      at->link = link;
      if (at->again <= now)
        start(*at, around, scope);
      if (!at->busy)
        next = std::min(next, at->again);
    }
    return next;
  }
  void start(place& at, neighborhood_type& around, exec::open_scope& scope) {
    try {
      scope.start(on_link(at, around, scope.token()));
    } catch (const vtr::out_of_space&) {
      fails(at, mdns::trouble::no_buffer);
    } catch (const std::bad_alloc&) {
      fails(at, mdns::trouble::no_buffer);
    }
  }
  void fails(place& at, mdns::trouble why) noexcept {
    at.why = why;
    at.again = loop_->now() + retry_after;
  }
  // The trouble of a link counts while there is none without; that of one that is used before that
  // of one that could not be.
  void say_trouble() noexcept {
    mdns::trouble why = mdns::trouble::no_address;
    bool used = false;
    for (const place& at : places_) {
      if (at.link.number == 0)
        continue;
      if (at.busy && at.why == mdns::trouble::none) {
        why = mdns::trouble::none;
        break;
      }
      if (why == mdns::trouble::no_address || (at.busy && !used))
        why = at.why;
      used = used || at.busy;
    }
    browser_->trouble_is(why);
  }
  void now_is(place& at, mdns::trouble why) noexcept {
    if (std::exchange(at.why, why) != why)
      say_trouble();
  }

  // One link, until `stop` or until it goes.
  task<void> on_link(place& at, neighborhood_type& around, io::cancel_token stop) {
    using enum mdns::trouble;
    at.busy = true;
    at.gone = false;
    at.why = none;
    at.asks = {true, true}; // until one does not
    mdns::trouble why = none;
    try {
      auto socket = around.join(at.link.number);
      const opened here(*this, at.link);
      browser_->has_news();
      co_await converse(at, here.index, socket, stop);
    } catch (const vtr::state_conflict& e) {
      why = e.is(vtr::errc::not_found) ? no_address : port_taken;
    } catch (const vtr::out_of_space&) {
      why = no_buffer;
    } catch (const std::bad_alloc&) {
      why = no_buffer;
    } catch (const vtr::io_failure& e) {
      why = e.is(neighborhood_error::not_allowed) ? not_allowed : not_sent;
    } catch (const vtr::failure&) {
      why = not_sent;
    }
    at.busy = false;
    if (at.gone)
      at = {};
    else
      fails(at, why);
    browser_->has_news();
    if (wake_ != nullptr)
      wake_->request_cancel();
  }
  // The link's place in the book, however on_link() ends.
  struct opened {
    opened(service_ears& of, const link_info& link)
        : ears(&of), index(of.browser_->book().open(link, of.loop_->now())) {}
    opened(const opened&) = delete;
    opened& operator=(const opened&) = delete;
    ~opened() { ears->browser_->book().close(index, ears->loop_->now()); }
    service_ears* ears;
    std::size_t index;
  };

  // Asks what is due and hears what is said.
  template <class Socket>
  task<void> converse(place& at, std::size_t index, Socket& socket, io::cancel_token stop) {
    auto& book = browser_->book();
    bool deaf = false; // the last message could not be received
    while (!stop.requested() && !at.gone) {
      at.poked = false;
      time::instant now = loop_->now();
      book.update(index, at.link, now);
      vtr::lease buffer = pool_.try_acquire();
      while (!buffer.empty() && book.next_question(index, now) <= now) {
        const auto question =
            book.write_question(index, buffer.spare().first(largest_question), now);
        // From a question on a service may be whole without what nobody answers: who waits for news
        // has another time to wait for.
        browser_->has_news();
        if (question.size == 0)
          break;
        buffer.commit(static_cast<std::uint32_t>(question.size));
        own_.sent(buffer.bytes(), index_of(at), now);
        const bool sent = co_await send(socket, std::move(buffer), question.ipv6, stop);
        if (!stop.requested() && !deaf) {
          at.asks[question.ipv6 ? 1 : 0] = sent;
          now_is(at, can_ask(at) ? mdns::trouble::none : mdns::trouble::not_sent);
        }
        buffer = pool_.try_acquire();
        now = loop_->now();
      }
      if (buffer.empty()) { // the messages wait in the socket
        now_is(at, mdns::trouble::no_buffer);
        (void)co_await loop_->sleep_for(time::seconds(1), stop);
        continue;
      }
      if (!deaf)
        now_is(at, can_ask(at) ? mdns::trouble::none : mdns::trouble::not_sent);
      if (at.poked)
        continue;
      bool failed = false;
      {
        io::linked_cancel_source woken(stop);
        std::optional<exec::executor::deadline> timer;
        if (const time::instant due = book.next_question(index, now); due != time::instant::max())
          timer.emplace(*loop_, woken.source(), due);
        at.waiting = &woken.source();
        const waiting_ends at_end{&at};
        const auto got = co_await socket.receive_from(std::move(buffer), woken.token());
        if (got.status)
          heard(at, index, *got.status, got.buffer.bytes());
        else
          failed = got.status.error() != io::error::canceled;
      }
      deaf = failed;
      if (failed) {
        now_is(at, mdns::trouble::not_sent);
        (void)co_await loop_->sleep_for(time::seconds(1), stop);
      }
    }
  }
  // Whether a question goes out over one of the families that the link has.
  static bool can_ask(const place& at) noexcept {
    return (at.asks[0] && !at.link.ipv4.is_any()) || (at.asks[1] && at.link.ipv6_count != 0);
  }
  struct waiting_ends {
    place* at;
    ~waiting_ends() { at->waiting = nullptr; }
  };

  // False when it did not go out: as one that was lost, the next question follows it (5.2).
  template <class Socket>
  task<bool> send(Socket& socket, vtr::lease message, bool ipv6, io::cancel_token stop) {
    const io::ipv6_address group = ipv6 ? mdns::group6 : io::ipv6_address::mapped(mdns::group);
    try {
      const auto sent = co_await socket.send_to(std::move(message), {group, mdns::port}, stop);
      co_return sent.status.has_value();
    } catch (const vtr::failure&) {
      co_return false;
    }
  }

  void heard(const place& at, std::size_t index, const io::datagram_info<io::ipv6_endpoint>& got,
             std::span<const std::byte> message) noexcept {
    // From another port it is no answer (6), and its question is answered to that port alone.
    if (got.source.port() != mdns::port || !at.link.reaches(got.source.address()))
      return; // (11)
    // A question that came to this machine alone is none that all hear the answer to (7.3).
    const io::ipv6_address& to = got.destination;
    if (to != io::ipv6_address{} && !to.is_multicast() &&
        !(to.is_v4_mapped() && to.v4().is_multicast()))
      return;
    const time::instant now = loop_->now();
    if (is_own(got.source.address()) && own_.heard(message, index_of(at), now) != mdns::echo::no)
      return;
    browser_->book().heard(index, message, got.source.address(), now);
    browser_->has_news();
  }
  // Whether this machine has the address, on any link: two links may be one cable (14).
  [[nodiscard]] bool is_own(const io::ipv6_address& address) const noexcept {
    return std::ranges::any_of(places_, [&](const place& at) { return at.link.has(address); });
  }
  [[nodiscard]] unsigned index_of(const place& at) const noexcept {
    return static_cast<unsigned>(&at - places_.data());
  }

  Browser* browser_;
  Network* net_;
  exec::executor* loop_;
  io::cancel_source* wake_ = nullptr; // the wait of keep_links
  std::array<place, max_links> places_{};
  mdns::own_messages own_;
  paged_buffer_pool<alloc::pages> pool_;
};

} // namespace vtr::net::detail

namespace vtr::net {

// Every network that has a neighborhood.
template <has_neighborhood Network>
struct service_source<Network> {
  static exec::executor& loop(Network& net) noexcept { return net.loop(); }
  static random::key key(Network& net) { return random::make_key(net.entropy()); }
  template <class Browser>
  static task<void> listen(Browser& browser, Network& net, link_choice links,
                           io::cancel_token stop) {
    detail::service_ears<Browser, Network> ears(browser, net);
    co_await ears.listen(links, stop);
  }
};

// A name on such a network: its links, with sockets of its own.
template <std::size_t Services, alloc::allocator Pages, has_neighborhood Network>
struct service_source<machine_name<Services, Pages, Network>> {
  using name_type = machine_name<Services, Pages, Network>;
  static exec::executor& loop(name_type& name) noexcept { return name.net_->loop(); }
  static random::key key(name_type& name) { return random::make_key(name.net_->entropy()); }
  template <class Browser>
  static task<void> listen(Browser& browser, name_type& name, link_choice, io::cancel_token stop) {
    detail::service_ears<Browser, Network> ears(browser, *name.net_);
    co_await ears.listen(name.choice_, stop);
  }
};

} // namespace vtr::net
