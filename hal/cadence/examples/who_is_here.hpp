// Which machines are on this network? It asks for each address of a home network, and says who
// answers. For a network controller whose driver leaves the cable to another chip, the PHY.
#pragma once

#include <bitset>
#include <cstdint>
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
#include <vtr/phy/phy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

// guide: cable
// Finds the chip that drives the cable, and has it agree with the far end on one of `speeds`,
// which takes some seconds. Returns what is wrong, or nullptr when there is a link.
template <class Card>
vtr::task<const char*> connect(Card& card, vtr::exec::executor& loop,
                               vtr::phy::advertisement speeds = {}) {
  auto wires = card.mdio();
  const auto address = vtr::phy::find_c22(wires);
  if (!address)
    co_return "no chip for the cable answers";
  vtr::phy::c22_phy phy(wires, *address);
  if (!phy.start_autoneg(speeds))
    co_return "the chip for the cable cannot do these speeds";
  for (int tenths = 0; tenths < 100; ++tenths) {
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100)); // first, as it starts anew
    const auto link = phy.status();
    if (link && link->up) {
      card.set_link(*link); // the controller has to send at that speed
      co_return nullptr;
    }
  }
  co_return "nothing is at the other end of the cable";
}
// guide: end

// guide: scan
using print_function = void (*)(const char*, ...);

// "Who has this address?", to everybody on the cable, for the addresses from .1 to .254 of a
// `network` that ends in .0, each once.
template <class Card>
vtr::task<void> ask_for_all(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                            vtr::io::ipv4_address network, vtr::io::cancel_token stop) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  for (std::uint32_t host = 1; host <= 254; ++host) {
    vtr::lease question = buffers.try_acquire();
    if (!question.empty()) {
      const std::span<std::byte> frame =
          question.append(ethernet::header_size + ethernet::arp_size);
      ethernet::write(frame, {everybody, card.mac(), ethernet::type_arp});
      ethernet::write_arp(frame.subspan(ethernet::header_size),
                          {ethernet::arp_op::request, card.mac(), {}, {}, {network.value + host}});
      (void)card.try_transmit(std::move(question)); // refused when 255 are under way
    }
    if (!co_await loop.sleep_for(vtr::time::milliseconds(2), stop))
      co_return;
  }
  (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // for the slow ones
}

// Takes frames from the card, and tells of each machine that answers, once.
template <class Card>
vtr::task<void> hear_answers(Card& card, vtr::lease buffer, vtr::io::ipv4_address network,
                             vtr::io::cancel_token stop, print_function print,
                             std::bitset<256>& here) {
  namespace ethernet = vtr::ethernet;
  while (true) {
    auto got = co_await card.receive(std::move(buffer), stop); // gives an empty one for a full one
    if (!got.status) {
      if (got.status.error() != vtr::io::error::canceled) // that is `stop`
        print("cannot listen: is somebody else receiving?\n");
      co_return;
    }
    const std::span<const std::byte> frame = got.buffer.bytes();
    const auto top = ethernet::parse(frame);
    const auto arp = top && top->type == ethernet::type_arp
                         ? ethernet::parse_arp(frame.subspan(ethernet::header_size))
                         : std::nullopt;
    if (arp && arp->op == ethernet::arp_op::reply &&
        arp->sender_ip.value >> 8 == network.value >> 8) {
      const auto ip = arp->sender_ip;
      const auto& mac = arp->sender_mac.bytes;
      if (!here[ip.octet(3)])
        print("%u.%u.%u.%u is %02x:%02x:%02x:%02x:%02x:%02x\n", ip.octet(0), ip.octet(1),
              ip.octet(2), ip.octet(3), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
      here.set(ip.octet(3));
    }
    buffer = std::move(got.buffer);
  }
}

// How many machines answer. Nobody else uses the card meanwhile. Throws a vtr::failure when the
// card fails.
template <class Card>
vtr::task<unsigned> who_is_here(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                                vtr::io::ipv4_address network, print_function print) {
  vtr::lease buffer = buffers.try_acquire();
  if (buffer.empty())
    vtr::io::raise_failure(vtr::io::error::no_buffer_space);
  std::bitset<256> here;
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(
      stop, ask_for_all(card, buffers, loop, network, stop.token()),
      hear_answers(card, std::move(buffer), network, stop.token(), print, here));
  co_return static_cast<unsigned>(here.count());
}
// guide: end
