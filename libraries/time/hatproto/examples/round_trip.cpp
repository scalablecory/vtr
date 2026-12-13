// Standalone example: the HAT's side writes an epoch frame and a $PVTRT sentence; the
// Pi's side finds the frame in an SPI transaction full of idle bytes, decodes it, and
// parses a $PVTRC command.
#include <array>
#include <cstdio>
#include <span>

#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/hatproto/text.hpp>

using namespace vtr::hatproto;

int main() {
  // HAT: the second's record.
  epoch e;
  e.tai_seconds = 1'797'000'037;
  e.mode = mode::lock;
  e.edges = edge::all;
  e.ensemble_offset = -3 * scaled_ns_per_ns / 2; // -1.5 ns
  e.member_count = 1;
  e.members[0] = {member_id::ocxo, true, 0, 65536, 0, 0, weight_one};
  std::array<std::byte, 64 + max_frame> spi{}; // idle 0x00 around the frame
  const auto n = encode_frame(std::span(spi).subspan(20), 41, e);
  if (!n)
    return 1;

  // Pi: one transaction, possibly several frames.
  frame_decoder d;
  std::span<const std::byte> in(spi);
  while (auto f = d.next(in)) {
    epoch got;
    if (f->type != frame_type::epoch || !decode(f->payload, got))
      return 1;
    std::printf("frame seq %u: TAI %lld, %u member(s), ensemble PPS %+.3f ns\n",
                static_cast<unsigned>(f->seq), static_cast<long long>(got.tai_seconds),
                static_cast<unsigned>(got.member_count),
                static_cast<double>(got.ensemble_offset) / scaled_ns_per_ns);
  }
  std::printf("frames %llu, idle bytes %llu\n",
              static_cast<unsigned long long>(d.counters().frames),
              static_cast<unsigned long long>(d.counters().noise_bytes));

  // HAT: the same second as text.
  pvtrt t;
  t.time = {2026, 12, 12, 14, 46, 18};
  t.mode = e.mode;
  t.ensemble_offset = e.ensemble_offset;
  std::array<char, max_sentence> line{};
  const auto m = format_sentence(line, t);
  if (!m)
    return 1;
  std::fwrite(line.data(), 1, *m, stdout);

  // HAT: a command from the Pi.
  const auto c = parse_command("$PVTRC,BAUD,230400*54\r\n");
  if (!c)
    return 1;
  std::printf("command %.*s with %u argument(s)\n", static_cast<int>(c->name.size()),
              c->name.data(), static_cast<unsigned>(c->arg_count));
  return 0;
}
