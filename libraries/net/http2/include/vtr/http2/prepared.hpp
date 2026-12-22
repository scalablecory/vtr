// Prepared header sets for HTTP/2 (decision 0048; the HTTP/1.1 form is decision 0028):
// fields validated and HPACK-encoded once, with the dynamic table off, so the image is
// valid in any connection at any table state and is copied into a field block as it is.
//
//   constexpr auto common = http2::prepare([] {
//     return std::array{http::field{"Server", "vtr"}, http::field{"Cache-Control", "no-store"}};
//   });
//   constexpr auto ok = http2::prepare_response<200>([] {
//     return std::array{http::field{"Content-Type", "text/html"}};
//   });   // ":status: 200" (static index 8), then the field
//
// Each field is a static-table index when the table holds it whole, otherwise a literal
// without indexing (an indexed name when the static table has the name), each string
// Huffman-coded when that is shorter. Names are lowercased (RFC 9113 8.2.1). Refused, at
// compile time or with an error: what HTTP/1.1 sets refuse (an invalid field, one the
// connection writes), the connection-specific fields of RFC 9113 8.2.2 (Keep-Alive,
// Proxy-Connection, Upgrade, TE), and values with leading or trailing whitespace.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/http/prepared.hpp>
#include <vtr/http2/hpack.hpp>

