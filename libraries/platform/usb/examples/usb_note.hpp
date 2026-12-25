// A note on a USB stick: what is typed on any keyboard, up to Enter, becomes the note, and Enter
// alone shows the one that is there. The controller is anything that usb::sockets takes.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/socket.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>

// guide: note
constexpr const char* note_file = "/typed-note.txt"; // a name that only this program gives

// Whether a stick may have the note. The one that a PC was started from is plugged in too.
struct not_for_starting {
  vtr::task<bool> operator()(auto& disk, vtr::usb::socket) const {
    vtr::fat::drive drive(disk);
    co_return !co_await drive.holds("/EFI/BOOT/BOOTX64.EFI");
  }
};

// Until `stop`, or a line "bye".
vtr::task<void> take_notes(auto& keys, auto& stick, void (*print)(const char*, ...),
                           vtr::io::cancel_token stop) {
  vtr::fat::drive drive(stick, {.ours = note_file});
  std::array<char, 200> line; // what comes after that many is left out
  std::size_t length = 0;
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii != '\n') {
      if (key->ascii != 0 && length < line.size())
        line[length++] = key->ascii;
      continue;
    }
    const std::string_view typed(line.data(), length);
    if (typed == "bye")
      co_return;
    try {
      if (!typed.empty()) {
        co_await drive.keep(note_file, typed);
        print("saved\n");
      } else {
        std::array<char, line.size() + 1> memory{}; // print() wants a zero at the end
        const auto note = co_await drive.load(note_file, std::span(memory).first(line.size()));
        print("the note: %s\n", note ? note->data() : "there is none");
      }
      length = 0;
    } catch (const vtr::failure& failed) { // the line stays: put a stick in, and press Enter
      print("not done: %s\n", failed.what());
    }
  }
}
// guide: end

// guide: all
// The controller writes into these: make a `static` one.
template <class Host>
struct notepad {
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::usb::keyboards<Host, vtr::exec::executor> keys;
  vtr::usb::stick<Host, vtr::exec::executor, not_for_starting> stick;
  vtr::usb::sockets<Host, vtr::exec::executor, decltype(keys), decltype(stick)> usb;

  notepad(Host& host, vtr::exec::executor& time)
      : keys(host, time, buffers), stick(host, time), usb(host, time, buffers, keys, stick) {}

  vtr::task<void> run(vtr::io::cancel_source& stop, void (*print)(const char*, ...)) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 take_notes(keys, stick, print, stop.token()));
    co_await keys.close();
  }
};
// guide: end
