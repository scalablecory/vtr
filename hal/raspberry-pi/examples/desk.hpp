// What a Raspberry Pi with a keyboard and a card does at a desk: it says which card is in its slot,
// and shows each line that is typed.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

// guide: desk
using print_function = void (*)(const char*, ...);

// It writes nothing on the card.
template <class Slot>
vtr::task<void> tell_card(Slot& slot, vtr::exec::executor& time, print_function print) {
  vtr::sd::card card(slot, time);
  const auto met = co_await card.init({});
  if (!met) {
    const char* why = to_string(met.error()).data(); // it ends in a zero
    print("the card: %s\n", met.error() == vtr::io::error::not_connected ? "nobody answers" : why);
    co_return;
  }
  const auto name = vtr::sd::parse_cid(card.info().cid);
  print("the card: %s, %u MB\n", name.product,
        static_cast<unsigned>(card.info().blocks * vtr::sd::block_bytes / 1'000'000));
}

// Shows what is typed on any keyboard, in any socket, until somebody types "bye".
template <class Usb>
vtr::task<void> show_lines(Usb& usb, vtr::exec::executor& time, auto& buffers,
                           print_function print) {
  vtr::usb::keyboards keys(usb, time, buffers);
  vtr::usb::sockets sockets(usb, time, buffers, keys);
  vtr::io::cancel_source end;
  vtr::exec::task_scope beside(time);
  beside.spawn(sockets.run(end.token()));

  std::array<char, 64> line{};
  std::size_t length = 0;
  while (const auto key = co_await keys.pressed()) {
    if (key->ascii == '\n') {
      print("typed: %s\n", line.data());
      if (std::string_view(line.data()) == "bye")
        break;
      line = {};
      length = 0;
    } else if (key->ascii != 0 && length + 1 < line.size()) {
      line[length++] = key->ascii;
    }
  }

  end.request_cancel();
  co_await beside.join();
  co_await keys.close();
}

template <class Slot, class Usb>
vtr::task<void> sit_at_desk(Slot& slot, Usb& usb, vtr::exec::executor& time, auto& buffers,
                            print_function print) {
  co_await tell_card(slot, time, print);
  co_await show_lines(usb, time, buffers, print);
}
// guide: end