namespace vtr::http2 {

// A prepared HPACK image as a connection uses it; borrowed (the image must outlive every
// field block it is copied into).
struct prepared_view {
  std::span<const std::byte> image;
  std::uint16_t status = 0; // the :status the image starts with (0: none)
  std::uint8_t count = 0;   // fields, :status not counted
  std::uint8_t flags = 0;   // http::prepared_has bits
  http::prepared_for use = http::prepared_for::response;
  std::uint8_t status_bytes = 0; // octets of the :status representation at the start
  [[nodiscard]] constexpr bool has(http::prepared_has f) const noexcept { return (flags & f) != 0; }
  [[nodiscard]] constexpr bool empty() const noexcept { return image.empty(); }
};

namespace detail {

constexpr bool h2_owned(std::string_view name, http::prepared_for use,
                        std::uint16_t status) noexcept {
  return http::detail::owned_by_connection(name, use, status) || http::iequal(name, "Keep-Alive") ||
         http::iequal(name, "Proxy-Connection") || http::iequal(name, "Upgrade") ||
         http::iequal(name, "TE");
}

constexpr bool h2_value_ok(std::string_view v) noexcept {
  if (!http::detail::prepared_value_ok(v))
    return false;
  return v.empty() ||
         (v.front() != ' ' && v.front() != '\t' && v.back() != ' ' && v.back() != '\t');
}

struct block_meta {
  std::size_t size = 0;
  std::uint8_t count = 0, flags = 0, status_bytes = 0;
};

// One field without the dynamic table; writes it when `out` is non-null; returns its size.
constexpr std::size_t put_field(std::byte* out, std::string_view name,
                                std::string_view value) noexcept {
  const hpack::table_match m = hpack::find_static(name, value);
  std::byte tmp[16]{};
  std::byte* p = out ? out : tmp;
  if (m.full) {
    return field_coding::encode_integer(p, m.full, 7, 0x80);
  }
  std::size_t n = field_coding::encode_integer(p, m.name, 4, 0x00);
  if (m.name == 0)
    n = out ? n + field_coding::encode_string(out + n, name, true)
            : n + field_coding::string_size(name, true);
  return out ? n + field_coding::encode_string(out + n, value)
             : n + field_coding::string_size(value);
}

constexpr std::expected<block_meta, http::prepare_error>
build_block(std::span<const http::field> fields, std::uint16_t status, http::prepared_for use,
            std::byte* out) noexcept {
  if (status != 0 && (status < 100 || status > 999))
    return std::unexpected(http::prepare_error::bad_status);
  if (fields.size() > 255)
    return std::unexpected(http::prepare_error::too_many);
  block_meta m;
  if (status != 0) {
    // :status is exactly three digits (RFC 9113 8.3.2), and this runs in constant
    // evaluation for a prepared set: written in place.
    const char digits[3] = {static_cast<char>('0' + status / 100),
                            static_cast<char>('0' + status / 10 % 10),
                            static_cast<char>('0' + status % 10)};
    m.size += put_field(out ? out + m.size : nullptr, ":status", std::string_view(digits, 3));
    m.status_bytes = static_cast<std::uint8_t>(m.size);
  }
  for (const http::field& f : fields) {
    if (!http::detail::prepared_name_ok(f.name) || !h2_value_ok(f.value))
      return std::unexpected(http::prepare_error::invalid_field);
    if (h2_owned(f.name, use, status))
      return std::unexpected(http::prepare_error::owned_field);
    m.flags = static_cast<std::uint8_t>(m.flags | http::detail::prepared_flag(f.name));
    m.size += put_field(out ? out + m.size : nullptr, f.name, f.value);
  }
  m.count = static_cast<std::uint8_t>(fields.size());
  return m;
}

} // namespace detail

// A set prepared at compile time: exactly its HPACK bytes, and what it holds.
template <std::size_t N>
struct prepared_block {
  std::array<std::byte, N> bytes{};
  std::uint16_t status = 0;
  std::uint8_t count = 0, flags = 0;
  http::prepared_for use = http::prepared_for::response;
  std::uint8_t status_bytes = 0;
  [[nodiscard]] constexpr prepared_view view() const noexcept {
    return {std::span<const std::byte>(bytes.data(), N), status, count, flags, use, status_bytes};
  }
  constexpr operator prepared_view() const noexcept { return view(); } // NOLINT: by design
};

namespace detail {
template <http::prepared_for Use, std::uint16_t Status, class F>
consteval auto prepare_block_at_compile_time() {
  constexpr auto fields = F{}();
  constexpr auto meta = build_block(std::span<const http::field>(fields), Status, Use, nullptr);
  static_assert(meta.has_value(), "a prepared set holds an invalid field, or one the "
                                  "connection writes itself (see vtr/http2/prepared.hpp)");
  prepared_block<meta->size> p{};
  (void)build_block(std::span<const http::field>(fields), Status, Use, p.bytes.data());
  p.status = Status;
  p.count = meta->count;
  p.status_bytes = meta->status_bytes;
  p.flags = meta->flags;
  p.use = Use;
  return p;
}
} // namespace detail

// Fields for any response. `F` is a captureless lambda returning a std::array of
// http::field (the same lambda can prepare the HTTP/1.1 image with http::prepare).
template <class F>
consteval auto prepare(F) {
  return detail::prepare_block_at_compile_time<http::prepared_for::response, 0, F>();
}
// Fields for requests (Host allowed).
template <class F>
consteval auto prepare_request_fields(F) {
  return detail::prepare_block_at_compile_time<http::prepared_for::request, 0, F>();
}
// :status first, then the fields.
template <std::uint16_t Status, class F>
consteval auto prepare_response(F) {
  static_assert(Status >= 100 && Status <= 999, "a status is three digits");
  return detail::prepare_block_at_compile_time<http::prepared_for::response, Status, F>();
}

// Head `H`'s HPACK image (http::head_type): what a response whose HTTP/1.1 image is
// http::prepared_head<H> sends on HTTP/2. Instantiated only by a server that looks it up
// (head_pairs), so a program without HTTP/2 holds none.
template <http::head_type H>
inline constexpr auto prepared_head =
    detail::prepare_block_at_compile_time<http::prepared_for::response, H::status,
                                          http::detail::fields_of<H>>();

// A head's two images: where its HTTP/1.1 image is (one prepared_head object per head and
// program, so its address names the head) and its HPACK image.
struct head_pair {
  const char* h1 = nullptr;
  prepared_view h2;
};

// The pairs of a head_list's heads, one table per list.
template <class List>
struct head_pairs;
// The table for heads H...: each one's two images, in the list's order.
template <class... H>
struct head_pairs<http::head_list<H...>> {
  static constexpr head_pair table[] = {
      {http::prepared_head<H>.bytes.data(), prepared_head<H>.view()}...};
};

// The HPACK image of the head among `heads` whose HTTP/1.1 image `h1` is; empty when none is.
constexpr prepared_view block_for(const http::prepared_view& h1,
                                  std::span<const head_pair> heads) noexcept {
  for (const head_pair& p : heads)
    if (p.h1 == h1.image.data())
      return p.h2;
  return {};
}

// The run-time forms, into the caller's storage (which must outlive the view).
constexpr std::expected<prepared_view, http::prepare_error>
prepare_into(std::span<const http::field> fields, std::span<std::byte> out,
             http::prepared_for use = http::prepared_for::response,
             std::uint16_t status = 0) noexcept {
  const auto m = detail::build_block(fields, status, use, nullptr);
  if (!m)
    return std::unexpected(m.error());
  if (m->size > out.size())
    return std::unexpected(http::prepare_error::no_room);
  (void)detail::build_block(fields, status, use, out.data());
  return prepared_view{out.first(m->size), status, m->count, m->flags, use, m->status_bytes};
}

} // namespace vtr::http2
