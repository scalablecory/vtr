// Text on a USB cable: the device is a serial port to the computer, which has the driver for it
// (USB CDC 1.2 and its PSTN subclass 1.2, "Abstract Control Model"; decision 0280). For those who
// write the part of a board; a function for device.hpp.
//
//   usb_device::serial<1024> text(who, clock);
//   usb_device::device device(cable, text);
//   device.connect();
//   text.add("ready\n");       // and device.poll(), which sends it
//
// **The program never waits here.** What it says is kept until the computer takes it: the last
// `Kept` characters. When there is no room the oldest lines go, and in their place the reader
// finds "[312 characters are missing here]".
//
// **Who reads.** A program that opens the port may set the signal DTR, and each time that it does,
// the text goes a moment later (`opening`): a terminal sets up its port first. DTR that falls is
// the end of a reader at once. Some programs never set it. So an empty packet lies ready while
// nobody reads, and who takes that is a reader too. Text that is not taken within `taken_within` is
// taken back, and the empty packet lies in its place.
//
// A port that closes may leave reads behind, which take a packet when no program is there any more.
// So after DTR fell, who takes the empty packet at once is no reader: only one that has lain for
// `opening` counts. A taken one is laid again after as long, `early_packets` times. A computer that
// goes on reading all that time reads by itself, and gets nothing more until DTR rises or the bus
// is reset.
//
// What this cannot see: a computer that takes packets with no program at its port and never sets
// DTR, where what was said meanwhile is lost; a program without DTR that opens the port of a
// computer which reads by itself; and a second reader without DTR while nothing was said since the
// first one, which gets no pause.
//
// A character is given up here when the computer has acknowledged its packet. A reader that leaves
// may have packets in the computer that it did not read. A packet whose acknowledgement was lost,
// and that the computer did not ask for again, comes twice: after a reset of the bus, or when it
// was taken back. So an empty packet goes after one that was taken back: the computer may drop it
// for a repeated one, and the text after it arrives.
//
// **What the computer sends** is thrown away, until typing.hpp hears it. All that this needs is
// there; here are a pointer to it and the places where it is told. From then on each opening begins
// with a question of two bytes, which no terminal shows: a port with its echo on sends them back,
// and with them all that the board says (typing.hpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/time/time.hpp>
#include <vtr/usb/cdc_descriptors.hpp>
#include <vtr/usb_device/descriptors.hpp>
#include <vtr/usb_device/device.hpp>

