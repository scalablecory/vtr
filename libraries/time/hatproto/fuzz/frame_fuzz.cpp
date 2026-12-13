// Fuzzes the frame decoder and every payload decoder. The input is a byte stream from the
// SPI link: fed whole and in chunks of input-derived sizes, both decoders must return the
// same frames and the same counters. Every returned frame's payload, and the input itself
// (frames with a matching CRC are rare in random input), go through each payload decoder;
// a payload a decoder accepts must encode back to the same bytes (one encoding per value).
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/hatproto/config.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>

using namespace vtr::hatproto;

namespace {

template <class M>
void canonical(std::span<const std::byte> p) {
  M m{};
  if (!decode(p, m))
    return;
  std::array<std::byte, max_payload> out{};
  const auto n = encode(out, m);
  if (!n || *n != p.size() || (*n != 0 && std::memcmp(out.data(), p.data(), *n) != 0))
    __builtin_trap();
}

void config_checks(std::span<const std::byte> p) {
  config_frame f;
  if (!decode(p, f))
    return;
  auto c = f.entries();
  config_entry e;
  std::size_t n = 0, bytes = config_fixed_size;
  while (c.next(e)) {
    ++n;
    bytes += config_entry_header + e.value.size();
    if (e.value.data() < p.data() || e.value.data() + e.value.size() > p.data() + p.size())
      __builtin_trap();
  }
  if (n != f.count() || bytes != p.size())
    __builtin_trap();
  config_values v;
  if (auto st = apply(f, v)) {
    if (st->applied + st->unknown != n)
      __builtin_trap();
    // What was applied writes back and applies to the same values.
    std::array<std::byte, max_payload> out{};
    config_writer w(out, config_op::values);
    if (!write(w, v))
      __builtin_trap();
    config_frame g;
    config_values v2;
    if (!decode(std::span<const std::byte>(out.data(), *w.finish()), g) || !apply(g, v2) ||
        v2.present != v.present)
      __builtin_trap();
  }
}

void payloads(std::span<const std::byte> p) {
  canonical<hello>(p);
  canonical<epoch>(p);
  canonical<cross>(p);
  canonical<stability_request>(p);
  canonical<stability_table>(p);
  canonical<receiver>(p);
  canonical<fw_begin>(p);
  canonical<fw_chunk>(p);
  canonical<fw_commit>(p);
  canonical<fw_status_request>(p);
  canonical<fw_status>(p);
  canonical<gnss_bridge>(p);
  canonical<ack>(p);
  canonical<error_reply>(p);
  config_checks(p);
}

struct record {
  std::uint8_t type;
  std::uint16_t seq;
  std::uint32_t crc;
  std::size_t size;
};

constexpr std::size_t max_records = 1024;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > (1u << 16))
    return 0;
  const std::span<const std::byte> all(reinterpret_cast<const std::byte*>(data), size);
  if (size <= max_payload)
    payloads(all);

  static record a[max_records], b[max_records];
  std::size_t na = 0, nb = 0;
  frame_decoder da, db;
  std::span<const std::byte> in = all;
  while (auto f = da.next(in)) {
    if (f->payload.size() > max_payload)
      __builtin_trap();
    payloads(f->payload);
    if (na < max_records)
      a[na++] = {static_cast<std::uint8_t>(f->type), f->seq, crc32c(f->payload), f->payload.size()};
  }
  if (!in.empty())
    __builtin_trap();
  // Chunk sizes from the input's own bytes.
  std::size_t pos = 0, k = 0;
  while (pos < size) {
    const std::size_t n = 1 + (size != 0 ? data[k++ % size] % 61 : 0);
    std::span<const std::byte> c = all.subspan(pos, n < size - pos ? n : size - pos);
    pos += c.size();
    while (auto f = db.next(c))
      if (nb < max_records)
        b[nb++] = {static_cast<std::uint8_t>(f->type), f->seq, crc32c(f->payload),
                   f->payload.size()};
  }
  const auto &ca = da.counters(), &cb = db.counters();
  if (na != nb || ca.frames != cb.frames || ca.noise_bytes != cb.noise_bytes ||
      ca.bad_version != cb.bad_version || ca.bad_length != cb.bad_length ||
      ca.bad_crc != cb.bad_crc || da.buffered() != db.buffered())
    __builtin_trap();
  for (std::size_t i = 0; i < na; ++i)
    if (a[i].type != b[i].type || a[i].seq != b[i].seq || a[i].crc != b[i].crc ||
        a[i].size != b[i].size)
      __builtin_trap();
  // Every input byte is accounted for: noise, a dropped candidate's first byte, a frame,
  // or still buffered.
  std::uint64_t frame_bytes = 0;
  for (std::size_t i = 0; i < na; ++i)
    frame_bytes += header_size + a[i].size + crc_size;
  if (na == ca.frames &&
      ca.noise_bytes + ca.bad_version + ca.bad_length + ca.bad_crc + frame_bytes + da.buffered() !=
          size)
    __builtin_trap();
  return 0;
}
