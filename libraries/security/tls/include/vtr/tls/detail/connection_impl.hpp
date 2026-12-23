// The bodies of connection.hpp's functions. Their declarations and contracts are in
// `../connection.hpp`, which includes this file at its end; included first, it includes
// connection.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/tls/connection.hpp> // IWYU pragma: keep

namespace vtr::tls {

inline std::size_t
certificate_verify_content(std::span<const std::byte> transcript_hash,
                           std::span<std::byte, max_signed_content> out) noexcept {
  std::size_t n = 0;
  for (; n < 64; ++n)
    out[n] = std::byte{0x20};
  for (const char c : server_signature_context)
    out[n++] = static_cast<std::byte>(c);
  out[n++] = std::byte{0};
  std::memcpy(out.data() + n, transcript_hash.data(), transcript_hash.size());
  return n + transcript_hash.size();
}

} // namespace vtr::tls

namespace vtr::tls {

namespace detail {

template <class V, class F>
bool visit_active(V& v, F&& f) {
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    return ((v.index() == I + 1 ? (f(*std::get_if<I + 1>(&v)), true) : false) || ...);
  }(std::make_index_sequence<std::variant_size_v<V> - 1>{});
}

template <crypto::hash H>
crypto::digest_of<H> session_binding(std::string_view name, std::string_view alpn) noexcept {
  std::byte buf[2 + 255 + 255];
  std::size_t n = 0;
  const std::size_t nl = std::min<std::size_t>(name.size(), 255);
  buf[n++] = static_cast<std::byte>(nl);
  for (std::size_t i = 0; i < nl; ++i) {
    const char c = name[i];
    buf[n++] = static_cast<std::byte>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  }
  const std::size_t al = std::min<std::size_t>(alpn.size(), 255);
  buf[n++] = static_cast<std::byte>(al);
  for (std::size_t i = 0; i < al; ++i)
    buf[n++] = static_cast<std::byte>(alpn[i]);
  H h;
  h.update(std::span<const std::byte>(buf, n));
  return h.finish();
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::close_record() noexcept {
  if constexpr (is_quic<P>) {
    return {}; // no records
  } else if constexpr (has_quic_option<P>) {
    if (over_quic())
      return {};
  }
  if (open_ == open_kind::none)
    return {};
  const auto kind = open_;
  open_ = open_kind::none;
  if (kind == open_kind::plain) {
    const std::uint16_t v = plain_version_;
    out_[rec_] = static_cast<std::byte>(content_type::handshake);
    out_[rec_ + 1] = static_cast<std::byte>(v >> 8);
    out_[rec_ + 2] = static_cast<std::byte>(v);
    out_[rec_ + 3] = static_cast<std::byte>(len_ >> 8);
    out_[rec_ + 4] = static_cast<std::byte>(len_);
    pos_ = rec_ + record_header_size + len_;
    return {};
  }
  result<std::size_t> sealed = std::unexpected(alert::internal_error);
  visit_active(write_, [&](auto& p) {
    sealed = p.seal(content_type::handshake, out_.subspan(rec_ + record_header_size, len_), 0,
                    out_.subspan(rec_));
  });
  if (!sealed)
    return std::unexpected(sealed.error());
  pos_ = rec_ + *sealed;
  return {};
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::write_change_cipher_spec() noexcept {
  if (auto r = close_record(); !r)
    return r;
  if (out_.size() - pos_ < sizeof change_cipher_spec_record)
    return std::unexpected(alert::internal_error);
  std::memcpy(out_.data() + pos_, change_cipher_spec_record, sizeof change_cipher_spec_record);
  pos_ += sizeof change_cipher_spec_record;
  ccs_pending_ = false;
  return {};
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::write_alert(alert a) noexcept {
  if constexpr (is_quic<P>) {
    return {}; // QUIC sends the alert as CRYPTO_ERROR (RFC 9001 4.8)
  } else if constexpr (has_quic_option<P>) {
    if (over_quic())
      return {};
  }
  if (auto r = close_record(); !r)
    return r;
  const std::byte body[2] = {static_cast<std::byte>(level_of(a)), static_cast<std::byte>(a)};
  if (!writing_protected()) {
    auto n = write_plaintext_record(content_type::alert, body, out_.subspan(pos_));
    if (!n)
      return std::unexpected(n.error());
    pos_ += *n;
    return {};
  }
  if (auto r = before_protected(); !r)
    return r;
  result<std::size_t> sealed = std::unexpected(alert::internal_error);
  visit_active(write_,
               [&](auto& p) { sealed = p.seal(content_type::alert, body, 0, out_.subspan(pos_)); });
  if (!sealed)
    return std::unexpected(sealed.error());
  pos_ += *sealed;
  return {};
}

template <tls_provider P, class Derived>
template <class Body, class Patch, class After>
result<void> core<P, Derived>::emit(handshake_type type, Body&& body, Patch&& patch,
                                    After&& after) noexcept {
  if constexpr (quic_capable<P>) {
    // RFC 9001 4.1.3: each message goes to QUIC whole, at the level we write at; `out_`
    // is scratch. (over_quic() is a constant true with with_quic<P>.)
    if (over_quic()) {
      writer w(out_);
      const auto m = begin_message(w, type);
      body(w);
      end_message(w, m);
      if (!w.ok())
        return std::unexpected(alert::internal_error);
      std::span<std::byte> msg = out_.first(w.size());
      patch(msg);
      after(std::span<const std::byte>(msg));
      if (!quic_.handler->handshake_data(quic_.write, msg))
        return std::unexpected(alert::internal_error);
      return {};
    }
  }
  const bool prot = writing_protected();
  const open_kind kind = prot ? open_kind::protected_ : open_kind::plain;
  if (open_ != kind) {
    if (auto r = close_record(); !r)
      return r;
    if (prot)
      if (auto r = before_protected(); !r)
        return r;
    rec_ = pos_;
    len_ = 0;
    if (out_.size() - pos_ < record_header_size)
      return std::unexpected(alert::internal_error);
    open_ = kind;
  }
  const std::size_t reserve = prot ? 1 + 16 : 0;
  const std::size_t at = rec_ + record_header_size + len_;
  if (out_.size() < at + reserve)
    return std::unexpected(alert::internal_error);
  writer w(out_.subspan(at, out_.size() - at - reserve));
  const auto m = begin_message(w, type);
  body(w);
  end_message(w, m);
  if (!w.ok())
    return std::unexpected(alert::internal_error);
  std::span<std::byte> msg = out_.subspan(at, w.size());
  patch(msg);
  if constexpr (rewrites_outgoing<P>) {
    const auto alt = P::rewrite_outgoing(type, msg);
    if (alt.data() != msg.data()) {
      if (alt.size() > out_.size() - at - reserve)
        return std::unexpected(alert::internal_error);
      std::memmove(out_.data() + at, alt.data(), alt.size());
      msg = out_.subspan(at, alt.size());
    }
  }
  after(std::span<const std::byte>(msg));
  len_ += msg.size();
  // Split at 2^14 bytes of content (less for a protected record when the peer set a
  // record_size_limit): move the rest past the next record's header (and this record's
  // type byte and tag), close this record, open the next.
  const std::size_t limit = prot ? max_content() : max_plaintext;
  while (len_ > limit) {
    const std::size_t over = len_ - limit;
    const std::size_t shift = record_header_size + reserve;
    const std::size_t src = rec_ + record_header_size + limit;
    if (out_.size() < src + shift + over + reserve)
      return std::unexpected(alert::internal_error);
    std::memmove(out_.data() + src + shift, out_.data() + src, over);
    len_ = limit;
    if (auto r = close_record(); !r)
      return r;
    rec_ = pos_;
    len_ = over;
    open_ = kind;
  }
  return {};
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::send_key_update(key_update_request r) noexcept {
  if (auto e = emit(
          handshake_type::key_update, [&](writer& w) { w.u8(static_cast<std::uint8_t>(r)); },
          [](std::span<std::byte>) {}, [](std::span<const std::byte>) {});
      !e)
    return e;
  if (auto e = close_record(); !e)
    return e;
  visit_active(write_, [](auto& p) { p.update_key(); });
  ++stats_.key_updates_sent;
  return {};
}

template <tls_provider P, class Derived>
step core<P, Derived>::fail(step& s, alert a) noexcept {
  if (auto r = close_record(); !r)
    pos_ = rec_; // drop the record that could not be sealed
  (void)write_alert(a);
  phase_ = phase::failed;
  failure_ = a;
  s.what = event::failed;
  s.error = a;
  s.data = {};
  s.written = pos_;
  return s;
}

template <tls_provider P, class Derived>
step core<P, Derived>::on_alert(step& s, std::span<const std::byte> body) noexcept {
  if (auto b = reader_.check_boundary(); !b)
    return fail(s, b.error());
  // The level is not consulted: RFC 8446 6 makes every alert but these two an error.
  const auto a = static_cast<alert>(body[1]);
  if (a == alert::close_notify) {
    read_closed_ = true;
    s.what = event::peer_closed;
    return finish(s);
  }
  if (a == alert::user_canceled) {
    if (!idle_record())
      return fail(s, alert::unexpected_message);
    s.what = event::peer_canceled;
    return finish(s);
  }
  phase_ = phase::failed;
  failure_ = a;
  failure_from_peer_ = true;
  s.what = event::failed;
  s.error = a;
  s.from_peer = true;
  s.written = pos_;
  return s;
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::drain(step& s) noexcept {
  for (;;) {
    auto m = reader_.next();
    if (!m)
      return std::unexpected(m.error());
    if (!*m)
      return {};
    const handshake_message& msg = **m;
    if (phase_ == phase::connected) {
      if (msg.type == handshake_type::key_update) {
        if constexpr (is_quic<P>) {
          return std::unexpected(alert::unexpected_message); // RFC 9001 6
        } else {
          if constexpr (has_quic_option<P>) {
            if (over_quic())
              return std::unexpected(alert::unexpected_message);
          }
          if (auto r = on_key_update(msg); !r)
            return r;
          if (auto b = reader_.check_boundary(); !b)
            return b;
          continue;
        }
      }
      if (auto r = self().on_post_handshake(msg, s); !r)
        return r;
    } else {
      [[maybe_unused]] quic_level before{};
      if constexpr (quic_capable<P>)
        before = quic_.read;
      auto key_change = self().on_handshake_message(msg, s);
      if (!key_change)
        return std::unexpected(key_change.error());
      if (*key_change)
        if (auto b = reader_.check_boundary(); !b) {
          // RFC 9001 4.1.3: bytes of a level TLS has left are PROTOCOL_VIOLATION, but a
          // KeyUpdate among them is unexpected_message, as in every epoch (6). (Over
          // records the level never moves: false.)
          if constexpr (quic_capable<P>)
            quic_.violation =
                quic_.read != before && reader_.unread_type() != handshake_type::key_update;
          return b;
        }
    }
    if (s.what != event::none)
      return {};
  }
}

template <tls_provider P, class Derived>
result<void> core<P, Derived>::on_key_update(const handshake_message& m) noexcept {
  auto ku = parse_key_update(m.body);
  if (!ku)
    return std::unexpected(ku.error());
  visit_active(read_, [](auto& p) { p.update_key(); });
  ++stats_.key_updates_received;
  // 4.6.3: answer a request before sending anything else, unless we have closed; the
  // requests that come while we send no data get a single answer ("an implementation
  // which receives multiple KeyUpdates while it is silent ... respond[s] with a single
  // update"), so a flood of them is not answered one for one.
  if (ku->request == key_update_request::update_requested && !write_closed_ && !update_answered_) {
    update_answered_ = true;
    return send_key_update(key_update_request::update_not_requested);
  }
  return {};
}

template <tls_provider P, class Derived>
void core<P, Derived>::hash_message(std::span<const std::byte> m) noexcept {
  if (suite_fixed_) {
    suites::visit(suite_, [&](auto s) { transcript_for<typename decltype(s)::hash>().update(m); });
    return;
  }
  std::apply([&](auto&... t) { (t.update(m), ...); }, transcripts_);
}

template <tls_provider P, class Derived>
template <class S>
void core<P, Derived>::derive_handshake_secrets(std::span<const std::byte> psk,
                                                std::span<const std::byte> shared) noexcept {
  using H = typename S::hash;
  const early_secret<H> early(psk);
  const auto hs = early.handshake(shared);
  const auto th = transcript_for<H>().current();
  store(c_hs_, hs.client_handshake_traffic_secret(th).view());
  store(s_hs_, hs.server_handshake_traffic_secret(th).view());
  store(master_, hs.master().view());
}

template <tls_provider P, class Derived>
template <class S>
result<void> core<P, Derived>::set_write_key(
    std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
  if constexpr (is_quic<P>) {
    return quic_secret<S>(quic_.write, true, secret_in);
  } else {
    if constexpr (has_quic_option<P>) {
      if (over_quic())
        return quic_secret<S>(quic_.write, true, secret_in);
    }
    if (auto r = close_record(); !r)
      return r;
    write_.template emplace<record_protection<S>>(secret_in, cpu_);
    return {};
  }
}

template <tls_provider P, class Derived>
template <class S>
result<void> core<P, Derived>::quic_secret(quic_level& level, bool write,
                                           std::span<const std::byte> secret_in) noexcept {
  if (level == quic_level::application)
    return std::unexpected(alert::internal_error);
  level = level == quic_level::initial ? quic_level::handshake : quic_level::application;
  if (!quic_.handler->secret(level, write, S::code, secret_in))
    return std::unexpected(alert::internal_error);
  return {};
}

template <tls_provider P, class Derived>
template <class S>
auto core<P, Derived>::finished_value(const stored_secret& base) noexcept
    -> crypto::digest_of<typename S::hash> {
  using H = typename S::hash;
  const auto key = finished_key<H>(get<H>(base));
  return verify_data<H>(key.view(), transcript_for<H>().current());
}

template <tls_provider P, class Derived>
template <class S>
bool core<P, Derived>::check_finished(const stored_secret& base,
                                      std::span<const std::byte> received) noexcept {
  using H = typename S::hash;
  const auto key = finished_key<H>(get<H>(base));
  return check_verify_data<H>(key.view(), transcript_for<H>().current(), received);
}

} // namespace detail

} // namespace vtr::tls
