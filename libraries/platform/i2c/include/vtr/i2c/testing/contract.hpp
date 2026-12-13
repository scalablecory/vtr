// Contract suite for I²C controllers (decision 0088): the simulated controller (sim.hpp)
// and, with their register models, the BCM2835 BSC and RP1 DesignWare I²C drivers. The
// register model of a controller drives an i2c::sim::target; the fixture puts a
// `recorder` (below) there.
//
// Fixture requirements:
//   typename F::controller_type;  F::controller_type& controller();
//   recorder& target();        // the recorder at 7-bit address 0x50
//   recorder& second();        // another at 0x51
//   vtr::lease buffer();       // fresh, capacity >= 64 bytes
//   bool run(vtr::task<void>);  // drives poll() (and time) until the task ends
//   No device at 0x60.
// Optional (the cases that need one pass without checking when it is missing):
//   recorder& ten_bit_target();                 // at 10-bit address 0x123
//   void lose_arbitration(std::uint32_t after);  // the next transaction, after `after`
//                                                // data bytes (0: on the address)
//   void stretch_past_bound(std::uint32_t at);   // a target holds SCL too long before
//                                                // data byte `at` of the next transaction
//   void stick_bus(bool recoverable);            // SDA held low until recovery frees it,
//                                                // or for good (unstick_bus() ends it)
//   void unstick_bus();
//   void inject(i2c::error e);                   // the next transaction: timeout or fault
#pragma once

#include <array>
#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::i2c::testing {

using io::testing::report;

// A target that records what it saw and answers reads with queued bytes (then 0xff);
// it can refuse its address or a written byte.
class recorder final : public sim::target {
public:
  static constexpr std::size_t capacity = 64;
  bool start(bool read) noexcept override {
    ++starts;
    if (read)
      ++read_starts;
    in_transaction = true;
    return !nack_address;
  }
  bool write(std::uint8_t b) noexcept override {
    if (nack_data_at >= 0 && written_in_transaction == static_cast<std::size_t>(nack_data_at))
      return false;
    ++written_in_transaction;
    if (written_count < capacity)
      written[written_count++] = b;
    return true;
  }
  std::uint8_t read(bool last) noexcept override {
    last_flags = (last_flags << 1) | (last ? 1u : 0u);
    ++reads;
    return reply_at < reply_count ? replies[reply_at++] : 0xff;
  }
  void stop() noexcept override {
    ++stops;
    in_transaction = false;
    written_in_transaction = 0;
  }
  void respond(std::initializer_list<std::uint8_t> v) noexcept {
    reply_count = reply_at = 0;
    for (std::uint8_t b : v)
      if (reply_count < capacity)
        replies[reply_count++] = b;
  }
  [[nodiscard]] bool got(std::initializer_list<std::uint8_t> v) const noexcept {
    if (v.size() != written_count)
      return false;
    std::size_t i = 0;
    for (std::uint8_t b : v)
      if (written[i++] != b)
        return false;
    return true;
  }
  void clear() noexcept { written_count = 0; }

  std::array<std::uint8_t, capacity> written{}, replies{};
  std::size_t written_count = 0, reply_count = 0, reply_at = 0, written_in_transaction = 0;
  std::uint64_t starts = 0, read_starts = 0, stops = 0, reads = 0;
  std::uint32_t last_flags = 0; // one bit a read byte, newest lowest: 1 = the last (NACKed)
  bool nack_address = false;
  int nack_data_at = -1; // refuse the written byte at this index of a transaction
  bool in_transaction = false;
};