namespace vtr::usb_device {

namespace detail {
// The endpoints: the interrupt endpoint that the class wants (nothing is sent on it), and the
// text's two.
inline constexpr std::uint8_t serial_notes = 0x81, serial_in = 0x82, serial_out = 0x02;
inline constexpr std::uint8_t subclass_acm = 0x02;
// PSTN 1.2, table 13.
inline constexpr std::uint8_t set_line_coding = 0x20, get_line_coding = 0x21,
                              set_control_line_state = 0x22;

// Protocol 0: no modem, so that a computer has no reason to send it commands.
inline constexpr auto serial_parts = configuration<2>(
    100,
    interface_bytes({.number = 0,
                     .endpoints = 1,
                     .interface_class = usb::cdc::class_communications,
                     .interface_subclass = subclass_acm}),
    // CDC 1.2, 5.2.3: the header, no call management, the requests of the line, the union.
    bytes_of(5, usb::descriptor::cs_interface, usb::cdc::subtype_header, 0x20, 0x01),
    bytes_of(5, usb::descriptor::cs_interface, 0x01, 0x00, 1),
    bytes_of(4, usb::descriptor::cs_interface, 0x02, 0x02),
    bytes_of(5, usb::descriptor::cs_interface, usb::cdc::subtype_union, 0, 1),
    endpoint_bytes(serial_notes, usb::transfer_type::interrupt, 16, 255),
    interface_bytes({.number = 1, .endpoints = 2, .interface_class = usb::cdc::class_data}),
    endpoint_bytes(serial_in, usb::transfer_type::bulk, packet_bytes, 0),
    endpoint_bytes(serial_out, usb::transfer_type::bulk, packet_bytes, 0));

// Who hears what the computer sends: typing.hpp's part of the function, which a program that never
// reads does not have.
struct listener {
  enum class sign : std::uint8_t {
    opened, // DTR rose
    again,  // it was set, and is set once more
    came,   // a reader without DTR
    there,  // the port is open already, when the listener comes
    closed, // DTR fell
    reset,  // the controller has forgotten all
    slept,  // the computer fell asleep or woke up
    asked,  // the computer has taken the question
  };
  // Called within device::poll(). It uses neither the function nor the controller.
  void (*told)(listener&, sign, time::instant now) noexcept;
  std::uint8_t waits = 0;         // the size of the packet that the controller keeps for it
  bool to_ask = false;            // the question has to go out, before all else, or is flying
  bool needs_time = false;        // it wants a poll each millisecond
  std::uint32_t asked_behind = 0; // the place in the text at which the question went out
};

// How far the computer has got with what is said, for typing.hpp, which looks whether some of it
// comes back.
struct progress {
  std::uint32_t at = 0;      // the place in the text up to which it has all
  std::uint32_t end = 0;     // the end of the text
  std::uint32_t missing = 0; // characters that a note has still to tell of
  std::size_t first = 0;     // what is left of say_first()'s words
};
} // namespace detail

// The function (above). `Kept`, a power of two, is the memory for text in characters.
template <std::size_t Kept = 1024>
class serial {
  static_assert(Kept >= 128 && Kept <= 32'768 && (Kept & (Kept - 1)) == 0, "a power of two");

public:
  // How long after a reader came the text goes. Linux opens a port with its echo on, and sends
  // what it gets back to the device until the terminal has switched that off.
  static constexpr time::duration opening = time::milliseconds(100);
  // A computer that has a reader takes a packet within this. A slower one gets the pause again,
  // and loses nothing.
  static constexpr time::duration taken_within = time::milliseconds(50);
  // Empty packets that are taken too soon after DTR fell, until no more is laid.
  static constexpr unsigned early_packets = 10;
  // The question (above).
  static constexpr std::string_view question = "\x01\x02";

  // The clock outlives it, and so do the texts of `who`.
  serial(const identity& who, time::clock_ref clock) noexcept
      : who_(who),
        about_(device_bytes(who, usb::cdc::class_communications, detail::subclass_acm, 0)),
        clock_(clock) {}
  serial(const serial&) = delete;
  serial& operator=(const serial&) = delete;

  // Keeps `text` for the reader; it goes out in device::poll(). A line end becomes the carriage
  // return and line feed that a terminal wants.
  void add(std::string_view text) noexcept;
  // Words that the next reader gets before all that is kept, as they are: they are not copied, and
  // stay where they are until says_first() is false, when a computer has them. None takes them
  // back. For the last words of a program that ended before this one began.
  void say_first(std::string_view words) noexcept { first_ = words; }
  [[nodiscard]] bool says_first() const noexcept { return !first_.empty(); }
  // Whether nothing waits here for the computer.
  [[nodiscard]] bool empty() const noexcept {
    return head_ == tail_ && missing_ == 0 && flying_ != packet::text && first_.empty();
  }
  // Characters for which there is room now.
  [[nodiscard]] std::size_t room() const noexcept { return Kept - size(); }
  // Whether a program on the computer reads, as far as it was seen: it came, DTR has not fallen,
  // and what was sent since was taken in time. One that left without DTR counts as there until
  // something is sent.
  [[nodiscard]] bool heard() const noexcept {
    return reader_ == reader::there && !asleep_ &&
           (flying_ == packet::none || clock_.now() - sent_at_ < taken_within);
  }
  static constexpr std::size_t kept = Kept;

  // What came in this opening of the port while nobody listened: whether there was anything,
  // whether it ended within a line that may go on, and whether its last character was a CR.
  struct unheard {
    bool any = false, cut = false, cr = false;
  };
  // For typing.hpp only. `who` hears from now on what the computer sends, and outlives the last
  // poll.
  unheard hear_with(detail::listener& who) noexcept;
  [[nodiscard]] detail::progress far() const noexcept {
    return {head_, tail_, missing_, first_.size()};
  }
  // The end of a line that somebody typed. The computer gets what add("\n") gives it.
  void end_shown() noexcept {
    put(shown_end);
    put('\n');
  }
  // Whether a line end went out since the place `from`, or as much as no key is shown as.
  [[nodiscard]] bool said_since(std::uint32_t from) const noexcept;
  // Whether `heard` may be text that went out since the place `from`, as it was or as Linux shows
  // it: a line, the end of one, or something that ends with one. `ended`: a line end came behind
  // it; without one it has to be `long_enough`. `anew`: it came after a pause or behind such a
  // line. Else it is not empty, nor the end of a line that was typed: those of a paste often end
  // alike.
  [[nodiscard]] bool said(std::uint32_t from, std::string_view heard, bool ended,
                          bool anew) const noexcept;
  static constexpr std::size_t long_enough = 8; // more than any key sends or is shown as
  [[nodiscard]] bool asleep() const noexcept { return asleep_; }
  [[nodiscard]] time::instant now() const noexcept { return clock_.now(); }

  // For device.hpp only (device_function).
  [[nodiscard]] std::span<const std::byte> about() const noexcept { return about_; }
  [[nodiscard]] static std::span<const std::byte> parts() noexcept { return detail::serial_parts; }
  [[nodiscard]] const char* text(std::uint8_t which) const noexcept;
  void open(auto& cable) noexcept;
  void close() noexcept;
  void asleep(bool is) noexcept;
  reply request(auto& cable, const usb::setup_packet& what) noexcept;
  void accepted(auto&, const usb::setup_packet&) noexcept { line_ = new_line_; }
  void sent(auto& cable, std::uint8_t endpoint) noexcept;
  void received(auto& cable, std::uint8_t endpoint, std::uint8_t size) noexcept;
  void go_on(auto& cable) noexcept;

private:
  enum class reader : std::uint8_t {
    away,    // the empty packet lies ready, or will at `lay_at_`
    opening, // it was taken, or DTR rose; nothing is sent until `ready_at_`
    there,
  };
  // What the controller has for the computer. `knock` is the empty one.
  enum class packet : std::uint8_t { none, knock, ask, first, note, text };
  using count = std::uint32_t; // positions in the ring; they count up and wrap
  // In the ring, the carriage return of end_shown(). No text has a NUL.
  static constexpr char shown_end = '\0';

  [[nodiscard]] std::size_t size() const noexcept { return static_cast<count>(tail_ - head_); }
  void put(char c) noexcept;
  void drop_line() noexcept;
  void came_back() noexcept;
  void reader_came(auto& cable) noexcept;
  void reader_left(auto& cable) noexcept;
  void take_back(auto& cable) noexcept;
  void taken(auto& cable) noexcept;
  // Whether the empty packet still has to be laid for one who may come.
  [[nodiscard]] bool may_come() const noexcept { return !port_closed_ || early_ < early_packets; }
  void tell(detail::listener::sign what) noexcept {
    if (listener_ != nullptr)
      listener_->told(*listener_, what, clock_.now());
  }
  void send_next(auto& cable) noexcept;
  void send_note(auto& cable) noexcept;
  void send_first(auto& cable) noexcept;
  void send_text(auto& cable) noexcept;

  identity who_;
  std::array<std::byte, usb::device_descriptor_size> about_;
  time::clock_ref clock_;
  std::string_view first_{};  // of say_first(), what no computer has
  time::instant ready_at_{};  // while opening
  time::instant lay_at_{};    // while port_closed_: when the next empty packet may lie ready
  time::instant sent_at_{};   // of the packet that is flying
  std::uint32_t missing_ = 0; // characters that went from before head_, and nobody was told
  std::uint32_t noted_ = 0;   // those that the flying note tells of
  // From head_ to tail_ is text that no computer has. While text is flying, its flying_size_
  // characters are the first of that, or were dropped from there: then only the packet has them.
  count head_ = 0, tail_ = 0;
  std::uint8_t flying_size_ = 0;
  bool dropped_ = false;
  bool in_a_line_ = false;        // what the computer has ends within a line
  bool flying_in_a_line_ = false; // and will, when it has the packet that is flying
  reader reader_ = reader::away;
  packet flying_ = packet::none;
  bool asleep_ = false;
  bool dtr_ = false;         // as the computer has set it
  bool port_closed_ = false; // DTR fell, and nobody was seen to read since
  std::uint8_t early_ = 0;   // then: the empty packets that were taken at once
  bool empty_first_ = false; // a packet was taken back, and none was sent since
  bool watching_ = false;    // the frames
  unheard unheard_{};        // while listener_ was null
  detail::listener* listener_ = nullptr;
  // The rate and so on that the computer has set (PSTN 1.2, table 17): 115,200 baud, 8 bits. It
  // means nothing on this cable, and a computer reads back what it wrote. A new one arrives in
  // the second.
  std::array<std::byte, 7> line_ = detail::bytes_of(0x00, 0xc2, 0x01, 0x00, 0, 0, 8), new_line_{};
  std::array<char, Kept> kept_;
};

} // namespace vtr::usb_device

#include <vtr/usb_device/detail/serial_impl.hpp> // IWYU pragma: export
