// Two ends of a vtr::tcp connection and the wire between them, for the page "Try to lose a
// letter" (page/tcp.html, page/tcp.js). The server sends a text; the page runs the time, and a person takes
// packets away or cuts the wire. Everything that decides what is sent, and when, is vtr::tcp.
//
// The page asks for the packets on the wire and for what happened as tables of 32-bit numbers;
// `packet` and `event` say what is in a row.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <vtr/tcp/tcp.hpp>
#include <vtr/wasm/module.hpp>

namespace tcp = vtr::tcp;
namespace time = vtr::time;
namespace io = vtr::io;

namespace {
constexpr std::size_t most_text = 8192, most_payload = 128, most_header = 60;
constexpr std::size_t most_packets = 160, most_events = 256;
// One way takes 50 ms, and a full packet 6 ms to be put on the wire: a line of 170 kbit/s.
constexpr time::duration latency = time::milliseconds(50);
constexpr std::int64_t ns_a_byte = 47'000;

enum kind : std::int32_t { hello, hello_back, acknowledgment, data };
// Why the server sends bytes a second time.
enum reason : std::int32_t { first_time, gap_told, tail_probe, timed_out };

struct packet {
  std::int32_t id = 0; // 0: the place is free
  std::int32_t to = 0; // 0 the client, 1 the server
  std::int32_t what = 0, why = 0;
  std::int32_t offset = 0, length = 0;    // of the text; for an acknowledgment how much has come
  std::int32_t left_us = 0, takes_us = 0; // until it arrives, of how much in all
};
enum happening : std::int32_t { was_sent, arrived, was_lost, ran_out };
struct event {
  std::int32_t what = 0, at_us = 0;
  std::int32_t id = 0, to = 0, kind = 0, why = 0, offset = 0, length = 0;
};

struct letter {
  packet seen;
  time::instant arrives;
  std::size_t size = 0;
  std::array<std::byte, most_header + most_payload> bytes{};
};

constexpr io::ipv4_address client_address{0x0a00'0001}, server_address{0x0a00'0002};

struct world {
  tcp::connection ends[2]; // the client, the server
  std::array<std::byte, most_text> text{}, receives{}, sends{}, small[2]{};
  std::array<char, most_text> got{};
  std::size_t text_size = 0, given = 0, read = 0;
  std::array<letter, most_packets> wire{};
  std::array<event, most_events> events{};
  std::size_t event_count = 0;
  time::instant now{}, free_at[2]{}; // when each end can put its next packet on the wire
  std::int32_t last_id = 0;
  tcp::seq first_byte{};
  tcp::seq highest{}; // the end of what was sent once
  std::uint64_t probes = 0, timeouts = 0;
  bool resending_all = false, listening = true, cut = false;
};
constinit world here;
constinit std::array<packet, most_packets> shown{};
constinit vtr::wasm::text_buffer<most_text> shared;

std::int32_t micros(time::duration d) noexcept { return static_cast<std::int32_t>(d.count_us()); }

void note(happening what, const packet& p) noexcept {
  if (here.event_count == most_events)
    return; // the page asks once a frame, and no frame has so many
  here.events[here.event_count++] = {
      what, micros(here.now.since_epoch()), p.id, p.to, p.what, p.why, p.offset, p.length};
}

void lose(letter& mail) noexcept {
  note(was_lost, mail.seen);
  mail.seen.id = 0;
}

// Why the server sends these bytes, from what its connection has counted.
reason reason_of(tcp::seq begin) noexcept {
  const auto& counted = here.ends[1].stats();
  const bool probe = counted.tlp_probes != std::exchange(here.probes, counted.tlp_probes);
  if (begin >= here.highest)
    return first_time;
  if (probe)
    return tail_probe;
  return here.resending_all ? timed_out : gap_told;
}

void put_on_wire(int from, tcp::outgoing out) noexcept {
  out.seg.source_port = from == 0 ? 50000 : 80;
  out.seg.destination_port = from == 0 ? 80 : 50000;
  const std::size_t header = tcp::header_length(out.seg), size = header + out.payload_length;
  letter lost_at_once;
  auto place = std::ranges::find(here.wire, 0, [](const letter& each) { return each.seen.id; });
  letter& mail = place == here.wire.end() ? lost_at_once : *place;
  VTR_ASSERT(size <= mail.bytes.size());
  mail.size = size;
  const std::span<std::byte> bytes = std::span(mail.bytes).first(size);
  here.ends[from].copy_payload(out, bytes.subspan(header));
  tcp::write(bytes, out.seg, from == 0 ? client_address : server_address,
             from == 0 ? server_address : client_address);

  packet& seen = mail.seen = {.id = ++here.last_id, .to = 1 - from};
  if (out.seg.has(tcp::flag::syn)) {
    seen.what = from == 0 ? hello : hello_back;
    if (from == 1)
      here.highest = here.first_byte = out.seg.sequence + 1;
  } else if (out.payload_length > 0) {
    seen.what = data;
    seen.why = reason_of(out.seg.sequence);
    seen.offset = out.seg.sequence - here.first_byte;
    seen.length = static_cast<std::int32_t>(out.payload_length);
    const tcp::seq end = out.seg.sequence + static_cast<std::uint32_t>(out.payload_length);
    here.highest = std::max(here.highest, end);
  } else {
    seen.what = acknowledgment;
    if (from == 0)
      seen.length = std::max(0, out.seg.acknowledgment - here.first_byte);
  }
  const time::instant leaves = std::max(here.now, here.free_at[from]);
  here.free_at[from] = leaves + time::nanoseconds(ns_a_byte * static_cast<std::int64_t>(size));
  mail.arrives = here.free_at[from] + latency;
  seen.takes_us = micros(mail.arrives - leaves);
  note(was_sent, seen);
  if (here.cut || place == here.wire.end())
    lose(mail);
}

// What the programs at the two ends do: the server writes the text, the client reads it.
void run_programs() noexcept {
  tcp::connection &client = here.ends[0], &server = here.ends[1];
  if (here.given < here.text_size && server.can_write())
    here.given += server.write(std::span(here.text).first(here.text_size).subspan(here.given));
  std::array<std::byte, 512> some;
  while (const std::size_t n = client.read(some)) {
    std::ranges::transform(std::span(some).first(n), here.got.begin() + here.read,
                           [](std::byte b) { return static_cast<char>(b); });
    here.read += n;
  }
}

void send_all() noexcept {
  run_programs();
  for (int from : {0, 1})
    while (const auto out = here.ends[from].next_output(here.now))
      put_on_wire(from, *out);
}

void deliver(letter& mail) noexcept {
  const packet seen = mail.seen;
  const io::ipv4_address source = seen.to == 0 ? server_address : client_address;
  const io::ipv4_address destination = seen.to == 0 ? client_address : server_address;
  const auto in = tcp::parse(std::span(mail.bytes).first(mail.size), source, destination, true);
  VTR_ASSERT(in.has_value());
  note(arrived, seen);
  const std::uint32_t before = here.ends[1].acknowledged_mark();
  if (seen.to == 1 && here.listening && in->opens()) {
    here.listening = false;
    // Fixed numbers: nothing outside of this page can reach the connection.
    here.ends[1].open_passive(*in, tcp::seq{7000}, here.now, 0);
  } else {
    here.ends[seen.to].on_segment(*in, here.now);
  }
  if (seen.to == 1 && here.ends[1].acknowledged_mark() != before &&
      here.ends[1].acknowledged_mark() == here.highest.v)
    here.resending_all = false;
  mail.seen.id = 0;
}

letter* next_letter() noexcept {
  letter* next = nullptr;
  for (letter& each : here.wire)
    if (each.seen.id != 0 && (next == nullptr || each.arrives < next->arrives))
      next = &each;
  return next;
}

time::instant next_timer() noexcept {
  return std::min(here.ends[0].next_deadline(), here.ends[1].next_deadline());
}
} // namespace

