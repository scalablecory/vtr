// Fuzzes handshake reassembly and the message and extension parsers. The input is cut
// into records at points derived from its first byte and fed through a handshake_reader;
// each message is parsed by its type, every extension of a parsed message is decoded by
// its typed decoder, and a message that parses is serialized again, which must give the
// same bytes (the parsers accept only canonical encodings). Seeds: RFC 8448's messages
// and flights.
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/tls/handshake.hpp>

namespace {

using namespace vtr::tls;

void decode_all(const extension_list& list, ext_context where) {
  for (const auto& e : list.all()) {
    const bool ch = where == ext_context::client_hello;
    switch (e.type) {
    case ext::server_name:
      (void)(ch ? parse_server_name(e.data).has_value() : parse_empty(e.data).has_value());
      break;
    case ext::supported_groups:
      (void)parse_supported_groups(e.data);
      break;
    case ext::signature_algorithms:
    case ext::signature_algorithms_cert:
      (void)parse_signature_algorithms(e.data);
      break;
    case ext::alpn:
      if (auto l = parse_alpn(e.data)) {
        auto it = l->names();
        while (auto n = it.next())
          if (n->empty())
            __builtin_trap(); // names are 1..255 bytes
      }
      (void)parse_alpn_selected(e.data);
      break;
    case ext::pre_shared_key:
      if (ch) {
        if (auto p = parse_pre_shared_key_client(e.data)) {
          for (std::size_t i = 0; i < p->count; ++i)
            if (p->identity(i).identity.empty() || p->binder(i).size() < 32)
              __builtin_trap();
        }
      } else {
        (void)parse_pre_shared_key_server(e.data);
      }
      break;
    case ext::early_data:
      (void)parse_early_data_ticket(e.data);
      (void)parse_empty(e.data);
      break;
    case ext::supported_versions:
      (void)parse_supported_versions_list(e.data);
      (void)parse_selected_version(e.data);
      break;
    case ext::cookie:
      (void)parse_cookie(e.data);
      break;
    case ext::psk_key_exchange_modes:
      (void)parse_psk_key_exchange_modes(e.data);
      break;
    case ext::key_share: {
      key_share_list l;
      if (parse_key_share_client(e.data, l) && l.count > max_key_shares)
        __builtin_trap();
      (void)parse_key_share_server(e.data);
      (void)parse_key_share_hrr(e.data);
      break;
    }
    default:
      break;
    }
  }
}

std::byte out[1 << 17];

void same(const writer& w, std::span<const std::byte> raw) {
  if (!w.ok() || w.size() != raw.size() || std::memcmp(out, raw.data(), raw.size()) != 0)
    __builtin_trap();
}

void message(const handshake_message& m) {
  const auto body = m.body;
  writer w(out);
  switch (m.type) {
  case handshake_type::client_hello: {
    static client_hello ch;
    if (!parse_client_hello(body, ch))
      return;
    decode_all(ch.extensions, ext_context::client_hello);
    write_client_hello(w, ch);
    break;
  }
  case handshake_type::server_hello: {
    static server_hello sh;
    if (!parse_server_hello(body, sh))
      return;
    decode_all(sh.extensions, sh.hello_retry_request ? ext_context::hello_retry_request
                                                     : ext_context::server_hello);
    write_server_hello(w, sh);
    break;
  }
  case handshake_type::encrypted_extensions: {
    static encrypted_extensions ee;
    if (!parse_encrypted_extensions(body, ee))
      return;
    decode_all(ee.extensions, ext_context::encrypted_extensions);
    write_encrypted_extensions(w, ee);
    break;
  }
  case handshake_type::certificate: {
    const auto c = parse_certificate(body);
    if (!c)
      return;
    static certificate_entry entries[4096];
    std::size_t n = 0;
    auto it = c->entries();
    while (auto e = it.next()) {
      if (n == 4096)
        return;
      entries[n++] = *e;
    }
    write_certificate(w, c->request_context, std::span(entries, n));
    break;
  }
  case handshake_type::certificate_verify: {
    const auto cv = parse_certificate_verify(body);
    if (!cv)
      return;
    write_certificate_verify(w, *cv);
    break;
  }
  case handshake_type::finished: {
    for (std::size_t h : {32u, 48u})
      if (const auto f = parse_finished(body, h)) {
        write_finished(w, f->verify_data);
        same(w, m.raw);
      }
    return;
  }
  case handshake_type::new_session_ticket: {
    static new_session_ticket t;
    if (!parse_new_session_ticket(body, t))
      return;
    decode_all(t.extensions, ext_context::new_session_ticket);
    write_new_session_ticket(w, t);
    break;
  }
  case handshake_type::key_update: {
    const auto k = parse_key_update(body);
    if (!k)
      return;
    write_key_update(w, k->request);
    break;
  }
  case handshake_type::end_of_early_data:
    if (!parse_end_of_early_data(body))
      return;
    write_end_of_early_data(w);
    break;
  default:
    return;
  }
  same(w, m.raw);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || size > (1 << 16))
    return 0;
  const auto in = std::as_bytes(std::span(data, size)).subspan(1);
  const std::size_t step = 1 + data[0];
  static std::byte storage[1 << 16];
  handshake_reader r{std::span(storage).first(data[0] % 2 ? sizeof storage : 1024)};
  for (std::size_t at = 0; at < in.size(); at += step) {
    if (!r.push(in.subspan(at, std::min(step, in.size() - at))))
      __builtin_trap(); // every message was read before the push
    for (;;) {
      auto m = r.next();
      if (!m)
        return 0;
      if (!*m)
        break;
      if ((*m)->raw.size() != handshake_header_size + (*m)->body.size())
        __builtin_trap();
      message(**m);
    }
  }
  return 0;
}
