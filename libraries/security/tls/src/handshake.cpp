#include <algorithm>
#include <cstring>
#include <vtr/tls/handshake.hpp>

namespace vtr::tls {

namespace {

constexpr auto decode_error = std::unexpected(alert::decode_error);
constexpr auto illegal_parameter = std::unexpected(alert::illegal_parameter);

// The contexts each recognized extension may appear in (RFC 8446 4.2's table).
constexpr unsigned bit(ext_context c) noexcept { return 1u << static_cast<unsigned>(c); }
constexpr unsigned CH = bit(ext_context::client_hello);
constexpr unsigned SH = bit(ext_context::server_hello);
constexpr unsigned HRR = bit(ext_context::hello_retry_request);
constexpr unsigned EE = bit(ext_context::encrypted_extensions);
constexpr unsigned CR = bit(ext_context::certificate_request);
constexpr unsigned NST = bit(ext_context::new_session_ticket);

// 0: not recognized (any context).
constexpr unsigned allowed_contexts(std::uint16_t type) noexcept {
  switch (type) {
  case ext::server_name:
  case ext::supported_groups:
  case ext::alpn:
  case ext::record_size_limit:         // RFC 8449 4
  case ext::quic_transport_parameters: // RFC 9001 8.2
    return CH | EE;
  case ext::signature_algorithms:
  case ext::signature_algorithms_cert:
    return CH | CR;
  case ext::pre_shared_key:
    return CH | SH;
  case ext::early_data:
    return CH | EE | NST;
  case ext::supported_versions:
  case ext::key_share:
    return CH | SH | HRR;
  case ext::cookie:
    return CH | HRR;
  case ext::psk_key_exchange_modes:
    return CH;
  default:
    return 0;
  }
}
// The number of types allowed_contexts recognizes. Every one is below 256 (the largest,
// quic_transport_parameters, is 57); a loop over all 65536 passes clang's constexpr step
// limit.
constexpr std::uint32_t recognized_below = 256;
static_assert(ext::quic_transport_parameters < recognized_below);
constexpr std::size_t count_recognized() noexcept {
  std::size_t n = 0;
  for (std::uint32_t t = 0; t < recognized_below; ++t)
    n += allowed_contexts(static_cast<std::uint16_t>(t)) != 0 ? 1 : 0;
  return n;
}
constexpr std::size_t recognized_extensions = count_recognized();
static_assert(max_extensions > recognized_extensions);

// A list of 16-bit values behind a `prefix`-byte length in [min, max], the whole of `d`.
result<u16_list> u16_vector(std::span<const std::byte> d, std::size_t prefix, std::size_t min,
                            std::size_t max) noexcept {
  reader r(d);
  const auto v = r.vector(prefix, min, max);
  if (!r.done() || v.size() % 2 != 0)
    return decode_error;
  return u16_list{v};
}

// Reads an extensions vector with a 2-byte length in [min, max] and parses its entries.
result<void> extensions_vector(reader& r, std::size_t min, std::size_t max, ext_context where,
                               extension_list& out) noexcept {
  const auto block = r.vector(2, min, max);
  if (!r.ok())
    return decode_error;
  return parse_extensions(block, where, out);
}

} // namespace

result<void> parse_extensions(std::span<const std::byte> block, ext_context where,
                              extension_list& out) noexcept {
  out.count = 0;
  reader r(block);
  bool after_psk = false;
  while (r.ok() && r.remaining() != 0) {
    const std::uint16_t type = r.u16();
    const auto data = r.vector(2, 0, 0xffff);
    if (!r.ok())
      return decode_error;
    if (after_psk && where == ext_context::client_hello)
      return illegal_parameter; // 4.2.11: pre_shared_key is the last extension
    after_psk = type == ext::pre_shared_key;
    const unsigned allowed = allowed_contexts(type);
    // A server ignores the extensions it does not recognize (RFC 8446 9.3), however many:
    // in a ClientHello they are kept while the list has room beside one of each recognized
    // type, then framed and dropped (so a repeat among the dropped ones is not looked for:
    // 4.2's "at most one of each type" binds the sender).
    if (allowed == 0 && where == ext_context::client_hello &&
        out.count >= max_extensions - recognized_extensions)
      continue;
    if (out.count == max_extensions)
      return decode_error; // over this library's fixed limit
    if (out.find(type) != nullptr)
      return illegal_parameter; // 4.2: at most one of each type per block
    if (allowed != 0 && (allowed & bit(where)) == 0)
      return illegal_parameter; // recognized, but not for this message (4.2)
    out.entries[out.count++] = extension{type, data};
  }
  if (!r.ok())
    return decode_error;
  return {};
}

result<handshake_header> parse_handshake_header(std::span<const std::byte> in) noexcept {
  reader r(in);
  const auto type = static_cast<handshake_type>(r.u8());
  const std::uint32_t length = r.u24();
  if (!r.ok())
    return decode_error;
  return handshake_header{type, length};
}

result<void> parse_client_hello(std::span<const std::byte> body, client_hello& out) noexcept {
  reader r(body);
  out.legacy_version = r.u16();
  out.random = r.bytes(32);
  out.legacy_session_id = r.vector(1, 0, 32);
  const auto suites = r.vector(2, 2, 0xfffe);
  out.legacy_compression_methods = r.vector(1, 1, 0xff);
  if (!r.ok() || suites.size() % 2 != 0)
    return decode_error;
  out.cipher_suites = u16_list{suites};
  out.extensions.count = 0;
  out.has_extensions = r.remaining() != 0;
  if (out.has_extensions) {
    // TLS 1.3's extensions<8..2^16-1> binds a TLS 1.3 hello only: a shorter block is a
    // TLS 1.2 client's (one empty extension is 4 bytes), refused with protocol_version for
    // its version, not decode_error for its form (tlsfuzzer's "sanity - TLS 1.2").
    const std::size_t at = r.position();
    if (auto e = extensions_vector(r, 0, 0xffff, ext_context::client_hello, out.extensions); !e)
      return e;
    if (r.position() - at - 2 < 8 && out.extensions.find(ext::supported_versions) != nullptr)
      return decode_error;
  }
  if (!r.done())
    return decode_error;
  return {}; // 4.2.11's pre_shared_key-last rule: parse_extensions, over every extension
}

result<void> parse_server_hello(std::span<const std::byte> body, server_hello& out) noexcept {
  reader r(body);
  out.legacy_version = r.u16();
  out.random = r.bytes(32);
  out.legacy_session_id_echo = r.vector(1, 0, 32);
  out.cipher_suite = r.u16();
  const std::uint8_t compression = r.u8();
  if (!r.ok())
    return decode_error;
  out.hello_retry_request = std::memcmp(out.random.data(), hello_retry_request_random,
                                        sizeof hello_retry_request_random) == 0;
  const auto where =
      out.hello_retry_request ? ext_context::hello_retry_request : ext_context::server_hello;
  if (auto e = extensions_vector(r, 6, 0xffff, where, out.extensions); !e)
    return e;
  if (!r.done())
    return decode_error;
  if (compression != 0) // legacy_compression_method MUST be 0 (4.1.3)
    return illegal_parameter;
  return {};
}

result<void> parse_encrypted_extensions(std::span<const std::byte> body,
                                        encrypted_extensions& out) noexcept {
  reader r(body);
  if (auto e = extensions_vector(r, 0, 0xffff, ext_context::encrypted_extensions, out.extensions);
      !e)
    return e;
  if (!r.done())
    return decode_error;
  return {};
}

namespace {
// One CertificateEntry at the front of `r`.
result<certificate_entry> read_certificate_entry(reader& r) noexcept {
  certificate_entry e;
  e.cert_data = r.vector(3, 1, 0xffffff);
  e.extensions = r.vector(2, 0, 0xffff);
  if (!r.ok())
    return decode_error;
  extension_list scratch;
  if (auto c = parse_extensions(e.extensions, ext_context::certificate, scratch); !c)
    return std::unexpected(c.error());
  return e;
}
} // namespace

std::optional<certificate_entry> certificate::iterator::next() noexcept {
  if (rest_.empty())
    return std::nullopt;
  reader r(rest_);
  auto e = read_certificate_entry(r);
  if (!e) { // not reachable for a list parse_certificate accepted
    rest_ = {};
    return std::nullopt;
  }
  rest_ = rest_.subspan(r.position());
  return *e;
}

result<certificate> parse_certificate(std::span<const std::byte> body) noexcept {
  reader r(body);
  certificate c;
  c.request_context = r.vector(1, 0, 0xff);
  c.list = r.vector(3, 0, 0xffffff);
  if (!r.done())
    return decode_error;
  reader entries(c.list);
  while (entries.remaining() != 0)
    if (auto e = read_certificate_entry(entries); !e)
      return std::unexpected(e.error());
  return c;
}

result<certificate_verify> parse_certificate_verify(std::span<const std::byte> body) noexcept {
  reader r(body);
  certificate_verify cv;
  cv.algorithm = r.u16();
  cv.signature = r.vector(2, 0, 0xffff);
  if (!r.done())
    return decode_error;
  return cv;
}

result<finished> parse_finished(std::span<const std::byte> body, std::size_t hash_size) noexcept {
  if (body.size() != hash_size)
    return decode_error;
  return finished{body};
}

result<void> parse_new_session_ticket(std::span<const std::byte> body,
                                      new_session_ticket& out) noexcept {
  reader r(body);
  out.ticket_lifetime = r.u32();
  out.ticket_age_add = r.u32();
  out.ticket_nonce = r.vector(1, 0, 0xff);
  out.ticket = r.vector(2, 1, 0xffff);
  if (!r.ok())
    return decode_error;
  if (auto e = extensions_vector(r, 0, 0xfffe, ext_context::new_session_ticket, out.extensions); !e)
    return e;
  if (!r.done())
    return decode_error;
  return {};
}

result<key_update> parse_key_update(std::span<const std::byte> body) noexcept {
  if (body.size() != 1)
    return decode_error;
  const auto v = static_cast<std::uint8_t>(body[0]);
  if (v > 1)
    return illegal_parameter; // 4.6.3
  return key_update{static_cast<key_update_request>(v)};
}

result<void> parse_end_of_early_data(std::span<const std::byte> body) noexcept {
  if (!body.empty())
    return decode_error;
  return {};
}

// --- Extensions ------------------------------------------------------------------------

result<u16_list> parse_supported_versions_list(std::span<const std::byte> d) noexcept {
  return u16_vector(d, 1, 2, 254);
}

result<std::uint16_t> parse_selected_version(std::span<const std::byte> d) noexcept {
  reader r(d);
  const auto v = r.u16();
  if (!r.done())
    return decode_error;
  return v;
}

result<u16_list> parse_supported_groups(std::span<const std::byte> d) noexcept {
  return u16_vector(d, 2, 2, 0xffff);
}

result<u16_list> parse_signature_algorithms(std::span<const std::byte> d) noexcept {
  return u16_vector(d, 2, 2, 0xfffe);
}

namespace {
key_share_entry read_key_share(reader& r) noexcept {
  key_share_entry e;
  e.group = r.u16();
  e.key_exchange = r.vector(2, 1, 0xffff);
  return e;
}
} // namespace

result<void> parse_key_share_client(std::span<const std::byte> d, key_share_list& out,
                                    std::span<const std::uint16_t> keep,
                                    const u16_list* offered) noexcept {
  out.count = 0;
  out.total = 0;
  reader outer(d);
  const auto list = outer.vector(2, 0, 0xffff);
  if (!outer.done())
    return decode_error;
  reader r(list);
  while (r.remaining() != 0) {
    const auto e = read_key_share(r);
    if (!r.ok())
      return decode_error;
    ++out.total;
    if (offered != nullptr && !offered->contains(e.group))
      return illegal_parameter;
    if (!keep.empty() && std::find(keep.begin(), keep.end(), e.group) == keep.end())
      continue;
    if (out.find(e.group) != nullptr)
      return illegal_parameter; // 4.2.8: one share per group
    if (out.count == max_key_shares)
      return illegal_parameter; // over this library's fixed limit
    out.entries[out.count++] = e;
  }
  return {};
}

result<key_share_entry> parse_key_share_server(std::span<const std::byte> d) noexcept {
  reader r(d);
  const auto e = read_key_share(r);
  if (!r.done())
    return decode_error;
  return e;
}

result<std::uint16_t> parse_key_share_hrr(std::span<const std::byte> d) noexcept {
  return parse_selected_version(d); // one uint16, the whole extension
}

result<std::string_view> parse_server_name(std::span<const std::byte> d) noexcept {
  reader outer(d);
  const auto list = outer.vector(2, 1, 0xffff);
  if (!outer.done())
    return decode_error;
  reader r(list);
  const std::uint8_t type = r.u8();
  const auto name = r.vector(2, 1, 0xffff);
  if (!r.ok() || type != 0)
    return decode_error; // host_name is the only type, and other types cannot be skipped
  if (!r.done())
    return illegal_parameter; // RFC 6066 3: one name per type
  for (const std::byte b : name)
    if (b == std::byte{0})
      return decode_error;
  return std::string_view(reinterpret_cast<const char*>(name.data()), name.size());
}

result<void> parse_empty(std::span<const std::byte> d) noexcept {
  if (!d.empty())
    return decode_error;
  return {};
}

std::optional<std::string_view> protocol_name_list::iterator::next() noexcept {
  if (rest_.empty())
    return std::nullopt;
  const std::size_t n = std::size_t(rest_[0]);
  const std::string_view name(reinterpret_cast<const char*>(rest_.data() + 1), n);
  rest_ = rest_.subspan(1 + n);
  return name;
}

bool protocol_name_list::contains(std::string_view name) const noexcept {
  auto it = names();
  while (auto n = it.next())
    if (*n == name)
      return true;
  return false;
}

result<protocol_name_list> parse_alpn(std::span<const std::byte> d) noexcept {
  reader outer(d);
  const auto list = outer.vector(2, 2, 0xffff);
  if (!outer.done())
    return decode_error;
  reader r(list);
  while (r.ok() && r.remaining() != 0) // a failed read does not advance: stop on it
    (void)r.vector(1, 1, 0xff);
  if (!r.ok())
    return decode_error;
  return protocol_name_list{list};
}

result<std::string_view> parse_alpn_selected(std::span<const std::byte> d) noexcept {
  auto l = parse_alpn(d);
  if (!l)
    return std::unexpected(l.error());
  const std::size_t n = std::size_t(l->bytes[0]);
  if (1 + n != l->bytes.size())
    return decode_error; // RFC 7301 3.1: exactly one name
  return std::string_view(reinterpret_cast<const char*>(l->bytes.data() + 1), n);
}

psk_identity offered_psks::identity(std::size_t i) const noexcept {
  reader r(identities);
  psk_identity id;
  for (std::size_t k = 0; k <= i; ++k) {
    id.identity = r.vector(2, 1, 0xffff);
    id.obfuscated_ticket_age = r.u32();
  }
  return id;
}

std::span<const std::byte> offered_psks::binder(std::size_t i) const noexcept {
  reader r(binders);
  std::span<const std::byte> b;
  for (std::size_t k = 0; k <= i; ++k)
    b = r.vector(1, 32, 255);
  return b;
}

result<offered_psks> parse_pre_shared_key_client(std::span<const std::byte> d) noexcept {
  reader r(d);
  offered_psks p;
  p.identities = r.vector(2, 7, 0xffff);
  p.binders = r.vector(2, 33, 0xffff);
  if (!r.done())
    return decode_error;
  reader ids(p.identities);
  std::size_t n = 0;
  while (ids.remaining() != 0) {
    (void)ids.vector(2, 1, 0xffff);
    (void)ids.u32();
    if (!ids.ok())
      return decode_error;
    ++n;
  }
  reader bs(p.binders);
  std::size_t m = 0;
  while (bs.remaining() != 0) {
    (void)bs.vector(1, 32, 255);
    if (!bs.ok())
      return decode_error;
    ++m;
  }
  if (n != m)
    return illegal_parameter; // a binder for each identity (4.2.11)
  p.count = n;
  return p;
}

result<std::uint16_t> parse_pre_shared_key_server(std::span<const std::byte> d) noexcept {
  return parse_selected_version(d); // one uint16, the whole extension
}

result<std::uint16_t> parse_record_size_limit(std::span<const std::byte> d) noexcept {
  auto v = parse_selected_version(d); // one uint16, the whole extension
  if (v && *v < 64)
    return illegal_parameter; // RFC 8449 4
  return v;
}

result<std::span<const std::byte>>
parse_psk_key_exchange_modes(std::span<const std::byte> d) noexcept {
  reader r(d);
  const auto modes = r.vector(1, 1, 0xff);
  if (!r.done())
    return decode_error;
  return modes;
}

result<std::span<const std::byte>> parse_cookie(std::span<const std::byte> d) noexcept {
  reader r(d);
  const auto c = r.vector(2, 1, 0xffff);
  if (!r.done())
    return decode_error;
  return c;
}

result<std::uint32_t> parse_early_data_ticket(std::span<const std::byte> d) noexcept {
  reader r(d);
  const auto v = r.u32();
  if (!r.done())
    return decode_error;
  return v;
}

// --- Serializing -----------------------------------------------------------------------

writer::mark begin_message(writer& w, handshake_type type) noexcept {
  w.u8(static_cast<std::uint8_t>(type));
  return w.open(3);
}
void end_message(writer& w, writer::mark m) noexcept { w.close(m, 0, 0xffffff); }

writer::mark begin_extension(writer& w, std::uint16_t type) noexcept {
  w.u16(type);
  return w.open(2);
}
void end_extension(writer& w, writer::mark m) noexcept { w.close(m, 0, 0xffff); }

namespace {
void write_entries(writer& w, const extension_list& list) noexcept {
  for (const auto& e : list.all()) {
    w.u16(e.type);
    w.vector(2, e.data, 0, 0xffff);
  }
}
void write_u16s(writer& w, std::span<const std::uint16_t> v) noexcept {
  for (const auto x : v)
    w.u16(x);
}
} // namespace

void write_extensions(writer& w, const extension_list& list) noexcept {
  const auto m = w.open(2);
  write_entries(w, list);
  w.close(m, 0, 0xffff);
}

void write_client_hello(writer& w, const client_hello& m) noexcept {
  const auto msg = begin_message(w, handshake_type::client_hello);
  w.u16(m.legacy_version);
  if (m.random.size() != 32)
    w.fail();
  w.bytes(m.random);
  w.vector(1, m.legacy_session_id, 0, 32);
  w.vector(2, m.cipher_suites.bytes, 2, 0xfffe);
  w.vector(1, m.legacy_compression_methods, 1, 0xff);
  if (m.has_extensions) {
    const auto e = w.open(2);
    write_entries(w, m.extensions);
    // extensions<8..2^16-1> is a TLS 1.3 hello's (one with supported_versions); a TLS 1.2
    // client's block is extensions<0..2^16-1> and may be shorter, as parse_client_hello
    // reads it.
    const std::size_t least = m.extensions.find(ext::supported_versions) != nullptr ? 8 : 0;
    w.close(e, least, 0xffff);
  }
  end_message(w, msg);
}

void write_server_hello(writer& w, const server_hello& m) noexcept {
  const auto msg = begin_message(w, handshake_type::server_hello);
  w.u16(m.legacy_version);
  if (m.random.size() != 32)
    w.fail();
  w.bytes(m.random);
  w.vector(1, m.legacy_session_id_echo, 0, 32);
  w.u16(m.cipher_suite);
  w.u8(0);
  const auto e = w.open(2);
  write_entries(w, m.extensions);
  w.close(e, 6, 0xffff);
  end_message(w, msg);
}

void write_encrypted_extensions(writer& w, const encrypted_extensions& m) noexcept {
  const auto msg = begin_message(w, handshake_type::encrypted_extensions);
  write_extensions(w, m.extensions);
  end_message(w, msg);
}

void write_certificate(writer& w, std::span<const std::byte> request_context,
                       std::span<const certificate_entry> entries) noexcept {
  const auto msg = begin_message(w, handshake_type::certificate);
  w.vector(1, request_context, 0, 0xff);
  const auto list = w.open(3);
  for (const auto& e : entries) {
    w.vector(3, e.cert_data, 1, 0xffffff);
    w.vector(2, e.extensions, 0, 0xffff);
  }
  w.close(list, 0, 0xffffff);
  end_message(w, msg);
}

void write_certificate_verify(writer& w, const certificate_verify& m) noexcept {
  const auto msg = begin_message(w, handshake_type::certificate_verify);
  w.u16(m.algorithm);
  w.vector(2, m.signature, 0, 0xffff);
  end_message(w, msg);
}

void write_finished(writer& w, std::span<const std::byte> verify_data) noexcept {
  const auto msg = begin_message(w, handshake_type::finished);
  w.bytes(verify_data);
  end_message(w, msg);
}

void write_new_session_ticket(writer& w, const new_session_ticket& m) noexcept {
  const auto msg = begin_message(w, handshake_type::new_session_ticket);
  w.u32(m.ticket_lifetime);
  w.u32(m.ticket_age_add);
  w.vector(1, m.ticket_nonce, 0, 0xff);
  w.vector(2, m.ticket, 1, 0xffff);
  const auto e = w.open(2);
  write_entries(w, m.extensions);
  w.close(e, 0, 0xfffe);
  end_message(w, msg);
}

void write_key_update(writer& w, key_update_request r) noexcept {
  const auto msg = begin_message(w, handshake_type::key_update);
  w.u8(static_cast<std::uint8_t>(r));
  end_message(w, msg);
}

void write_end_of_early_data(writer& w) noexcept {
  const auto msg = begin_message(w, handshake_type::end_of_early_data);
  end_message(w, msg);
}

void write_supported_versions_list(writer& w, std::span<const std::uint16_t> versions) noexcept {
  const auto e = begin_extension(w, ext::supported_versions);
  const auto l = w.open(1);
  write_u16s(w, versions);
  w.close(l, 2, 254);
  end_extension(w, e);
}

void write_selected_version(writer& w, std::uint16_t version) noexcept {
  const auto e = begin_extension(w, ext::supported_versions);
  w.u16(version);
  end_extension(w, e);
}

void write_record_size_limit(writer& w, std::uint16_t limit) noexcept {
  const auto e = begin_extension(w, ext::record_size_limit);
  w.u16(limit);
  end_extension(w, e);
}

void write_supported_groups(writer& w, std::span<const std::uint16_t> groups) noexcept {
  const auto e = begin_extension(w, ext::supported_groups);
  const auto l = w.open(2);
  write_u16s(w, groups);
  w.close(l, 2, 0xffff);
  end_extension(w, e);
}

void write_signature_algorithms(writer& w, std::uint16_t type,
                                std::span<const std::uint16_t> schemes) noexcept {
  const auto e = begin_extension(w, type);
  const auto l = w.open(2);
  write_u16s(w, schemes);
  w.close(l, 2, 0xfffe);
  end_extension(w, e);
}

void write_key_share_client(writer& w, std::span<const key_share_entry> shares) noexcept {
  const auto e = begin_extension(w, ext::key_share);
  const auto l = w.open(2);
  for (const auto& s : shares) {
    w.u16(s.group);
    w.vector(2, s.key_exchange, 1, 0xffff);
  }
  w.close(l, 0, 0xffff);
  end_extension(w, e);
}

void write_key_share_server(writer& w, const key_share_entry& share) noexcept {
  const auto e = begin_extension(w, ext::key_share);
  w.u16(share.group);
  w.vector(2, share.key_exchange, 1, 0xffff);
  end_extension(w, e);
}

void write_key_share_hrr(writer& w, std::uint16_t group) noexcept {
  const auto e = begin_extension(w, ext::key_share);
  w.u16(group);
  end_extension(w, e);
}

void write_server_name(writer& w, std::string_view host) noexcept {
  const auto e = begin_extension(w, ext::server_name);
  const auto l = w.open(2);
  w.u8(0); // host_name
  w.vector(2, std::as_bytes(std::span(host.data(), host.size())), 1, 0xffff);
  w.close(l, 1, 0xffff);
  end_extension(w, e);
}

void write_empty_extension(writer& w, std::uint16_t type) noexcept {
  const auto e = begin_extension(w, type);
  end_extension(w, e);
}

void write_alpn(writer& w, std::span<const std::string_view> names) noexcept {
  const auto e = begin_extension(w, ext::alpn);
  const auto l = w.open(2);
  for (const auto n : names)
    w.vector(1, std::as_bytes(std::span(n.data(), n.size())), 1, 0xff);
  w.close(l, 2, 0xffff);
  end_extension(w, e);
}

void write_pre_shared_key_client(writer& w, std::span<const psk_identity> identities,
                                 std::span<const std::span<const std::byte>> binders) noexcept {
  const auto e = begin_extension(w, ext::pre_shared_key);
  const auto ids = w.open(2);
  for (const auto& id : identities) {
    w.vector(2, id.identity, 1, 0xffff);
    w.u32(id.obfuscated_ticket_age);
  }
  w.close(ids, 7, 0xffff);
  const auto bs = w.open(2);
  for (const auto b : binders)
    w.vector(1, b, 32, 255);
  w.close(bs, 33, 0xffff);
  if (identities.size() != binders.size())
    w.fail(); // a binder per identity
  end_extension(w, e);
}

void write_pre_shared_key_server(writer& w, std::uint16_t selected) noexcept {
  const auto e = begin_extension(w, ext::pre_shared_key);
  w.u16(selected);
  end_extension(w, e);
}

void write_psk_key_exchange_modes(writer& w, std::span<const std::byte> modes) noexcept {
  const auto e = begin_extension(w, ext::psk_key_exchange_modes);
  w.vector(1, modes, 1, 0xff);
  end_extension(w, e);
}

void write_cookie(writer& w, std::span<const std::byte> cookie) noexcept {
  const auto e = begin_extension(w, ext::cookie);
  w.vector(2, cookie, 1, 0xffff);
  end_extension(w, e);
}

void write_early_data_ticket(writer& w, std::uint32_t max_early_data_size) noexcept {
  const auto e = begin_extension(w, ext::early_data);
  w.u32(max_early_data_size);
  end_extension(w, e);
}

// --- Reassembly ------------------------------------------------------------------------

result<void> handshake_reader::push(std::span<const std::byte> content) noexcept {
  if (!pending_.empty())
    return std::unexpected(alert::internal_error);
  pending_ = content;
  return {};
}

result<std::optional<handshake_message>> handshake_reader::next() noexcept {
  if (delivered_from_storage_) {
    buffered_ = 0;
    delivered_from_storage_ = false;
  }
  const auto message_size = [](std::span<const std::byte> header) {
    return handshake_header_size + ((std::size_t(header[1]) << 16) | (std::size_t(header[2]) << 8) |
                                    std::size_t(header[3]));
  };
  const auto message_at = [](std::span<const std::byte> raw) {
    return handshake_message{static_cast<handshake_type>(raw[0]),
                             raw.subspan(handshake_header_size), raw};
  };
  if (buffered_ == 0) {
    // Zero copy: a message whole in the record is returned in place.
    if (pending_.size() >= handshake_header_size) {
      const std::size_t need = message_size(pending_);
      if (pending_.size() >= need) {
        const auto raw = pending_.first(need);
        pending_ = pending_.subspan(need);
        return message_at(raw);
      }
      if (need > storage_.size())
        return std::unexpected(alert::illegal_parameter);
    }
    if (pending_.empty())
      return std::nullopt; // all read; there may be no storage
    if (pending_.size() > storage_.size())
      return std::unexpected(alert::illegal_parameter); // only for storage under 4 bytes
    std::memcpy(storage_.data(), pending_.data(), pending_.size());
    buffered_ = pending_.size();
    used_storage_ = true;
    pending_ = {};
    return std::nullopt;
  }
  // A message split across records: complete it in the storage.
  const auto take = [&](std::size_t upto) {
    const std::size_t n = std::min(upto - buffered_, pending_.size());
    std::memcpy(storage_.data() + buffered_, pending_.data(), n);
    buffered_ += n;
    pending_ = pending_.subspan(n);
  };
  if (buffered_ < handshake_header_size) {
    if (storage_.size() < handshake_header_size)
      return std::unexpected(alert::illegal_parameter);
    take(handshake_header_size);
    if (buffered_ < handshake_header_size)
      return std::nullopt;
  }
  const std::size_t need = message_size(storage_);
  if (need > storage_.size())
    return std::unexpected(alert::illegal_parameter);
  take(need);
  if (buffered_ < need)
    return std::nullopt;
  delivered_from_storage_ = true;
  return message_at(storage_.first(need));
}

} // namespace vtr::tls
