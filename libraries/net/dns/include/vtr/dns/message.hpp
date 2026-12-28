// DNS message codec (RFC 1035) shared by the resolver and mDNS: header, names
// with compression (loop- and length-bounded), questions and resource records, and a
// writer. Bounds-checked throughout; no allocation.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>

namespace vtr::dns {

// Record types a message can carry. `resolver::resolve` asks for type_a and type_aaaa alone;
// the others are for a program that reads and writes messages itself, as mdns does.
inline constexpr std::uint16_t type_a = 1, type_ptr = 12, type_txt = 16, type_aaaa = 28,
                               type_srv = 33, type_nsec = 47, type_any = 255;
inline constexpr std::uint16_t class_in = 1, class_any = 255; // RFC 1035 3.2.5 QCLASS *
inline constexpr std::size_t max_name = 255;                  // in wire form (RFC 1035 3.1)
inline constexpr std::size_t max_labels = max_name / 2;       // of one byte each, and the root

struct header {
  std::uint16_t id = 0;
  std::uint16_t flags = 0;
  std::uint16_t qdcount = 0, ancount = 0, nscount = 0, arcount = 0;
  [[nodiscard]] bool is_response() const noexcept { return flags & 0x8000; }
  [[nodiscard]] std::uint8_t opcode() const noexcept { return (flags >> 11) & 0xf; }
};
inline constexpr std::uint16_t flag_qr = 0x8000, flag_aa = 0x0400;

// A decoded name in wire label form (length-prefixed labels, terminated by 0).
struct name {
  std::uint8_t bytes[max_name + 1]{};
  std::size_t size = 0;
  // Case-insensitive comparison (DNS names are ASCII case-insensitive).
  friend bool equal(const name& a, const name& b) noexcept {
    if (a.size != b.size)
      return false;
    for (std::size_t i = 0; i < a.size; ++i) {
      auto x = a.bytes[i], y = b.bytes[i];
      if (x >= 'A' && x <= 'Z')
        x = static_cast<std::uint8_t>(x + 32);
      if (y >= 'A' && y <= 'Z')
        y = static_cast<std::uint8_t>(y + 32);
      if (x != y)
        return false;
    }
    return true;
  }
  // From dotted text ("vtr.local"); false if a label is empty or too long.
  bool assign(const char* dotted) noexcept {
    size = 0;
    const char* p = dotted;
    while (*p) {
      const char* e = p;
      while (*e && *e != '.')
        ++e;
      const std::size_t len = static_cast<std::size_t>(e - p);
      if (len == 0 || len > 63 || size + len + 2 > max_name)
        return false;
      bytes[size++] = static_cast<std::uint8_t>(len);
      std::memcpy(bytes + size, p, len);
      size += len;
      p = *e ? e + 1 : e;
    }
    bytes[size++] = 0;
    return true;
  }
};

class reader {
public:
  explicit reader(std::span<const std::byte> msg) noexcept : m_(msg) {}
  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] std::size_t offset() const noexcept { return pos_; }
  // Continues reading at `pos` (an offset an earlier read returned, or an RDATA's).
  void seek(std::size_t pos) noexcept { pos_ = pos; }

