// Contract suite for SPI controllers (decision 0088): the simulated controller (sim.hpp)
// and, with their register models, the BCM2835 SPI and AUX SPI and the RP1 DesignWare
// SSI drivers. The register model of a controller passes its words to a
// spi::sim::target; the fixture puts a `recorder` (below) there.
//
// Fixture requirements:
//   typename F::controller_type;  F::controller_type& controller();
//   recorder& target(std::uint32_t cs);  // the recorders on chip selects 0 and 1
//   vtr::lease buffer();                 // fresh, capacity >= 256 bytes
//   bool run(vtr::task<void>);            // drives poll() (and time) until the task ends
// Optional:
//   void inject(spi::error e, std::uint32_t after_bytes); // the next transaction moves
//       `after_bytes` and fails with e (timeout or fault); the fault cases need it
// The controller accepts mode 0, 8-bit words, MSB first, full duplex and 1 MHz on chip
// selects 0 and 1; cases needing more (LSB first, 16- and 12-bit words, half duplex,
// the other modes) pass without checking when attach() says unsupported.
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi/spi.hpp>

namespace vtr::spi::testing {

using io::testing::report;

// A target that records each transaction's wire words and answers with queued ones
// (then all ones). Fixed capacity.
class recorder final : public sim::target {
public:
  static constexpr std::size_t capacity = 64;
  void select(const device_config& c, std::uint32_t hz) noexcept override {
    ++selects;
    config = c;
    clock_hz = hz;
    received_count = 0;
    selected = true;
  }
  std::uint32_t exchange(std::uint32_t mosi) noexcept override {
    if (received_count < capacity)
      received[received_count++] = mosi;
    ++words;
    return reply_at < reply_count ? replies[reply_at++] : ~0u;
  }
  void deselect() noexcept override {
    ++deselects;
    selected = false;
  }
  // The wire words to answer with, in order.
  void respond(std::initializer_list<std::uint32_t> w) noexcept {
    reply_count = reply_at = 0;
    for (std::uint32_t v : w)
      if (reply_count < capacity)
        replies[reply_count++] = v;
  }
  [[nodiscard]] bool got(std::initializer_list<std::uint32_t> w) const noexcept {
    if (w.size() != received_count)
      return false;
    std::size_t i = 0;
    for (std::uint32_t v : w)
      if (received[i++] != v)
        return false;
    return true;
  }

  std::array<std::uint32_t, capacity> received{}, replies{};
  std::size_t received_count = 0, reply_count = 0, reply_at = 0;
  std::uint64_t selects = 0, deselects = 0, words = 0;
  device_config config{};
  std::uint32_t clock_hz = 0;
  bool selected = false;
};

namespace cases {

inline device_config basic(std::uint32_t cs = 0) noexcept {
  return {.chip_select = cs, .max_hz = 1'000'000};
}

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
  device_config bad = basic();
  bad.max_hz = 0;
  VTR_CONTRACT(r, c.attach(bad).error() == error::invalid_argument);
  bad = basic();
  bad.word_bits = 33;
  VTR_CONTRACT(r, c.attach(bad).error() == error::invalid_argument);
  bad = basic();
  bad.chip_select = 1000;
  VTR_CONTRACT(r, c.attach(bad).error() == error::invalid_argument);
  {
    auto d = c.attach(basic());
    VTR_CONTRACT(r, d.has_value());
    VTR_CONTRACT(r, d->clock_hz() > 0 && d->clock_hz() <= 1'000'000);
    VTR_CONTRACT(r, d->config() == basic());
    VTR_CONTRACT(r, c.attach(basic()).error() == error::in_use);
  }
  VTR_CONTRACT(r, c.attach(basic()).has_value()); // freed when the binding went
  co_return;
}

// A write's bytes reach the target in order, the buffer comes back unchanged, and one
// chip-select assertion covers the transaction.
template <class F>
vtr::task<void> write_bytes(F& f, report& r) {
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target(0);
  const auto before = t.selects;
  auto c = co_await d->transfer(bytes(f, {0x9f, 0x00, 0xa5}), message::write(3));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 3);
  VTR_CONTRACT(r, holds(c.buffer, {0x9f, 0x00, 0xa5}));
  VTR_CONTRACT(r, t.got({0x9f, 0x00, 0xa5}));
  VTR_CONTRACT(r, t.selects == before + 1 && t.deselects == t.selects && !t.selected);
  VTR_CONTRACT(r, t.clock_hz == d->clock_hz());
}