namespace cases {

inline device_config at(std::uint8_t a) noexcept { return {address::seven(a), 100'000}; }

template <class F>
vtr::lease bytes(F& f, std::initializer_list<std::uint8_t> v) {
  vtr::lease l = f.buffer();
  auto s = l.append(static_cast<std::uint32_t>(v.size()));
  std::size_t i = 0;
  for (std::uint8_t b : v)
    s[i++] = static_cast<std::byte>(b);
  return l;
}
inline bool holds(const vtr::lease& l, std::initializer_list<std::uint8_t> v) noexcept {
  if (l.size() != v.size())
    return false;
  std::size_t i = 0;
  for (std::uint8_t b : v)
    if (l.bytes()[i++] != static_cast<std::byte>(b))
      return false;
  return true;
}

template <class F>
vtr::task<void> attach_checks(F& f, report& r) {
  auto& c = f.controller();
  for (const std::uint8_t reserved :
       {std::uint8_t{0x00}, std::uint8_t{0x07}, std::uint8_t{0x78}, std::uint8_t{0x7f}})
    VTR_CONTRACT(r, c.attach(at(reserved)).error() == error::invalid_argument);
  VTR_CONTRACT(r, c.attach({address::ten(0x400), 100'000}).error() == error::invalid_argument);
  VTR_CONTRACT(r, c.attach({address::seven(0x50), 0}).error() == error::invalid_argument);
  {
    auto d = c.attach(at(0x50));
    VTR_CONTRACT(r, d.has_value());
    VTR_CONTRACT(r, d->clock_hz() > 0 && d->clock_hz() <= 100'000);
    VTR_CONTRACT(r, c.attach(at(0x50)).error() == error::in_use);
  }
  VTR_CONTRACT(r, c.attach(at(0x50)).has_value());
  co_return;
}

// A write: one START, the address, the bytes acknowledged, one STOP.
template <class F>
vtr::task<void> write(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target();
  const auto s0 = t.starts, p0 = t.stops;
  auto c = co_await d->transfer(bytes(f, {0x10, 0xaa, 0xbb}), message::write(3));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 3);
  VTR_CONTRACT(r, holds(c.buffer, {0x10, 0xaa, 0xbb}));
  VTR_CONTRACT(r, t.got({0x10, 0xaa, 0xbb}));
  VTR_CONTRACT(r, t.starts == s0 + 1 && t.stops == p0 + 1 && !t.in_transaction);
}

// A read: every byte acknowledged by the controller but the last.
template <class F>
vtr::task<void> read(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target();
  t.respond({1, 2, 3});
  t.last_flags = 0;
  auto c = co_await d->transfer(bytes(f, {0, 0, 0}), message::read(3));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 3);
  VTR_CONTRACT(r, holds(c.buffer, {1, 2, 3}));
  VTR_CONTRACT(r, t.last_flags == 0b001); // only the third was the last
}

// A register read: a write, a repeated START (no STOP between), a read, one STOP.
template <class F>
vtr::task<void> repeated_start(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target();
  t.respond({0x42, 0x43});
  const auto s0 = t.starts, rs0 = t.read_starts, p0 = t.stops;
  auto c = co_await d->transfer(bytes(f, {0x0f, 0, 0}), message::write_read(1, 2));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 3);
  VTR_CONTRACT(r, holds(c.buffer, {0x0f, 0x42, 0x43}));
  VTR_CONTRACT(r, t.starts == s0 + 2 && t.read_starts == rs0 + 1 && t.stops == p0 + 1);
  // Three segments: three STARTs, still one STOP.
  auto three = co_await d->transfer(
      bytes(f, {1, 2, 0}),
      message::write(1).then(segment_kind::write, 1).then(segment_kind::read, 1));
  VTR_CONTRACT(r, three.status.has_value());
  VTR_CONTRACT(r, t.starts == s0 + 5 && t.stops == p0 + 2);
}

// A probe finds a present device and reports nack_address for an absent one.
template <class F>
vtr::task<void> probe(F& f, report& r) {
  auto here = f.controller().attach(at(0x50));
  auto absent = f.controller().attach(at(0x60));
  VTR_CONTRACT(r, here.has_value() && absent.has_value());
  auto a = co_await here->transfer(f.buffer(), message::probe());
  VTR_CONTRACT(r, a.status.has_value() && a.transferred == 0);
  auto b = co_await absent->transfer(f.buffer(), message::probe());
  VTR_CONTRACT(r, !b.status && b.status.error() == error::nack_address);
}

// An address nobody acknowledges: nack_address, nothing moved, the lease back; the bus
// still works.
template <class F>
vtr::task<void> nack_address(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  f.target().nack_address = true;
  auto c = co_await d->transfer(bytes(f, {1, 2}), message::write(2));
  f.target().nack_address = false;
  VTR_CONTRACT(r, !c.status && c.status.error() == error::nack_address && c.transferred == 0);
  VTR_CONTRACT(r, holds(c.buffer, {1, 2}));
  VTR_CONTRACT(r, !f.target().in_transaction); // STOP sent
  auto ok = co_await d->transfer(bytes(f, {3}), message::write(1));
  VTR_CONTRACT(r, ok.status.has_value());
}

// A refused written byte: nack_data, `transferred` the bytes before it, STOP sent.
template <class F>
vtr::task<void> nack_data(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target();
  t.nack_data_at = 2;
  const auto p0 = t.stops;
  auto c = co_await d->transfer(bytes(f, {1, 2, 3, 4}), message::write(4));
  t.nack_data_at = -1;
  VTR_CONTRACT(r, !c.status && c.status.error() == error::nack_data && c.transferred == 2);
  VTR_CONTRACT(r, t.got({1, 2}) && t.stops == p0 + 1);
  // The read half of a register read never ran.
  t.clear();
  t.nack_data_at = 0;
  const auto rs0 = t.read_starts;
  auto rr = co_await d->transfer(bytes(f, {9, 0}), message::write_read(1, 1));
  t.nack_data_at = -1;
  VTR_CONTRACT(r, !rr.status && rr.status.error() == error::nack_data && rr.transferred == 0);
  VTR_CONTRACT(r, t.read_starts == rs0);
}

template <class F>
vtr::task<bool> refused(F& /*f*/, typename F::controller_type::device_type& d, vtr::lease l,
                        const message& m) {
  const std::byte* s = l.storage();
  const std::uint32_t off = l.offset(), size = l.size();
  auto c = co_await d.transfer(std::move(l), m);
  co_return !c.status && c.status.error() == error::invalid_argument && c.transferred == 0 &&
      c.buffer.storage() == s && c.buffer.offset() == off && c.buffer.size() == size;
}

// Malformed messages are refused before the bus moves, the lease back as it went in.
template <class F>
vtr::task<void> invalid_messages(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  const auto s0 = f.target().starts;
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2}), message{}));
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2}), message::write(3)));
  VTR_CONTRACT(
      r, co_await refused(f, *d, bytes(f, {1, 2}), message::read(0).then(segment_kind::write, 2)));
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {}), message::read(0)));
  message five = message::write(1);
  for (int i = 0; i < 4; ++i)
    five.then(segment_kind::write, 1);
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2, 3, 4, 5}), five));
  VTR_CONTRACT(r, f.target().starts == s0);
}

