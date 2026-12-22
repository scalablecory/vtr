// Fuzzes HTTP/3's frame reader and settings: the input, cut where its first octet says,
// is read as a stream of frames. Every octet is taken exactly once, payload pieces add up
// to each frame's length, a frame ends exactly once, and a cut never changes what is
// found. SETTINGS payloads are applied pair by pair, and one-integer payloads read.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/http3/frame.hpp>
#include <vtr/quic/varint.hpp>

namespace h3 = vtr::http3;

namespace {

struct found {
  std::uint64_t type, length, payload;
};

std::vector<found> read(std::span<const std::byte> in, std::size_t step) {
  std::vector<found> out;
  std::vector<std::byte> settings;
  h3::frame_reader r;
  std::size_t at = 0;
  while (at < in.size()) {
    std::span<const std::byte> chunk = in.subspan(at, std::min(step, in.size() - at));
    at += chunk.size();
    while (!chunk.empty()) {
      const h3::frame_piece piece = r.next(chunk);
      if (piece.used > chunk.size() ||
          (piece.used == 0 && piece.what != h3::frame_piece::kind::header))
        __builtin_trap();
      chunk = chunk.subspan(piece.used);
      if (piece.what == h3::frame_piece::kind::more) {
        if (!chunk.empty() || r.held() > h3::max_frame_header_size)
          __builtin_trap();
        break;
      }
      if (piece.what == h3::frame_piece::kind::header) {
        if (!out.empty() && out.back().payload != out.back().length)
          __builtin_trap(); // a frame began before the last one ended
        out.push_back({piece.type, piece.length, 0});
        settings.clear();
      } else {
        if (out.empty() || piece.type != out.back().type)
          __builtin_trap();
        out.back().payload += piece.bytes.size();
        if (piece.type == h3::frame_type::settings)
          settings.insert(settings.end(), piece.bytes.begin(), piece.bytes.end());
      }
      if (piece.last != (out.back().payload == out.back().length))
        __builtin_trap();
      if (piece.last && out.back().type == h3::frame_type::settings) {
        h3::settings s;
        std::uint32_t seen = 0;
        vtr::quic::reader sr(settings);
        std::uint64_t id = 0, value = 0;
        while (sr.varint(id) && sr.varint(value))
          (void)h3::apply_setting(s, id, value, seen);
      }
      if (piece.last && piece.what == h3::frame_piece::kind::payload &&
          (out.back().type == h3::frame_type::goaway ||
           out.back().type == h3::frame_type::max_push_id)) {
        std::uint64_t v = 0;
        (void)h3::read_integer_payload(piece.bytes, v);
      }
    }
  }
  return out;
}

bool same(const std::vector<found>& a, const std::vector<found>& b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].type != b[i].type || a[i].length != b[i].length || a[i].payload != b[i].payload)
      return false;
  return true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::size_t step = 1 + (data[0] & 15);
  const std::vector<std::byte> in(reinterpret_cast<const std::byte*>(data) + 1,
                                  reinterpret_cast<const std::byte*>(data) + size);
  const auto whole = read(in, in.size() + 1);
  if (!same(whole, read(in, step)))
    __builtin_trap();
  return 0;
}