VTR_WASM_TEXT(shared)

// A new connection, over which the server sends the text of `length` bytes.
VTR_WASM_EXPORT(open) void open(unsigned length) {
  const std::string_view text = shared.received(length);
  tcp::config set;
  set.mss = most_payload;
  for (tcp::connection& each : here.ends)
    each.reset({}, {}, set);
  std::ranges::transform(text, here.text.begin(), [](char c) { return std::byte(c); });
  here.text_size = text.size();
  here.given = here.read = here.event_count = 0;
  for (letter& each : here.wire)
    each.seen.id = 0;
  here.now = here.free_at[0] = here.free_at[1] = {};
  here.last_id = 0;
  here.first_byte = here.highest = {};
  here.probes = here.timeouts = 0;
  here.resending_all = here.cut = false;
  here.listening = true;
  here.ends[0].reset(here.receives, here.small[0], set);
  here.ends[1].reset(here.small[1], here.sends, set);
  here.ends[0].open_active(tcp::seq{1000}, here.now, 0);
  send_all();
}

// Lets `us` microseconds go by.
VTR_WASM_EXPORT(advance) void advance(unsigned us) {
  const time::instant until = here.now + time::microseconds(us);
  for (;;) {
    letter* const mail = next_letter();
    const time::instant arrives = mail ? mail->arrives : time::instant::max();
    const time::instant timer = next_timer(), next = std::min(arrives, timer);
    if (next > until)
      break;
    here.now = std::max(here.now, next);
    if (arrives <= timer) {
      deliver(*mail);
    } else {
      for (tcp::connection& each : here.ends)
        each.on_timer(here.now);
      const std::uint64_t timeouts = here.ends[1].stats().timeouts;
      if (timeouts != std::exchange(here.timeouts, timeouts)) {
        here.resending_all = true;
        note(ran_out, {});
      }
    }
    send_all();
  }
  here.now = until;
}

