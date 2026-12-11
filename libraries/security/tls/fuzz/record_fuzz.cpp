// Fuzzes the record layer's receive side: the input is a byte stream of records, framed
// by frame_record and opened with RFC 8448's server keys (the handshake key, then the
// application key: the seed corpus is that trace's records, so the fuzzer starts from
// records that decrypt). Checks: a framed record lies inside the input, an opened record's
// content lies inside it and is at most 2^14 bytes, a refused open leaves the bytes
// unchanged, and every opened content seals and opens again to the same bytes.
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/tls/record.hpp>

namespace {

using namespace vtr::tls;
using suite = aes_128_gcm_sha256;

// RFC 8448 section 3: server_handshake_traffic_secret and server_application_traffic_secret_0.
constexpr std::uint8_t s_hs[32] = {0xb6, 0x7b, 0x7d, 0x69, 0x0c, 0xc1, 0x6c, 0x4e, 0x75, 0xe5, 0x42,
                                   0x13, 0xcb, 0x2d, 0x37, 0xb4, 0xe9, 0xc9, 0x12, 0xbc, 0xde, 0xd9,
                                   0x10, 0x5d, 0x42, 0xbe, 0xfd, 0x59, 0xd3, 0x91, 0xad, 0x38};
constexpr std::uint8_t s_ap[32] = {0xa1, 0x1a, 0xf9, 0xf0, 0x55, 0x31, 0xf8, 0x56, 0xad, 0x47, 0x11,
                                   0x6b, 0x45, 0xa9, 0x50, 0x32, 0x82, 0x04, 0xb4, 0xf4, 0x4b, 0xfb,
                                   0x6b, 0x3a, 0x4b, 0x4f, 0x1f, 0x3f, 0xcb, 0x63, 0x16, 0x43};

std::span<const std::byte, 32> key(const std::uint8_t (&k)[32]) {
  return std::span<const std::byte, 32>(reinterpret_cast<const std::byte*>(k), 32);
}

void check_round_trip(content_type type, std::span<const std::byte> content) {
  if (type == content_type::change_cipher_spec)
    return;
  static std::byte rec[max_record + 64];
  record_protection<suite> tx(key(s_ap)), rx(key(s_ap));
  const std::size_t pad = content.size() % 7;
  const auto n = tx.seal(type, content, pad, rec);
  if (!n)
    __builtin_trap();
  receive_rules rules;
  const auto r = rx.open(std::span(rec, *n), rules);
  if (!r || r->type != type || r->content.size() != content.size() ||
      (!content.empty() && std::memcmp(r->content.data(), content.data(), content.size()) != 0))
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 4 * max_record)
    return 0;
  std::vector<std::byte> buf(reinterpret_cast<const std::byte*>(data),
                             reinterpret_cast<const std::byte*>(data) + size);
  record_protection<suite> hs(key(s_hs)), ap(key(s_ap));
  receive_rules rules{.ccs_allowed = true, .early_data_skip = size % 3 == 0 ? 512u : 0u};
  std::size_t at = 0;
  while (at < buf.size()) {
    const auto f = frame_record(std::span(buf).subspan(at));
    if (!f || f->size == 0)
      break;
    if (at + f->size > buf.size())
      __builtin_trap();
    const auto rec = std::span(buf).subspan(at, f->size);
    const std::vector<std::byte> before(rec.begin(), rec.end());
    result<record> r = std::unexpected(alert::internal_error);
    if (f->header.type == content_type::application_data) {
      r = hs.open(rec, rules);
      if (!r && r.error() == alert::bad_record_mac) {
        if (!std::equal(rec.begin(), rec.end(), before.begin()))
          __builtin_trap(); // a refused open wrote into the record
        r = ap.open(rec, rules);
      }
    } else {
      r = open_plaintext(rec, rules);
    }
    if (r) {
      if (!r->content.empty() && (r->content.data() < rec.data() ||
                                  r->content.data() + r->content.size() > rec.data() + rec.size()))
        __builtin_trap();
      if (r->content.size() > max_plaintext)
        __builtin_trap();
      if (!r->dropped)
        check_round_trip(r->type, r->content);
    } else if (r.error() == alert::bad_record_mac &&
               !std::equal(rec.begin(), rec.end(), before.begin())) {
      __builtin_trap();
    }
    at += f->size;
  }
  return 0;
}
