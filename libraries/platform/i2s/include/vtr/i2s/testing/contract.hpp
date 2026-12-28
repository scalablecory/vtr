// Contract suite for I²S controllers (decision 0088): the simulated controller (sim.hpp)
// and, with their register models, the BCM2835 PCM and RP1 I²S drivers. The register
// model of a controller plays into an i2s::sim::sink and captures from an
// i2s::sim::source; the fixture puts a `wire` (below) at both.
//
// Fixture requirements:
//   typename F::controller_type;  F::controller_type& controller();
//   wire& far_end();            // the sink and source on the other side
//   vtr::lease buffer();        // fresh, capacity >= 256 bytes
//   bool run(vtr::task<void>);   // drives poll() (and time) until the task ends
//   void pass(std::uint32_t frames); // lets that many frame times go by (no poll)
// Optional:
//   void inject(i2s::error e);  // the next operation to start fails (timeout or fault)
// The controller opens 48 kHz stereo 16-bit I²S as clock controller; cases needing more
// (24-bit samples in 32-bit slots, DSP A with four slots) pass without checking when
// open() says unsupported, and so do those of reads for a port that only plays.
#pragma once

#include <array>
#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::i2s::testing {

using io::testing::report;

// The far end: records the samples played (and the silence between), and sends samples
// that count up from `next` (sample k of the stream is next + k).
class wire final : public sim::sink, public sim::source {
public:
  static constexpr std::size_t capacity = 128;
  void frame(std::span<const std::int32_t> s) noexcept override {
    for (std::int32_t v : s)
      if (played_count < capacity)
        played[played_count++] = v;
    ++frames_played;
  }
  void silence(std::uint64_t frames) noexcept override { silence_frames += frames; }
  void frame(std::span<std::int32_t> s) noexcept override {
    for (auto& v : s)
      v = next++;
    ++frames_sent;
  }
  [[nodiscard]] bool heard(std::initializer_list<std::int32_t> v) const noexcept {
    if (v.size() != played_count)
      return false;
    std::size_t i = 0;
    for (std::int32_t x : v)
      if (played[i++] != x)
        return false;
    return true;
  }
  void clear() noexcept { played_count = 0; }

  std::array<std::int32_t, capacity> played{};
  std::size_t played_count = 0;
  std::uint64_t frames_played = 0, silence_frames = 0, frames_sent = 0;
  std::int32_t next = 1;
};

namespace cases {

inline stream_config stereo16() noexcept { return {}; }

template <class F>
vtr::lease samples16(F& f, std::initializer_list<std::int16_t> v) {
  vtr::lease l = f.buffer();
  auto s = l.append(static_cast<std::uint32_t>(2 * v.size()));
  std::uint32_t i = 0;
  for (std::int16_t x : v)
    store_sample(s, i++, 16, x);
  return l;
}

template <class F>
vtr::task<void> open_checks(F& f, report& r) {
  auto& c = f.controller();
  stream_config bad = stereo16();
  bad.frame_rate = 0;
  VTR_CONTRACT(r, c.open(bad).error() == error::invalid_argument);
  bad = stereo16();
  bad.channels = 1; // I²S frames have two channels
  VTR_CONTRACT(r, c.open(bad).error() == error::invalid_argument);
  bad = stereo16();
  bad.sample_bits = 7;
  VTR_CONTRACT(r, c.open(bad).error() == error::invalid_argument);
  bad = stereo16();
  bad.slot_bits = 12; // narrower than the sample
  VTR_CONTRACT(r, c.open(bad).error() == error::invalid_argument);
  {
    auto p = c.open(stereo16());
    VTR_CONTRACT(r, p.has_value());
    VTR_CONTRACT(r, p->frame_rate() > 47'000 && p->frame_rate() < 49'000);
    VTR_CONTRACT(r, p->config() == stereo16());
    VTR_CONTRACT(r, c.open(stereo16()).error() == error::in_use);
  }
  VTR_CONTRACT(r, c.open(stereo16()).has_value()); // closed when the port went
  co_return;
}

// A buffer's frames reach the far end in order; the lease comes back whole.
template <class F>
vtr::task<void> play(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  auto c = co_await p->write(samples16(f, {1, -1, 2, -2, 32767, -32768}));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 12 && !c.discontinuity);
  VTR_CONTRACT(r, c.buffer.size() == 12);
  VTR_CONTRACT(r, f.far_end().heard({1, -1, 2, -2, 32767, -32768}));
}

template <class P>
vtr::task<void> write_into(P& p, vtr::lease l, completion& out) {
  out = co_await p.write(std::move(l));
}