template <class D>
vtr::task<void> send_one(D& d, vtr::lease l, bool& ok) {
  auto c = co_await d.transfer(std::move(l), message::write(2));
  ok = c.status.has_value() && c.transferred == 2;
}

// Two devices' transactions at once: each reaches its own target, whole.
template <class F>
vtr::task<void> two_devices(F& f, report& r) {
  auto a = f.controller().attach(at(0x50));
  auto b = f.controller().attach(at(0x51));
  VTR_CONTRACT(r, a.has_value() && b.has_value());
  f.target().clear();
  f.second().clear();
  bool ok_a = false, ok_b = false;
  co_await vtr::when_all(send_one(*a, bytes(f, {1, 2}), ok_a),
                         send_one(*b, bytes(f, {3, 4}), ok_b));
  VTR_CONTRACT(r, ok_a && ok_b);
  VTR_CONTRACT(r, f.target().got({1, 2}) && f.second().got({3, 4}));
}

template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  const auto s0 = f.target().starts;
  io::cancel_source src;
  src.request_cancel();
  auto c = co_await d->transfer(bytes(f, {1}), message::write(1), src.token());
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled && holds(c.buffer, {1}));
  VTR_CONTRACT(r, f.target().starts == s0);
}

template <class D>
vtr::task<void> send_canceled(D& d, vtr::lease l, io::cancel_token t, bool& ok) {
  auto c = co_await d.transfer(std::move(l), message::write(4), t);
  ok = !c.buffer.empty() &&
       (c.status.has_value() ? c.transferred == 4
                             : c.status.error() == error::canceled && c.transferred <= 4);
}
inline vtr::task<void> cancel_now(io::cancel_source& s) {
  s.request_cancel();
  co_return;
}

template <class F>
vtr::task<void> cancel_in_flight(F& f, report& r) {
  auto d = f.controller().attach(at(0x50));
  VTR_CONTRACT(r, d.has_value());
  io::cancel_source src;
  bool ok = false;
  co_await vtr::when_all(send_canceled(*d, bytes(f, {1, 2, 3, 4}), src.token(), ok),
                         cancel_now(src));
  VTR_CONTRACT(r, ok && !f.target().in_transaction);
  auto c = co_await d->transfer(bytes(f, {5}), message::write(1));
  VTR_CONTRACT(r, c.status.has_value());
}