// Takes packet `id` off the wire: 1, or 0 when it is not there any more.
VTR_WASM_EXPORT(take) int take(int id) {
  for (letter& each : here.wire)
    if (id != 0 && each.seen.id == id) {
      lose(each);
      return 1;
    }
  return 0;
}

// Cuts the wire, and what is on it is lost, or mends it.
VTR_WASM_EXPORT(set_cut) void set_cut(int cut) {
  here.cut = cut != 0;
  for (letter& each : here.wire)
    if (here.cut && each.seen.id != 0)
      lose(each);
}

// The packets on the wire: their number, and where the first row is. Those that still wait to
// be put on it have more time left than they take.
VTR_WASM_EXPORT(packets) unsigned packets() {
  unsigned count = 0;
  for (const letter& each : here.wire)
    if (each.seen.id != 0) {
      shown[count] = each.seen;
      shown[count++].left_us = micros(each.arrives - here.now);
    }
  return count;
}
VTR_WASM_EXPORT(packets_at) const packet* packets_at() { return shown.data(); }
// What happened since the page last asked.
VTR_WASM_EXPORT(events) unsigned events() {
  return static_cast<unsigned>(std::exchange(here.event_count, 0));
}
VTR_WASM_EXPORT(events_at) const event* events_at() { return here.events.data(); }

// What the client's program has read: its length, and the text from `first` on.
VTR_WASM_EXPORT(received) unsigned received() { return static_cast<unsigned>(here.read); }
VTR_WASM_EXPORT(text_from) unsigned text_from(unsigned, unsigned first) {
  const std::size_t from = std::min<std::size_t>(first, here.read);
  return shared.answer({here.got.data() + from, here.read - from});
}
// How many bytes the server lets be on the way, and how many are, sent and not acknowledged.
VTR_WASM_EXPORT(window) unsigned window() { return here.ends[1].cwnd(); }
VTR_WASM_EXPORT(in_flight) unsigned in_flight() {
  return here.ends[1].sent_mark() - here.ends[1].acknowledged_mark();
}
// The bytes of a full packet, once the two have agreed.
VTR_WASM_EXPORT(full) unsigned full() { return here.ends[1].peer_mss(); }
// Microseconds until the next timer of the server, or -1 without one.
VTR_WASM_EXPORT(timer) int timer() {
  const time::instant at = here.ends[1].next_deadline();
  return at == time::instant::max() ? -1 : micros(at - here.now);
}
VTR_WASM_EXPORT(clock) int clock() { return micros(here.now.since_epoch()); }
// 1 when an end has given up.
VTR_WASM_EXPORT(gave_up) int gave_up() {
  return here.ends[0].error() || here.ends[1].error() ? 1 : 0;
}