// Two writes queued together play back to back: no silence, no discontinuity.
template <class F>
vtr::task<void> back_to_back(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  completion a, b;
  co_await vtr::when_all(write_into(*p, samples16(f, {1, 2, 3, 4}), a),
                         write_into(*p, samples16(f, {5, 6}), b));
  VTR_CONTRACT(r, a.status.has_value() && b.status.has_value());
  VTR_CONTRACT(r, !a.discontinuity && !b.discontinuity);
  VTR_CONTRACT(r, f.far_end().silence_frames == 0);
  VTR_CONTRACT(r, f.far_end().heard({1, 2, 3, 4, 5, 6}));
}

// A write queued after the stream ran dry: silence was played, and it says so.
template <class F>
vtr::task<void> underrun(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  auto a = co_await p->write(samples16(f, {1, 2}));
  VTR_CONTRACT(r, a.status.has_value() && !a.discontinuity);
  f.pass(10);
  auto b = co_await p->write(samples16(f, {3, 4}));
  VTR_CONTRACT(r, b.status.has_value() && b.discontinuity);
  VTR_CONTRACT(r, f.far_end().silence_frames >= 9);
  VTR_CONTRACT(r, f.far_end().heard({1, 2, 3, 4}));
}

// A read fills its frames with what arrived, sign-extended, after what the lease held.
template <class F>
  requires receiver<typename F::controller_type::port_type>
vtr::task<void> capture(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  f.far_end().next = -2;
  vtr::lease l = f.buffer();
  l.append(1)[0] = std::byte{0x5a}; // kept
  auto c = co_await p->read(std::move(l), 2);
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 8 && !c.discontinuity);
  VTR_CONTRACT(r, c.buffer.size() == 9 && c.buffer.bytes()[0] == std::byte{0x5a});
  const auto s = c.buffer.bytes().subspan(1);
  VTR_CONTRACT(r, load_sample(s, 0, 16) == -2 && load_sample(s, 1, 16) == -1 &&
                      load_sample(s, 2, 16) == 0 && load_sample(s, 3, 16) == 1);
}

// Frames that arrive with no read queued are dropped, and the next read says so.
template <class F>
  requires receiver<typename F::controller_type::port_type>
vtr::task<void> overrun(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  f.far_end().next = 0;
  auto a = co_await p->read(f.buffer(), 1);
  VTR_CONTRACT(r, a.status.has_value() && !a.discontinuity);
  f.pass(10);
  auto b = co_await p->read(f.buffer(), 1);
  VTR_CONTRACT(r, b.status.has_value() && b.discontinuity);
  // Samples 0 and 1 were the first frame; at least nine frames went by unread.
  VTR_CONTRACT(r, load_sample(b.buffer.bytes(), 0, 16) >= 2 + 2 * 9);
}

// The cases of a direction that the port does not have.
template <class F>
vtr::task<void> capture(F&, report&) {
  co_return;
}
template <class F>
vtr::task<void> overrun(F&, report&) {
  co_return;
}

// 24-bit samples in 32-bit slots: four bytes each, sign-extended.
template <class F>
vtr::task<void> wide_samples(F& f, report& r) {
  stream_config cfg = stereo16();
  cfg.sample_bits = 24;
  cfg.slot_bits = 32;
  auto p = f.controller().open(cfg);
  if (!p && p.error() == error::unsupported)
    co_return;
  VTR_CONTRACT(r, p.has_value());
  vtr::lease l = f.buffer();
  auto s = l.append(8);
  store_sample(s, 0, 24, -8388608);
  store_sample(s, 1, 24, 8388607);
  VTR_CONTRACT(r, s[3] == std::byte{0xff}); // sign-extended in storage
  auto c = co_await p->write(std::move(l));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 8);
  VTR_CONTRACT(r, f.far_end().heard({-8388608, 8388607}));
}

// DSP A with four slots a frame (TDM).
template <class F>
vtr::task<void> tdm(F& f, report& r) {
  stream_config cfg = stereo16();
  cfg.format = format::dsp_a;
  cfg.channels = 4;
  auto p = f.controller().open(cfg);
  if (!p && p.error() == error::unsupported)
    co_return;
  VTR_CONTRACT(r, p.has_value());
  auto c = co_await p->write(samples16(f, {1, 2, 3, 4, 5, 6, 7, 8}));
  VTR_CONTRACT(r, c.status.has_value() && c.transferred == 16);
  VTR_CONTRACT(r, f.far_end().heard({1, 2, 3, 4, 5, 6, 7, 8}));
  auto odd = co_await p->write(samples16(f, {1, 2}));
  VTR_CONTRACT(r, !odd.status && odd.status.error() == error::invalid_argument);
}