// A read clocks the fill word out and stores what came in.
template <class F>
vtr::task<void> read_bytes(F& f, report& r) {
  device_config cfg = basic();
  cfg.fill = 0xff;
  auto d = f.controller().attach(cfg);
  VTR_CONTRACT(r, d.has_value());
  f.target(0).respond({0x12, 0x34});
  auto c = co_await d->transfer(bytes(f, {0, 0}), message::read(2));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 2);
  VTR_CONTRACT(r, holds(c.buffer, {0x12, 0x34}));
  VTR_CONTRACT(r, f.target(0).got({0xff, 0xff}));
}

// A command then its reply, the chip select held between: one assertion.
template <class F>
vtr::task<void> write_read(F& f, report& r) {
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  auto& t = f.target(0);
  t.respond({0xee, 0xc2, 0x20, 0x18});
  const auto before = t.selects;
  auto c = co_await d->transfer(bytes(f, {0x9f, 0, 0, 0}), message::write_read(1, 3));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 4);
  VTR_CONTRACT(r, holds(c.buffer, {0x9f, 0xc2, 0x20, 0x18}));
  VTR_CONTRACT(r, t.selects == before + 1);
  VTR_CONTRACT(r, t.got({0x9f, 0x00, 0x00, 0x00}));
}

// Full duplex: each byte out is replaced by the byte that came in with it.
template <class F>
vtr::task<void> exchange(F& f, report& r) {
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  f.target(0).respond({0x01, 0x02, 0x03});
  auto c = co_await d->transfer(bytes(f, {0xa1, 0xa2, 0xa3}), message::exchange(3));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 3);
  VTR_CONTRACT(r, holds(c.buffer, {0x01, 0x02, 0x03}));
  VTR_CONTRACT(r, f.target(0).got({0xa1, 0xa2, 0xa3}));
}

// Least significant bit first: 0x01 goes out as the wire word 0x80, and a wire 0x80
// comes back as 0x01.
template <class F>
vtr::task<void> lsb_first(F& f, report& r) {
  device_config cfg = basic();
  cfg.order = bit_order::lsb_first;
  auto d = f.controller().attach(cfg);
  if (!d && d.error() == error::unsupported)
    co_return;
  VTR_CONTRACT(r, d.has_value());
  f.target(0).respond({0x80, 0x00, 0x01});
  auto c = co_await d->transfer(bytes(f, {0x01, 0x03, 0x00}), message::exchange(3));
  VTR_CONTRACT(r, c.status.has_value());
  VTR_CONTRACT(r, f.target(0).got({0x80, 0xc0, 0x00}));
  VTR_CONTRACT(r, holds(c.buffer, {0x01, 0x00, 0x80}));
}

// 16-bit words are two little-endian bytes; 12-bit words drop their top bits going out
// and read back with them zero.
template <class F>
vtr::task<void> word_sizes(F& f, report& r) {
  device_config cfg = basic();
  cfg.word_bits = 16;
  if (auto d = f.controller().attach(cfg); d) {
    f.target(0).respond({0xbeef});
    auto c = co_await d->transfer(bytes(f, {0x34, 0x12}), message::exchange(2));
    VTR_CONTRACT(r, c.status.has_value() && c.transferred == 2);
    VTR_CONTRACT(r, f.target(0).got({0x1234}));
    VTR_CONTRACT(r, holds(c.buffer, {0xef, 0xbe}));
  } else {
    VTR_CONTRACT(r, d.error() == error::unsupported);
  }
  cfg.word_bits = 12;
  if (auto d = f.controller().attach(cfg); d) {
    f.target(0).respond({0xfff});
    auto c = co_await d->transfer(bytes(f, {0x23, 0xf1}), message::exchange(2));
    VTR_CONTRACT(r, c.status.has_value());
    VTR_CONTRACT(r, f.target(0).got({0x123}));
    VTR_CONTRACT(r, holds(c.buffer, {0xff, 0x0f}));
    // A 12-bit word takes two bytes: one byte is not a whole word.
    auto odd = co_await d->transfer(bytes(f, {0x23}), message::write(1));
    VTR_CONTRACT(r, !odd.status && odd.status.error() == error::invalid_argument);
  } else {
    VTR_CONTRACT(r, d.error() == error::unsupported);
  }
}

