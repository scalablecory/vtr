// Says which card is in the slot. It writes nothing on it.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sd/card.hpp>

// guide: report
// What went wrong, for the person at the slot.
inline const char* why(vtr::io::error e) {
  using enum vtr::io::error;
  switch (e) {
  case not_connected:
    return "there is no card in the slot";
  case unsupported: // a slot that cannot tell whether a card is in it says this too
    return "no SD card answers: the slot is empty, or something else is in it";
  case timed_out:
    return "the card does not get ready";
  default:
    return "the card answers, and what it says makes no sense";
  }
}

// Greets the card, and says who it is. False if there is none that can be used.
template <class Card>
vtr::task<bool> report(Card& card, void (*print)(const char*, ...)) {
  const auto met = co_await card.init({});
  if (!met) {
    print("%s\n", why(met.error()));
    co_return false;
  }
  const vtr::sd::card_info& info = card.info();
  const vtr::sd::cid_info id = vtr::sd::parse_cid(info.cid);
  print("%s, serial number %08x: %u MB, %u wires, %u MHz\n", id.product, id.serial,
        static_cast<unsigned>(info.blocks * vtr::sd::block_bytes / 1'000'000), info.bus_width,
        info.clock_hz / 1'000'000);
  co_return true;
}
// guide: end