// Requests that are not whole frames, or have no room, are refused before anything
// changes, the lease back as it went in.
template <class F>
vtr::task<void> invalid_requests(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  auto empty = co_await p->write(f.buffer());
  VTR_CONTRACT(r, !empty.status && empty.status.error() == error::invalid_argument);
  auto partial = co_await p->write(samples16(f, {1, 2, 3}));
  VTR_CONTRACT(r, !partial.status && partial.status.error() == error::invalid_argument &&
                      partial.buffer.size() == 6);
  if constexpr (receiver<typename F::controller_type::port_type>) {
    auto none = co_await p->read(f.buffer(), 0);
    VTR_CONTRACT(r, !none.status && none.status.error() == error::invalid_argument);
    vtr::lease small = f.buffer();
    small.set_region(0, small.capacity() - 3); // three bytes of room: not one frame
    auto room = co_await p->read(std::move(small), 1);
    VTR_CONTRACT(r, !room.status && room.status.error() == error::invalid_argument &&
                        room.buffer.tailroom() == 3);
  }
  VTR_CONTRACT(r, f.far_end().frames_played == 0 && f.far_end().frames_sent == 0);
}

template <class P>
vtr::task<void> stop_soon(P& p) {
  p.stop();
  co_return;
}

// stop() ends the stream: everything pending completes stopped with its lease; the next
// write starts a fresh stream with no discontinuity.
template <class F>
vtr::task<void> stop(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  completion a, b;
  co_await vtr::when_all(write_into(*p, samples16(f, {1, 2, 3, 4}), a),
                         write_into(*p, samples16(f, {5, 6}), b), stop_soon(*p));
  VTR_CONTRACT(r, !a.status && a.status.error() == error::stopped && !a.buffer.empty());
  VTR_CONTRACT(r, !b.status && b.status.error() == error::stopped && !b.buffer.empty());
  VTR_CONTRACT(r, a.transferred <= 8 && b.transferred == 0);
  f.pass(10);
  auto c = co_await p->write(samples16(f, {7, 8}));
  VTR_CONTRACT(r, c.status.has_value() && !c.discontinuity);
}

template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  io::cancel_source src;
  src.request_cancel();
  auto c = co_await p->write(samples16(f, {1, 2}), src.token());
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled && c.transferred == 0);
  VTR_CONTRACT(r, f.far_end().frames_played == 0);
}

template <class P>
vtr::task<void> write_canceled(P& p, vtr::lease l, io::cancel_token t, completion& out) {
  out = co_await p.write(std::move(l), t);
}
inline vtr::task<void> cancel_now(io::cancel_source& s) {
  s.request_cancel();
  co_return;
}

// A cancel of a queued write takes it out; the writes around it play on.
template <class F>
vtr::task<void> cancel_queued(F& f, report& r) {
  auto p = f.controller().open(stereo16());
  VTR_CONTRACT(r, p.has_value());
  io::cancel_source src;
  completion a, b, c;
  co_await vtr::when_all(write_into(*p, samples16(f, {1, 2}), a),
                         write_canceled(*p, samples16(f, {3, 4}), src.token(), b),
                         write_into(*p, samples16(f, {5, 6}), c), cancel_now(src));
  VTR_CONTRACT(r, a.status.has_value() && c.status.has_value());
  VTR_CONTRACT(r, !b.status && b.status.error() == error::canceled && !b.buffer.empty());
  VTR_CONTRACT(r, f.far_end().heard({1, 2, 5, 6}));
}

template <class F>
vtr::task<void> failures(F& f, report& r) {
  if constexpr (requires { f.inject(error::timeout); }) {
    auto p = f.controller().open(stereo16());
    VTR_CONTRACT(r, p.has_value());
    for (error e : {error::timeout, error::fault}) {
      f.inject(e);
      auto c = co_await p->write(samples16(f, {1, 2}));
      VTR_CONTRACT(r, !c.status && c.status.error() == e && !c.buffer.empty());
      auto ok = co_await p->write(samples16(f, {3, 4}));
      VTR_CONTRACT(r, ok.status.has_value());
    }
  } else {
    (void)f;
    (void)r;
  }
}

} // namespace cases

inline constexpr const char* case_names[] = {
    "open_checks",   "play",          "back_to_back", "underrun",         "capture",
    "overrun",       "wide_samples",  "tdm",          "invalid_requests", "stop",
    "cancel_before", "cancel_queued", "failures"};

template <class F>
report run_case(F& f, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"open_checks", &open_checks<F>},
      {"play", &play<F>},
      {"back_to_back", &back_to_back<F>},
      {"underrun", &underrun<F>},
      {"capture", &capture<F>},
      {"overrun", &overrun<F>},
      {"wide_samples", &wide_samples<F>},
      {"tdm", &tdm<F>},
      {"invalid_requests", &invalid_requests<F>},
      {"stop", &cases::stop<F>},
      {"cancel_before", &cancel_before<F>},
      {"cancel_queued", &cancel_queued<F>},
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
  r.expr = "no I2S contract case of that name";
  return r;
}

} // namespace vtr::i2s::testing
