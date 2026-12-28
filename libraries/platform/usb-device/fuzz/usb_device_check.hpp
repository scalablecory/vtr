// What a hostile or broken host may do to a serial device, from the bytes of an input, and what
// must hold all the same: the controller is never misused, the host has nothing to blame,
// afterwards a good host meets the device and reads, and each character that was said was read or
// is counted in a note. For the fuzz target and its test.
//
// An input is a row of letters, each with its arguments; `h` stands for a hexadecimal digit. What
// is no letter of these is skipped, and so is all behind the 64th step.
//   m meet    r bus reset    d, D DTR on, off    P, p cable out, in    F, f frames off, on
//   t h       the program says so many lines
//   i h       an IN token for that endpoint; o h h  an OUT packet of 4 times so many bytes
//   w h       time passes, up to 4.5 ms; W  110 ms
//   l         the reader reads for 2 ms
//   s h*16    a setup packet alone, its 8 bytes; c h*16  the whole transfer, with zeros as data
//   x h h     the transaction so many from now has a mishap (the first digit, 1 to 3)
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace usb_device_check {

using namespace vtr::usb_device::testing;
namespace usb = vtr::usb;

struct verdict {
  std::string wrong{}; // empty when all held
  unsigned steps = 0, lines = 0;
  bool counted = false; // whether the characters could be added up
};

class world {
public:
  // `drops`: the reader loses its first packet, which the sum has to find.
  explicit world(std::span<const std::uint8_t> input, bool drops) : in_(input), drops_(drops) {}

  verdict run() {
    // The device is polled as seldom as nothing here can tell, so that a minute tries more inputs.
    host_.busy_step = 4 * ticks_per_us;
    host_.idle_step = 250 * ticks_per_us;
    device_.connect();
    while (!in_.empty() && out_.steps < 64) {
      ++out_.steps;
      step(static_cast<char>(byte()));
    }
    finish();
    return out_;
  }

private:
  std::uint8_t byte() {
    if (in_.empty())
      return 0;
    const std::uint8_t first = in_.front();
    in_ = in_.subspan(1);
    return first;
  }
  unsigned digit() {
    const std::uint8_t c = byte();
    return c >= 'a' ? (c - 'a' + 10u) & 15u : c & 15u;
  }
  usb::setup_packet request() {
    std::array<std::byte, 8> bytes;
    for (std::byte& b : bytes) {
      const unsigned high = digit();
      b = static_cast<std::byte>(high << 4 | digit());
    }
    const auto what = usb::setup_packet::decode(bytes);
    // These begin toggles anew, or change the address, and only the device knows whether it obeyed.
    if (what.request == usb::request::clear_feature || what.request == usb::request::set_address ||
        what.request == usb::request::set_feature ||
        what.request == usb::request::set_configuration)
      strayed_ = true;
    return what;
  }
  void say(unsigned lines) {
    for (unsigned n = 0; n < lines; ++n) {
      const std::string line = std::to_string(++out_.lines) + "\n";
      text_.add(line);
      said_ += line.size() + 1; // its carriage return
    }
  }
  void read_one(unsigned endpoint) {
    const outcome got = host_.in(static_cast<std::uint8_t>(endpoint));
    if (endpoint != 2 || got.what != answer::data)
      return;
    if (drops_ && got.data.size != 0) {
      drops_ = false;
      return;
    }
    std::string packet;
    for (const std::byte b : got.data.view())
      packet.push_back(static_cast<char>(b));
    // A note is a packet of its own, and begins a line.
    const std::size_t note = packet.find('[');
    if (note == std::string::npos) {
      counted_ += packet.size();
    } else {
      noted_ = true;
      counted_ += std::stoul(packet.substr(note + 1));
      // After a lost ACK the device does not know what the computer has.
      if (!spoiled_ && !strayed_ && !read_.empty() &&
          !(read_ + packet.substr(0, note)).ends_with('\n'))
        wrong("a note in the middle of a line");
    }
    read_ += packet;
  }
  void read(unsigned ms) {
    const std::uint64_t end = cable_.now() + ms * ticks_per_ms;
    while (cable_.now() < end) {
      read_one(2);
      host_.idle(250 * ticks_per_us);
    }
  }
  void dtr(bool on) {
    (void)host_.control({.request_type = 0x21,
                         .request = 0x22,
                         .value = static_cast<std::uint16_t>(on ? 1 : 0),
                         .index = 0,
                         .length = 0});
  }
  void step(char what) {
    switch (what) {
    case 'm':
      (void)host_.meet();
      return;
    case 'r':
      return host_.reset();
    case 'd':
    case 'D':
      return dtr(what == 'd');
    case 'p':
    case 'P':
      return cable_.plug(what == 'p');
    case 'f':
    case 'F':
      return cable_.frames(what == 'f');
    case 't':
      return say(digit());
    case 'i':
      return read_one(digit());
    case 'o': {
      const unsigned endpoint = digit();
      static constexpr std::array<std::byte, 64> zeros{};
      (void)host_.out(static_cast<std::uint8_t>(endpoint), std::span(zeros).first(digit() * 4));
      return;
    }
    case 'w': {
      const unsigned much = digit();
      return host_.idle(much * much * 20 * ticks_per_us);
    }
    case 'W':
      return host_.idle(110 * ticks_per_ms);
    case 'l':
      return read(2);
    case 's':
      if (const auto alone = request(); host_.setup(alone))
        strayed_ = strayed_ || alone.request == usb::request::set_interface;
      return;
    case 'c': {
      static constexpr std::array<std::byte, 128> zeros{};
      const auto what_for = request();
      const std::size_t much =
          what_for.in() ? 0 : std::min<std::size_t>(what_for.length, zeros.size());
      const ending end = host_.control(what_for, std::span(zeros).first(much)).end;
      // This one begins toggles anew too. The host did so when it was done, and does not know
      // when it was broken off.
      if (what_for.request == usb::request::set_interface && end != ending::done &&
          end != ending::refused)
        strayed_ = true;
      return;
    }
    case 'x': {
      const unsigned how = digit(), when = digit();
      host_.spoil_with = static_cast<mishap>(1 + how % 3);
      host_.spoil_at = host_.transactions + when;
      spoiled_ = true;
      return;
    }
    default:
      return;
    }
  }
  // A good computer comes, and reads all there is.
  void finish() {
    host_.spoil_at = ~std::uint64_t{};
    cable_.plug(true);
    judge();
    if (!host_.meet())
      return wrong("a good host could not meet it");
    dtr(true);
    say(1);
    read(130);
    if (!read_.ends_with("\r\n" + std::to_string(out_.lines) + "\r\n") &&
        read_ != std::to_string(out_.lines) + "\r\n")
      wrong("the last line was not read");
    judge();
    if (!strayed_)
      add_up();
  }
  void judge() {
    for (const std::string& fault : host_.faults)
      if (!strayed_ || !fault.contains("toggle"))
        wrong(fault);
    host_.faults.clear();
    if (chip_.misuses != 0)
      wrong("the controller was misused");
  }
  // Characters read and characters noted are all that were said. After a lost ACK and a reset the
  // last packet may come twice, so only too few are a fault then.
  void add_up() {
    out_.counted = true;
    if (counted_ < said_ || (counted_ != said_ && !spoiled_))
      wrong("said " + std::to_string(said_) + " characters, read or noted " +
            std::to_string(counted_));
    // One that came twice hides another that did not come, so without a note each line is looked
    // for.
    for (unsigned n = 1; !noted_ && n <= out_.lines; ++n)
      if (!("\n" + read_).contains("\n" + std::to_string(n) + "\r\n"))
        wrong("line " + std::to_string(n) + " was not read");
  }
  void wrong(const std::string& what) { out_.wrong += what + "; "; }

  std::span<const std::uint8_t> in_;
  bool drops_;
  verdict out_{};
  plain_controller chip_{};
  wire cable_{chip_};
  wire_clock clock_{cable_};
  vtr::usb_device::serial<128> text_{
      {.vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "fuzz"}, clock_};
  vtr::usb_device::device<plain_controller, vtr::usb_device::serial<128>> device_{chip_, text_};
  hand_host host_{cable_, [this] { device_.poll(); }};
  std::string read_{};
  std::size_t said_ = 0, counted_ = 0; // characters; the second, read or told of in a note
  bool strayed_ = false;               // the host may have lost its place: toggles, address
  bool spoiled_ = false;
  bool noted_ = false; // the reader was told that something is missing
};

inline verdict check(std::span<const std::uint8_t> input, bool drops = false) {
  return world(input, drops).run();
}

} // namespace usb_device_check