// Each supported mode reaches the target as configured.
template <class F>
vtr::task<void> modes(F& f, report& r) {
  for (mode m : {mode::mode0, mode::mode1, mode::mode2, mode::mode3}) {
    device_config cfg = basic();
    cfg.mode = m;
    auto d = f.controller().attach(cfg);
    if (!d) {
      VTR_CONTRACT(r, m != mode::mode0 && d.error() == error::unsupported);
      continue;
    }
    auto c = co_await d->transfer(bytes(f, {0x55}), message::write(1));
    VTR_CONTRACT(r, c.status.has_value());
    VTR_CONTRACT(r, f.target(0).config.mode == m);
    VTR_CONTRACT(r, cpol(m) == (m == mode::mode2 || m == mode::mode3));
    VTR_CONTRACT(r, cpha(m) == (m == mode::mode1 || m == mode::mode3));
  }
}

// Half duplex has one data line: an exchange is refused, a command and reply work.
template <class F>
vtr::task<void> half_duplex(F& f, report& r) {
  device_config cfg = basic();
  cfg.duplex = duplex::half;
  auto d = f.controller().attach(cfg);
  if (!d && d.error() == error::unsupported)
    co_return;
  VTR_CONTRACT(r, d.has_value());
  auto refused = co_await d->transfer(bytes(f, {1, 2}), message::exchange(2));
  VTR_CONTRACT(r, !refused.status && refused.status.error() == error::invalid_argument);
  VTR_CONTRACT(r, holds(refused.buffer, {1, 2}));
  f.target(0).respond({0x00, 0x77});
  auto c = co_await d->transfer(bytes(f, {0x0b, 0}), message::write_read(1, 1));
  VTR_CONTRACT(r, c.status.has_value() && holds(c.buffer, {0x0b, 0x77}));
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
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  const auto before = f.target(0).selects;
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2}), message{}));
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2}), message::write(3)));
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2}), message::write(1)));
  VTR_CONTRACT(
      r, co_await refused(f, *d, bytes(f, {1, 2}), message::write(2).then(segment_kind::read, 0)));
  message five = message::write(1);
  for (int i = 0; i < 4; ++i)
    five.then(segment_kind::write, 1);
  VTR_CONTRACT(r, co_await refused(f, *d, bytes(f, {1, 2, 3, 4, 5}), five));
  VTR_CONTRACT(r, f.target(0).selects == before);
}

template <class D>
vtr::task<void> send_one(D& d, vtr::lease l, bool& ok) {
  auto c = co_await d.transfer(std::move(l), message::write(4));
  ok = c.status.has_value() && c.transferred == 4;
}

// Two devices' transactions in flight at once: each reaches its own target whole, one
// after the other.
template <class F>
vtr::task<void> two_devices(F& f, report& r) {
  auto a = f.controller().attach(basic(0));
  auto b = f.controller().attach(basic(1));
  VTR_CONTRACT(r, a.has_value() && b.has_value());
  bool ok_a = false, ok_b = false;
  const auto sa = f.target(0).selects, sb = f.target(1).selects;
  co_await vtr::when_all(send_one(*a, bytes(f, {1, 2, 3, 4}), ok_a),
                         send_one(*b, bytes(f, {5, 6, 7, 8}), ok_b));
  VTR_CONTRACT(r, ok_a && ok_b);
  VTR_CONTRACT(r, f.target(0).got({1, 2, 3, 4}) && f.target(1).got({5, 6, 7, 8}));
  VTR_CONTRACT(r, f.target(0).selects == sa + 1 && f.target(1).selects == sb + 1);
}

