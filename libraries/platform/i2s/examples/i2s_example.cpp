// Playing a tone on a simulated I2S port with two buffers in flight: while one plays the
// next is filled and queued, so the stream never runs dry; the far end counts what it
// heard and any silence.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2s/sim.hpp>

namespace i2s = vtr::i2s;

namespace {
class speaker final : public i2s::sim::sink {
public:
  void frame(std::span<const std::int32_t>) noexcept override { ++frames; }
  void silence(std::uint64_t n) noexcept override { gap += n; }
  std::uint64_t frames = 0, gap = 0;
};

constexpr std::uint32_t frames_per_buffer = 64;

// A square wave at 750 Hz (64 samples a period at 48 kHz), stereo 16-bit.
void fill(vtr::lease& l) {
  auto s = l.append(frames_per_buffer * 4);
  for (std::uint32_t i = 0; i < frames_per_buffer; ++i) {
    const std::int16_t v = i < frames_per_buffer / 2 ? 8000 : -8000;
    i2s::store_sample(s, 2 * i, 16, v);
    i2s::store_sample(s, 2 * i + 1, 16, v);
  }
}

vtr::task<void> player(i2s::sim::controller<4>::port& p, std::span<std::byte> storage, int buffers,
                       bool& ok) {
  for (int i = 0; i < buffers; ++i) {
    vtr::lease l = vtr::lease::borrow(storage);
    fill(l);
    auto c = co_await p.write(std::move(l));
    ok = ok && c.status.has_value() && (i == 0 || !c.discontinuity);
  }
}
} // namespace

int main() {
  i2s::sim::controller<4> ctl;
  speaker out;
  ctl.connect(&out, nullptr);
  auto port = ctl.open({}); // 48 kHz, stereo, 16-bit, I2S, clock controller
  if (!port)
    return 1;
  std::array<std::byte, frames_per_buffer * 4> a{}, b{};
  bool ok_a = true, ok_b = true;
  vtr::start_detached(player(*port, a, 4, ok_a));
  vtr::start_detached(player(*port, b, 4, ok_b));
  for (int i = 0; i < 1000 && ctl.in_flight() != 0; ++i)
    if (!ctl.poll())
      ctl.advance_to(ctl.next_due());
  std::printf("played %llu frames at %u Hz, %llu frames of silence\n",
              static_cast<unsigned long long>(out.frames), port->frame_rate(),
              static_cast<unsigned long long>(out.gap));
  return ok_a && ok_b && out.frames == 8 * frames_per_buffer && out.gap == 0 ? 0 : 1;
}
