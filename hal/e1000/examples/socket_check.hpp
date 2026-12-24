// Checks a network socket in the wall: is there a cable with something at its other end, and does
// the router answer? For a network card that can say whether its cable is in, and without an
// address of our own.
#pragma once

#include <cstring>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/pools/buffer_pool.hpp>

// guide: check
enum class socket_state { dead, nobody_answers, good };

// Three times, a second apart: "who has this address?", to everybody on the cable.
template <class Card>
vtr::task<void> ask(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                    vtr::io::ipv4_address router, vtr::io::cancel_token stop) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  for (int i = 0; i < 3; ++i) {
    vtr::lease question = buffers.try_acquire();
    if (!question.empty()) {
      const std::span<std::byte> frame =
          question.append(ethernet::header_size + ethernet::arp_size);
      ethernet::write(frame, {everybody, card.mac(), ethernet::type_arp});
      ethernet::write_arp(frame.subspan(ethernet::header_size),
                          {ethernet::arp_op::request, card.mac(), {}, {}, router});
      (void)card.try_transmit(std::move(question)); // no room now: there is a next time
    }
    if (!co_await loop.sleep_for(vtr::time::seconds(1), stop))
      co_return;
    (void)card.link_changed(); // looks: has somebody pulled the cable?
  }
}

// Takes frames from the card until one is the router's answer.
template <class Card>
vtr::task<void> listen(Card& card, vtr::lease buffer, vtr::io::ipv4_address router,
                       vtr::io::cancel_token stop, bool& answered) {
  namespace ethernet = vtr::ethernet;
  while (!answered) {
    auto got = co_await card.receive(std::move(buffer), stop); // gives an empty one for a full one
    if (!got.status)
      co_return; // `ask` is done
    const std::span<const std::byte> frame = got.buffer.bytes();
    if (const auto top = ethernet::parse(frame); top && top->type == ethernet::type_arp)
      if (const auto arp = ethernet::parse_arp(frame.subspan(ethernet::header_size)))
        answered = arp->op == ethernet::arp_op::reply && arp->sender_ip == router;
    buffer = std::move(got.buffer);
  }
}

// Nobody else uses the card meanwhile, and `buffers` has two free. Throws a vtr::failure when the
// card itself fails.
template <class Card>
vtr::task<socket_state> check_socket(Card& card, vtr::buffer_pool& buffers,
                                     vtr::exec::executor& loop, vtr::io::ipv4_address router) {
  // The two ends of a cable first agree on a speed, which takes some seconds.
  const auto latest = loop.now() + vtr::time::seconds(10);
  (void)card.link_changed(); // looks, and link_up() has the news
  while (card.ready() && !card.link_up() && loop.now() < latest) {
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100));
    (void)card.link_changed();
  }
  if (!card.ready())
    vtr::io::raise_failure(vtr::io::error::io_failure);
  if (!card.link_up())
    co_return socket_state::dead;

  vtr::lease buffer = buffers.try_acquire();
  if (buffer.empty())
    vtr::io::raise_failure(vtr::io::error::no_buffer_space);
  bool answered = false;
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, ask(card, buffers, loop, router, stop.token()),
                               listen(card, std::move(buffer), router, stop.token(), answered));
  if (answered)
    co_return socket_state::good;
  co_return card.link_up() ? socket_state::nobody_answers : socket_state::dead;
}
// guide: end
