// The bodies of payloads.hpp's functions. Their declarations and contracts are in
// `../payloads.hpp`, which includes this file at its end; included first, it includes
// payloads.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/hatproto/payloads.hpp> // IWYU pragma: keep

namespace vtr::hatproto {

[[nodiscard]] constexpr const char* describe(mode now) noexcept {
  switch (now) {
  case mode::warm_up:
    return "warming up";
  case mode::acquire:
    return "closing in";
  case mode::lock:
    return "locked";
  case mode::holdover:
    return "on its own";
  case mode::recovery:
    return "coming back";
  }
  return "in a state that this program does not know";
}

} // namespace vtr::hatproto

namespace vtr::hatproto {

namespace detail {

inline size_result finish(const writer& w) noexcept {
  if (w.failed())
    return std::unexpected(error::no_room);
  return w.size();
}

inline status finish(const reader& r) noexcept {
  if (r.failed())
    return std::unexpected(error::truncated);
  if (!r.at_end())
    return std::unexpected(error::trailing);
  return {};
}

inline void put(writer& w, const version_triple& v) noexcept {
  w.u16(v.major);
  w.u16(v.minor);
  w.u16(v.patch);
}

inline version_triple get_version(reader& r) noexcept {
  version_triple v;
  v.major = r.u16();
  v.minor = r.u16();
  v.patch = r.u16();
  return v;
}

inline status check_count(const reader& r, std::size_t count, std::size_t max,
                          std::size_t record) noexcept {
  if (r.failed())
    return std::unexpected(error::truncated);
  if (count > max || r.remaining() != count * record)
    return std::unexpected(error::bad_count);
  return {};
}

} // namespace detail

} // namespace vtr::hatproto