// 10-bit addressing reaches a 10-bit target, write and register read.
template <class F>
vtr::task<void> ten_bit(F& f, report& r) {
  if constexpr (requires { f.ten_bit_target(); }) {
    auto d = f.controller().attach({address::ten(0x123), 100'000});
    if (!d && d.error() == error::unsupported)
      co_return;
    VTR_CONTRACT(r, d.has_value());
    f.ten_bit_target().respond({0x77});
    auto c = co_await d->transfer(bytes(f, {0x01, 0}), message::write_read(1, 1));
    VTR_CONTRACT(r, c.status.has_value() && holds(c.buffer, {0x01, 0x77}));
    VTR_CONTRACT(r, f.ten_bit_target().got({0x01}));
  } else {
    (void)f;
    (void)r;
  }
}

template <class F>
vtr::task<void> arbitration(F& f, report& r) {
  if constexpr (requires { f.lose_arbitration(0u); }) {
    auto d = f.controller().attach(at(0x50));
    VTR_CONTRACT(r, d.has_value());
    f.lose_arbitration(1);
    auto c = co_await d->transfer(bytes(f, {1, 2, 3}), message::write(3));
    VTR_CONTRACT(r, !c.status && c.status.error() == error::arbitration_lost);
    VTR_CONTRACT(r, c.transferred == 1 && !c.buffer.empty());
    auto retry = co_await d->transfer(std::move(c.buffer), message::write(3));
    VTR_CONTRACT(r, retry.status.has_value());
  } else {
    (void)f;
    (void)r;
  }
}

template <class F>
vtr::task<void> stretch_timeout(F& f, report& r) {
  if constexpr (requires { f.stretch_past_bound(0u); }) {
    auto d = f.controller().attach(at(0x50));
    VTR_CONTRACT(r, d.has_value());
    f.stretch_past_bound(1);
    auto c = co_await d->transfer(bytes(f, {1, 2}), message::write(2));
    VTR_CONTRACT(r, !c.status && c.status.error() == error::clock_stretch_timeout);
    VTR_CONTRACT(r, c.transferred == 1);
    auto ok = co_await d->transfer(bytes(f, {3}), message::write(1));
    VTR_CONTRACT(r, ok.status.has_value());
  } else {
    (void)f;
    (void)r;
  }
}

// A stuck bus that recovery frees costs nothing visible; one it cannot free is bus_stuck
// with nothing sent.
template <class F>
vtr::task<void> stuck_bus(F& f, report& r) {
  if constexpr (requires {
                  f.stick_bus(true);
                  f.unstick_bus();
                }) {
    auto d = f.controller().attach(at(0x50));
    VTR_CONTRACT(r, d.has_value());
    f.stick_bus(true);
    auto ok = co_await d->transfer(bytes(f, {1}), message::write(1));
    VTR_CONTRACT(r, ok.status.has_value());
    f.stick_bus(false);
    const auto s0 = f.target().starts;
    auto c = co_await d->transfer(bytes(f, {1}), message::write(1));
    VTR_CONTRACT(r, !c.status && c.status.error() == error::bus_stuck && c.transferred == 0);
    VTR_CONTRACT(r, f.target().starts == s0);
    f.unstick_bus();
    auto again = co_await d->transfer(bytes(f, {2}), message::write(1));
    VTR_CONTRACT(r, again.status.has_value());
  } else {
    (void)f;
    (void)r;
  }
}

template <class F>
vtr::task<void> failures(F& f, report& r) {
  if constexpr (requires { f.inject(error::timeout); }) {
    auto d = f.controller().attach(at(0x50));
    VTR_CONTRACT(r, d.has_value());
    for (error e : {error::timeout, error::fault}) {
      f.inject(e);
      auto c = co_await d->transfer(bytes(f, {1}), message::write(1));
      VTR_CONTRACT(r, !c.status && c.status.error() == e && !c.buffer.empty());
      auto ok = co_await d->transfer(bytes(f, {2}), message::write(1));
      VTR_CONTRACT(r, ok.status.has_value());
    }
  } else {
    (void)f;
    (void)r;
  }
}

} // namespace cases

inline constexpr const char* case_names[] = {"attach_checks",
                                             "write",
                                             "read",
                                             "repeated_start",
                                             "probe",
                                             "nack_address",
                                             "nack_data",
                                             "invalid_messages",
                                             "two_devices",
                                             "cancel_before",
                                             "cancel_in_flight",
                                             "ten_bit",
                                             "arbitration",
                                             "stretch_timeout",
                                             "stuck_bus",
                                             "failures"};

template <class F>
report run_case(F& f, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"attach_checks", &attach_checks<F>},
      {"write", &cases::write<F>},
      {"read", &cases::read<F>},
      {"repeated_start", &repeated_start<F>},
      {"probe", &cases::probe<F>},
      {"nack_address", &cases::nack_address<F>},
      {"nack_data", &cases::nack_data<F>},
      {"invalid_messages", &invalid_messages<F>},
      {"two_devices", &two_devices<F>},
      {"cancel_before", &cancel_before<F>},
      {"cancel_in_flight", &cancel_in_flight<F>},
      {"ten_bit", &ten_bit<F>},
      {"arbitration", &arbitration<F>},
      {"stretch_timeout", &stretch_timeout<F>},
      {"stuck_bus", &cases::stuck_bus<F>},
      {"failures", &failures<F>},
  };
  static_assert(std::size(all) == std::size(case_names));
  report r;
  for (const auto& c : all) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no I2C contract case of that name";
  return r;
}

} // namespace vtr::i2c::testing