template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  const auto before = f.target(0).selects;
  io::cancel_source src;
  src.request_cancel();
  auto c = co_await d->transfer(bytes(f, {1, 2}), message::write(2), src.token());
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled && c.transferred == 0);
  VTR_CONTRACT(r, holds(c.buffer, {1, 2}));
  VTR_CONTRACT(r, f.target(0).selects == before);
}

template <class D>
vtr::task<void> send_canceled(D& d, vtr::lease l, io::cancel_token t, bool& ok) {
  auto c = co_await d.transfer(std::move(l), message::write(8), t);
  ok = !c.buffer.empty() &&
       (c.status.has_value() ? c.transferred == 8
                             : c.status.error() == error::canceled && c.transferred <= 8);
}
inline vtr::task<void> cancel_now(io::cancel_source& s) {
  s.request_cancel();
  co_return;
}

// A cancel while the transaction is queued or moving: canceled (with what moved) or
// done, the lease back, the chip select released, and the bus still works.
template <class F>
vtr::task<void> cancel_in_flight(F& f, report& r) {
  auto d = f.controller().attach(basic());
  VTR_CONTRACT(r, d.has_value());
  io::cancel_source src;
  bool ok = false;
  co_await vtr::when_all(send_canceled(*d, bytes(f, {1, 2, 3, 4, 5, 6, 7, 8}), src.token(), ok),
                         cancel_now(src));
  VTR_CONTRACT(r, ok);
  VTR_CONTRACT(r, !f.target(0).selected);
  auto c = co_await d->transfer(bytes(f, {9}), message::write(1));
  VTR_CONTRACT(r, c.status.has_value() && f.target(0).got({9}));
}

// An injected timeout or controller fault fails the transaction with the lease back and
// the chip select released; the next transaction works.
template <class F>
vtr::task<void> failures(F& f, report& r) {
  if constexpr (requires { f.inject(error::timeout, 0u); }) {
    auto d = f.controller().attach(basic());
    VTR_CONTRACT(r, d.has_value());
    for (error e : {error::timeout, error::fault}) {
      f.inject(e, 1);
      auto c = co_await d->transfer(bytes(f, {1, 2, 3}), message::write(3));
      VTR_CONTRACT(r, !c.status && c.status.error() == e && c.transferred <= 3);
      VTR_CONTRACT(r, !c.buffer.empty() && !f.target(0).selected);
      auto ok = co_await d->transfer(bytes(f, {4}), message::write(1));
      VTR_CONTRACT(r, ok.status.has_value() && f.target(0).got({4}));
    }
  } else {
    (void)f;
    (void)r;
  }
}

} // namespace cases

inline constexpr const char* case_names[] = {"attach_checks",    "write_bytes", "read_bytes",
                                             "write_read",       "exchange",    "lsb_first",
                                             "word_sizes",       "modes",       "half_duplex",
                                             "invalid_messages", "two_devices", "cancel_before",
                                             "cancel_in_flight", "failures"};

template <class F>
report run_case(F& f, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"attach_checks", &attach_checks<F>},
      {"write_bytes", &write_bytes<F>},
      {"read_bytes", &read_bytes<F>},
      {"write_read", &cases::write_read<F>},
      {"exchange", &cases::exchange<F>},
      {"lsb_first", &lsb_first<F>},
      {"word_sizes", &word_sizes<F>},
      {"modes", &modes<F>},
      {"half_duplex", &half_duplex<F>},
      {"invalid_messages", &invalid_messages<F>},
      {"two_devices", &two_devices<F>},
      {"cancel_before", &cancel_before<F>},
      {"cancel_in_flight", &cancel_in_flight<F>},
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
  r.expr = "no SPI contract case of that name";
  return r;
}

} // namespace vtr::spi::testing