namespace vtr::hatproto {

constexpr status check(const hello& h) noexcept {
  if (h.slot > 1)
    return std::unexpected(error::bad_value);
  if (h.receiver_fw_size > hello::max_receiver_fw)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < h.receiver_fw_size; ++i)
    if (!detail::printable(h.receiver_fw[i]))
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const hello& h) noexcept {
  if (auto c = check(h); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u16(h.board_revision);
  detail::put(w, h.firmware);
  w.u8(h.slot);
  w.u32(h.capabilities);
  w.u8(h.receiver_fw_size);
  w.bytes(std::as_bytes(std::span(h.receiver_fw.data(), h.receiver_fw_size)));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, hello& h) noexcept {
  detail::reader r(in);
  h.board_revision = r.u16();
  h.firmware = detail::get_version(r);
  h.slot = r.u8();
  h.capabilities = r.u32();
  h.receiver_fw_size = r.u8();
  if (auto c = detail::check_count(r, h.receiver_fw_size, hello::max_receiver_fw, 1); !c)
    return c;
  const auto s = r.bytes(h.receiver_fw_size);
  for (std::size_t i = 0; i < s.size(); ++i)
    h.receiver_fw[i] = static_cast<char>(s[i]);
  if (auto c = detail::finish(r); !c)
    return c;
  return check(h);
}

constexpr status check(const epoch& e) noexcept {
  if (!valid(e.mode) || (e.edges & ~edge::all) != 0)
    return std::unexpected(error::bad_value);
  if (e.member_count > epoch::max_members)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < e.member_count; ++i)
    if (e.members[i].weight > weight_one)
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const epoch& e) noexcept {
  if (auto c = check(e); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(e.tai_seconds);
  w.u8(static_cast<std::uint8_t>(e.mode));
  w.u8(e.edges);
  w.i64(e.gnss_offset);
  w.i64(e.ocxo_offset);
  w.i64(e.ensemble_offset);
  w.u64(e.time_sigma);
  w.u8(e.member_count);
  for (std::size_t i = 0; i < e.member_count; ++i) {
    const member& m = e.members[i];
    w.u8(m.id);
    w.u8(m.present ? 1 : 0);
    w.i64(m.phase);
    w.u64(m.phase_sigma);
    w.i64(m.frequency);
    w.u64(m.frequency_sigma);
    w.u32(m.weight);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, epoch& e) noexcept {
  detail::reader r(in);
  e.tai_seconds = r.i64();
  e.mode = static_cast<mode>(r.u8());
  e.edges = r.u8();
  e.gnss_offset = r.i64();
  e.ocxo_offset = r.i64();
  e.ensemble_offset = r.i64();
  e.time_sigma = r.u64();
  e.member_count = r.u8();
  if (auto c = detail::check_count(r, e.member_count, epoch::max_members, epoch::member_size); !c)
    return c;
  for (std::size_t i = 0; i < e.member_count; ++i) {
    member& m = e.members[i];
    m.id = r.u8();
    const std::uint8_t flags = r.u8();
    if (flags > 1)
      return std::unexpected(error::bad_value);
    m.present = flags != 0;
    m.phase = r.i64();
    m.phase_sigma = r.u64();
    m.frequency = r.i64();
    m.frequency_sigma = r.u64();
    m.weight = r.u32();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(e);
}

constexpr status check(const cross& x) noexcept {
  if ((x.flags & ~cross_flag::all) != 0)
    return std::unexpected(error::bad_value);
  if (x.marker_count > cross::max_markers)
    return std::unexpected(error::bad_count);
  for (std::size_t i = 0; i < x.marker_count; ++i)
    if (x.markers[i].offset < 0 || x.markers[i].offset >= scaled_ns_per_second)
      return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const cross& x) noexcept {
  if (auto c = check(x); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(x.tai_seconds);
  w.u8(x.flags);
  w.u64(x.ensemble_pps.cycles);
  w.u32(x.ensemble_pps.fraction);
  w.u64(x.gnss_pps.cycles);
  w.u32(x.gnss_pps.fraction);
  w.i64(x.pi_frequency);
  w.u64(x.pi_frequency_sigma);
  w.u8(x.marker_count);
  for (std::size_t i = 0; i < x.marker_count; ++i) {
    const marker& m = x.markers[i];
    w.u32(m.seq);
    w.i64(m.offset);
    w.u64(m.count.cycles);
    w.u32(m.count.fraction);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, cross& x) noexcept {
  detail::reader r(in);
  x.tai_seconds = r.i64();
  x.flags = r.u8();
  x.ensemble_pps.cycles = r.u64();
  x.ensemble_pps.fraction = r.u32();
  x.gnss_pps.cycles = r.u64();
  x.gnss_pps.fraction = r.u32();
  x.pi_frequency = r.i64();
  x.pi_frequency_sigma = r.u64();
  x.marker_count = r.u8();
  if (auto c = detail::check_count(r, x.marker_count, cross::max_markers, cross::marker_size); !c)
    return c;
  for (std::size_t i = 0; i < x.marker_count; ++i) {
    marker& m = x.markers[i];
    m.seq = r.u32();
    m.offset = r.i64();
    m.count.cycles = r.u64();
    m.count.fraction = r.u32();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(x);
}

constexpr status check(const stability_request& s) noexcept {
  if (!valid(s.statistic))
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const stability_request& s) noexcept {
  if (auto c = check(s); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(s.member);
  w.u8(static_cast<std::uint8_t>(s.statistic));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, stability_request& s) noexcept {
  detail::reader r(in);
  s.member = r.u8();
  s.statistic = static_cast<statistic>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(s);
}

constexpr status check(const stability_table& t) noexcept {
  if (!valid(t.statistic))
    return std::unexpected(error::bad_value);
  if (t.point_count > stability_table::max_points)
    return std::unexpected(error::bad_count);
  std::uint64_t last_tau = 0;
  for (std::size_t i = 0; i < t.point_count; ++i) {
    const stability_point& p = t.points[i];
    if (p.tau_ns <= last_tau || !detail::finite(p.value) || !detail::finite(p.lower) ||
        !detail::finite(p.upper) || !(p.lower >= 0) || !(p.lower <= p.value) ||
        !(p.value <= p.upper))
      return std::unexpected(error::bad_value);
    last_tau = p.tau_ns;
  }
  return {};
}

inline size_result encode(std::span<std::byte> out, const stability_table& t) noexcept {
  if (auto c = check(t); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(t.member);
  w.u8(static_cast<std::uint8_t>(t.statistic));
  w.u8(t.point_count);
  for (std::size_t i = 0; i < t.point_count; ++i) {
    const stability_point& p = t.points[i];
    w.u64(p.tau_ns);
    w.f64(p.value);
    w.f64(p.lower);
    w.f64(p.upper);
  }
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, stability_table& t) noexcept {
  detail::reader r(in);
  t.member = r.u8();
  t.statistic = static_cast<statistic>(r.u8());
  t.point_count = r.u8();
  if (auto c = detail::check_count(r, t.point_count, stability_table::max_points,
                                   stability_table::point_size);
      !c)
    return c;
  for (std::size_t i = 0; i < t.point_count; ++i) {
    stability_point& p = t.points[i];
    p.tau_ns = r.u64();
    p.value = r.f64();
    p.lower = r.f64();
    p.upper = r.f64();
  }
  if (auto c = detail::finish(r); !c)
    return c;
  return check(t);
}

constexpr status check(const receiver& v) noexcept {
  if (static_cast<std::uint8_t>(v.survey) > 3)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const receiver& v) noexcept {
  if (auto c = check(v); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.i64(v.tai_seconds);
  w.u8(v.has_quantization ? 1 : 0);
  w.i64(v.quantization);
  w.u8(static_cast<std::uint8_t>(v.survey));
  w.u32(v.survey_seconds);
  w.u32(v.survey_accuracy_mm);
  w.u32(v.alarms);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, receiver& v) noexcept {
  detail::reader r(in);
  v.tai_seconds = r.i64();
  const std::uint8_t flags = r.u8();
  v.quantization = r.i64();
  v.survey = static_cast<survey_state>(r.u8());
  v.survey_seconds = r.u32();
  v.survey_accuracy_mm = r.u32();
  v.alarms = r.u32();
  if (auto c = detail::finish(r); !c)
    return c;
  if (flags > 1)
    return std::unexpected(error::bad_value);
  v.has_quantization = flags != 0;
  return check(v);
}

constexpr status check(const fw_begin& b) noexcept {
  if (b.image_size == 0)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_begin& b) noexcept {
  if (auto c = check(b); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u32(b.image_size);
  w.bytes(b.sha256);
  detail::put(w, b.version);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_begin& b) noexcept {
  detail::reader r(in);
  b.image_size = r.u32();
  const auto h = r.bytes(32);
  for (std::size_t i = 0; i < h.size(); ++i)
    b.sha256[i] = h[i];
  b.version = detail::get_version(r);
  if (auto c = detail::finish(r); !c)
    return c;
  return check(b);
}

constexpr status check(const fw_chunk& c) noexcept {
  if (c.data.empty() || c.data.size() > fw_chunk::max_data)
    return std::unexpected(error::bad_count);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_chunk& c) noexcept {
  if (auto k = check(c); !k)
    return std::unexpected(k.error());
  detail::writer w(out);
  w.u32(c.offset);
  w.u16(static_cast<std::uint16_t>(c.data.size()));
  w.bytes(c.data);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_chunk& c) noexcept {
  detail::reader r(in);
  c.offset = r.u32();
  const std::uint16_t n = r.u16();
  if (auto k = detail::check_count(r, n, fw_chunk::max_data, 1); !k)
    return k;
  c.data = r.bytes(n);
  if (auto k = detail::finish(r); !k)
    return k;
  return check(c);
}

inline status decode(std::span<const std::byte> in, fw_commit&) noexcept {
  return detail::finish(detail::reader(in));
}

inline status decode(std::span<const std::byte> in, fw_status_request&) noexcept {
  return detail::finish(detail::reader(in));
}

constexpr status check(const fw_status& s) noexcept {
  if (static_cast<std::uint8_t>(s.state) > 4 || static_cast<std::uint8_t>(s.result) > 4)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const fw_status& s) noexcept {
  if (auto c = check(s); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(s.state));
  w.u32(s.received);
  w.u8(static_cast<std::uint8_t>(s.result));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, fw_status& s) noexcept {
  detail::reader r(in);
  s.state = static_cast<fw_state>(r.u8());
  s.received = r.u32();
  s.result = static_cast<fw_result>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(s);
}

inline size_result encode(std::span<std::byte> out, const gnss_bridge& g) noexcept {
  detail::writer w(out);
  w.u8(g.enter ? 1 : 0);
  w.u8(g.boot_download ? 1 : 0);
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, gnss_bridge& g) noexcept {
  detail::reader r(in);
  const std::uint8_t enter = r.u8();
  const std::uint8_t boot = r.u8();
  if (auto c = detail::finish(r); !c)
    return c;
  if (enter > 1 || boot > 1)
    return std::unexpected(error::bad_value);
  g.enter = enter != 0;
  g.boot_download = boot != 0;
  return {};
}

inline size_result encode(std::span<std::byte> out, const ack& a) noexcept {
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(a.request));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, ack& a) noexcept {
  detail::reader r(in);
  a.request = static_cast<frame_type>(r.u8());
  return detail::finish(r);
}

constexpr status check(const error_reply& e) noexcept {
  const auto f = static_cast<std::uint8_t>(e.fault);
  if (f < 1 || f > 5)
    return std::unexpected(error::bad_value);
  return {};
}

inline size_result encode(std::span<std::byte> out, const error_reply& e) noexcept {
  if (auto c = check(e); !c)
    return std::unexpected(c.error());
  detail::writer w(out);
  w.u8(static_cast<std::uint8_t>(e.fault));
  w.u8(static_cast<std::uint8_t>(e.request));
  return detail::finish(w);
}

inline status decode(std::span<const std::byte> in, error_reply& e) noexcept {
  detail::reader r(in);
  e.fault = static_cast<fault>(r.u8());
  e.request = static_cast<frame_type>(r.u8());
  if (auto c = detail::finish(r); !c)
    return c;
  return check(e);
}

template <class M>
size_result encode_frame(std::span<std::byte> out, std::uint16_t seq, const M& m) noexcept {
  if (out.size() < header_size + crc_size)
    return std::unexpected(error::no_room);
  const std::size_t room = out.size() - header_size - crc_size;
  const auto n = encode(out.subspan(header_size, room < max_payload ? room : max_payload), m);
  if (!n)
    return n;
  return seal_frame(out, M::type, seq, *n);
}

} // namespace vtr::hatproto