  std::optional<header> read_header() noexcept {
    if (m_.size() < 12)
      return fail<header>();
    header h{load_be16(at(0)), load_be16(at(2)), load_be16(at(4)),
             load_be16(at(6)), load_be16(at(8)), load_be16(at(10))};
    pos_ = 12;
    return h;
  }
  // Reads a possibly compressed name of up to max_name bytes at the current position.
  bool read_name(name& out) noexcept {
    out.size = 0;
    std::size_t p = pos_;
    unsigned pointers = 0; // followed so far; the labels are bounded by max_name
    for (;;) {
      if (p >= m_.size())
        return fail_bool();
      const auto len = std::to_integer<std::uint8_t>(m_[p]);
      if ((len & 0xc0) == 0xc0) {
        if (p + 1 >= m_.size())
          return fail_bool();
        const std::size_t target = ((len & 0x3fu) << 8) | std::to_integer<std::uint8_t>(m_[p + 1]);
        if (pointers == 0)
          pos_ = p + 2;
        // Backwards only, and no more than one before each label and one before the root.
        if (target >= p || ++pointers > max_labels + 1)
          return fail_bool();
        p = target;
        continue;
      }
      if (len & 0xc0)
        return fail_bool();
      if (out.size + len + 1 > max_name || p + 1 + len > m_.size())
        return fail_bool();
      out.bytes[out.size++] = len;
      if (len == 0) {
        if (pointers == 0)
          pos_ = p + 1;
        return true;
      }
      std::memcpy(out.bytes + out.size, m_.data() + p + 1, len);
      out.size += len;
      p += 1 + len;
    }
  }
  struct question {
    name qname;
    std::uint16_t type = 0, qclass = 0;
  };
  bool read_question(question& q) noexcept {
    if (!read_name(q.qname) || pos_ + 4 > m_.size())
      return fail_bool();
    q.type = load_be16(at(pos_));
    q.qclass = load_be16(at(pos_ + 2));
    pos_ += 4;
    return true;
  }
  struct record {
    name rname;
    std::uint16_t type = 0, rclass = 0;
    std::uint32_t ttl = 0;
    std::span<const std::byte> rdata;
  };
  bool read_record(record& r) noexcept {
    if (!read_name(r.rname) || pos_ + 10 > m_.size())
      return fail_bool();
    r.type = load_be16(at(pos_));
    r.rclass = load_be16(at(pos_ + 2));
    r.ttl = load_be32(at(pos_ + 4));
    const std::size_t len = load_be16(at(pos_ + 8));
    pos_ += 10;
    if (pos_ + len > m_.size())
      return fail_bool();
    r.rdata = m_.subspan(pos_, len);
    pos_ += len;
    return true;
  }

private:
  const std::byte* at(std::size_t i) const noexcept { return m_.data() + i; }
  template <class T>
  std::optional<T> fail() noexcept {
    ok_ = false;
    return std::nullopt;
  }
  bool fail_bool() noexcept {
    ok_ = false;
    return false;
  }
  std::span<const std::byte> m_;
  std::size_t pos_ = 0;
  bool ok_ = true;
};

// Appends to a fixed buffer; ok() turns false on overflow.
class writer {
public:
  explicit writer(std::span<std::byte> out) noexcept : out_(out) {}
  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] std::size_t size() const noexcept { return pos_; }
  void write_header(const header& h) noexcept {
    u16(h.id);
    u16(h.flags);
    u16(h.qdcount);
    u16(h.ancount);
    u16(h.nscount);
    u16(h.arcount);
  }
  void write_name(const name& n) noexcept {
    bytes({reinterpret_cast<const std::byte*>(n.bytes), n.size});
  }
  void write_question(const name& n, std::uint16_t type, std::uint16_t qclass) noexcept {
    write_name(n);
    u16(type);
    u16(qclass);
  }
  void write_record(const name& n, std::uint16_t type, std::uint16_t rclass, std::uint32_t ttl,
                    std::span<const std::byte> rdata) noexcept {
    write_name(n);
    u16(type);
    u16(rclass);
    u32(ttl);
    u16(static_cast<std::uint16_t>(rdata.size()));
    bytes(rdata);
  }
  void u16(std::uint16_t v) noexcept {
    if (room(2))
      store_be16(out_.data() + pos_, v), pos_ += 2;
  }
  void u32(std::uint32_t v) noexcept {
    if (room(4))
      store_be32(out_.data() + pos_, v), pos_ += 4;
  }
  void bytes(std::span<const std::byte> b) noexcept {
    if (!b.empty() && room(b.size())) { // an empty one may have no address, which memcpy wants
      std::memcpy(out_.data() + pos_, b.data(), b.size());
      pos_ += b.size();
    }
  }

private:
  bool room(std::size_t n) noexcept {
    if (pos_ + n > out_.size())
      ok_ = false;
    return ok_;
  }
  std::span<std::byte> out_;
  std::size_t pos_ = 0;
  bool ok_ = true;
};

} // namespace vtr::dns
